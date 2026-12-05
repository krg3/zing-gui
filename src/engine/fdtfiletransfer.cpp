#include "filezilla.h"

#include "directorycache.h"
#include "engineprivate.h"
#include "fdtfiletransfer.h"
#include "fdtlauncher.h"
#include "sftp/filetransfer.h"
#include "sftp/sftpcontrolsocket.h"
#include "../include/engine_options.h"

#include <libfilezilla/encode.hpp>
#include <libfilezilla/file.hpp>
#include <libfilezilla/local_filesys.hpp>
#include <libfilezilla/util.hpp>

#include <libfilezilla/process.hpp>
#include <fzssh/client.hpp>

#include <filesystem>

#ifndef FZ_WINDOWS
#include <unistd.h>
#endif

namespace {
constexpr std::string_view transferSuccess = "  FDT Session finished OK.";

constexpr std::string_view localReady = "ZING_FDT_LOCAL_READY";
constexpr std::string_view missingJar = "ZING_FDT_MISSING_JAR ";
constexpr std::string_view existingJar = "ZING_FDT_EXISTING_JAR";
constexpr std::string_view noJava = "ZING_FDT_NO_JAVA";
constexpr std::string_view invalidJar = "ZING_FDT_INVALID_JAR";

constexpr std::string_view findRemoteJar = R"sh(
if [ -f "$HOME/.fdt.jar" ]; then
    jar=$HOME/.fdt.jar
elif [ -f "$HOME/fdt.jar" ]; then
    jar=$HOME/fdt.jar
else
    jar=
fi
)sh";

std::string RemoteProbeCommand()
{
	return std::string(R"sh(
exec 2>&1
if ! command -v java >/dev/null 2>&1 || ! java -version >/dev/null; then
    printf '%s\n' ZING_FDT_NO_JAVA
    exit 1
fi
case ${HOME-} in
    /*) ;;
    *) printf '%s\n' 'FDT could not determine the remote home directory.'; exit 1 ;;
esac
)sh") + std::string(findRemoteJar) + R"sh(
if [ -n "$jar" ]; then
    printf '%s\n' ZING_FDT_EXISTING_JAR
else
    printf 'ZING_FDT_MISSING_JAR %s\n' "$HOME"
fi
)sh";
}

fz::native_string FindJava()
{
	auto const configured = GetEnv("FZ_FDT_JAVA");
	if (!configured.empty()) {
		auto const path = std::filesystem::path(fz::to_native(configured));
		return path.is_absolute() && FileExists(configured) ? path.native() : fz::native_string{};
	}

#ifdef FZ_WINDOWS
	auto const paths = fz::strtok(GetEnv("PATH"), L";");
	auto const executable = "java.exe";
#else
	auto const paths = fz::strtok(GetEnv("PATH"), L":");
	auto const executable = "java";
#endif
	for (auto const& directory : paths) {
		auto const path = std::filesystem::path(fz::to_native(directory)) / executable;
		if (path.is_absolute() && fz::local_filesys::get_file_type(path.native(), true) == fz::local_filesys::file) {
#ifndef FZ_WINDOWS
			if (access(path.c_str(), X_OK) != 0) {
				continue;
			}
#endif
			return path.native();
		}
	}
	return {};
}

bool ValidFdtPath(std::wstring_view path)
{
	return !path.empty() && path.find_first_of(L"\r\n") == path.npos && path.find(L'\0') == path.npos;
}

bool ValidFdtName(std::wstring_view name)
{
	return ValidFdtPath(name) && name != L"." && name != L".." &&
		name.find_first_of(L"/\\") == name.npos;
}

bool IsFileListSpace(wchar_t character)
{
	return character == ' ' || character == '\t' || character == '\f' || character == '\v';
}

bool CanWriteFileListField(std::wstring_view path)
{
	if (!ValidFdtPath(path)) {
		return false;
	}
	// FDT's file list format has no escaping for the whitespace/slash delimiter.
	for (size_t i = 1; i + 1 < path.size(); ++i) {
		if (path[i] == '/' && IsFileListSpace(path[i - 1]) && IsFileListSpace(path[i + 1])) {
			return false;
		}
	}
	return true;
}

std::filesystem::path CreateScratchDirectory(std::filesystem::path const& parent)
{
	auto const path = parent / ("zing-fdt-" + fz::hex_encode<std::string>(fz::random_bytes(16)));
	fz::native_string created;
	if (fz::mkdir(path.native(), false, fz::mkdir_permissions::cur_user, &created) && !created.empty()) {
		return path;
	}
	return {};
}

bool WriteNewFile(std::filesystem::path const& path, std::string_view contents)
{
	fz::file file(path.native(), fz::file::writing, fz::file::fresh);
	if (!file) {
		return false;
	}
	while (!contents.empty()) {
		auto const written = file.write2(contents.data(), contents.size());
		if (!written || !written.value_) {
			return false;
		}
		contents.remove_prefix(written.value_);
	}
	return true;
}
}

class CFdtFileTransferOp final : public CFileTransferOpData, public CSftpOpData
{
public:
	CFdtFileTransferOp(CSftpControlSocket& socket, CFileTransferCommand const& command)
		: CFileTransferOpData(L"CFdtFileTransferOp", command)
		, CSftpOpData(socket)
	{
		supportsResume_ = false;
	}

	~CFdtFileTransferOp() override
	{
		remove_handler();
		StopProcess();
		if (!scratch_.empty()) {
			std::error_code error;
			std::filesystem::remove_all(scratch_, error);
		}
	}

	int Send() override
	{
		switch (state_) {
		case State::prepare:
			if (!Configure()) {
				return FZ_REPLY_CRITICALERROR;
			}
			state_ = State::list;
			return FZ_REPLY_CONTINUE;
		case State::list:
			state_ = State::listing;
			controlSocket_.List(remotePath_, LIST_FLAG_REFRESH);
			return FZ_REPLY_CONTINUE;
		case State::mkdir:
			state_ = State::creating;
			controlSocket_.Mkdir(remotePath_);
			return FZ_REPLY_CONTINUE;
		case State::transfer:
			return StartTransfer();
		case State::uploadJar:
			return UploadJar();
		case State::publishJar:
			state_ = State::publishingJar;
			controlSocket_.Rename(CRenameCommand(remoteHome_, jarStageName_, remoteHome_, L".fdt.jar"));
			return FZ_REPLY_CONTINUE;
		case State::startServer:
			state_ = State::serverStarting;
			remotePortBusy_ = false;
			return OpenRemote(ServerCommand());
		case State::retryServer:
			state_ = State::waitingToRetry;
			controlSocket_.Sleep(fz::duration::from_seconds(1));
			return FZ_REPLY_CONTINUE;
		default:
			return FZ_REPLY_INTERNALERROR;
		}
	}

	int SubcommandResult(int result, COpData const& previous) override
	{
		if (state_ == State::uploadingJar) {
			engine_.transfer_status_.Reset();
			if (result != FZ_REPLY_OK) {
				log(logmsg::error, _("Could not upload the FDT JAR over SFTP."));
				return result;
			}
			state_ = State::publishJar;
			return FZ_REPLY_CONTINUE;
		}
		if (state_ == State::publishingJar) {
			if (result != FZ_REPLY_OK) {
				return result;
			}
			jarStageName_.clear();
			state_ = State::startServer;
			return FZ_REPLY_CONTINUE;
		}
		if (state_ == State::waitingToRetry) {
			state_ = State::startServer;
			return result == FZ_REPLY_OK ? FZ_REPLY_CONTINUE : result;
		}
		if (state_ == State::creating) {
			state_ = State::list;
			return result == FZ_REPLY_OK ? FZ_REPLY_CONTINUE : result;
		}
		if (state_ != State::listing) {
			return FZ_REPLY_INTERNALERROR;
		}
		if (result != FZ_REPLY_OK) {
			if (result == FZ_REPLY_ERROR && !download() && !attemptedMkdir_ && remotePath_.HasParent()) {
				attemptedMkdir_ = true;
				state_ = State::mkdir;
				return FZ_REPLY_CONTINUE;
			}
			return result;
		}
		remotePath_ = static_cast<CListOpData const&>(previous).path_;

		auto const entry = LookupRemoteFile();
		if ((download() && !entry) || (entry && (entry.is_dir() || entry.is_link() || entry.size < 0))) {
			log(logmsg::error, _("FDT requires a regular file accessible through SFTP."));
			return FZ_REPLY_CRITICALERROR;
		}

		remoteFileSize_ = entry.size;
		remoteFileTime_ = entry.time;
		state_ = State::transfer;
		result = controlSocket_.CheckOverwriteFile();
		return result == FZ_REPLY_OK ? FZ_REPLY_CONTINUE : result;
	}

	int Reset(int result) override
	{
		StopProcess();
		CloseRemote();
		if (sftp_ && !jarStageName_.empty()) {
			sftp_->remove(nullptr, fz::to_utf8(remoteHome_.FormatFilename(jarStageName_)));
		}
		return result;
	}

	int ParseResponse() override
	{
		if (output_.find(transferSuccess) == output_.npos || output_.find("\n Exit Status: OK") == output_.npos) {
			log(logmsg::error, _("FDT did not report a completed transfer."));
			return FZ_REPLY_ERROR;
		}

		int64_t size = static_cast<int64_t>(localFileSize_);
		if (download()) {
			auto const payload = (scratch_ / "payload").native();
			auto const target = fz::to_native(localName_);
			size = fz::local_filesys::get_size(payload);
			if (fz::local_filesys::get_file_type(payload) != fz::local_filesys::file ||
				size < 0 || (remoteFileSize_ >= 0 && size != remoteFileSize_))
			{
				log(logmsg::error, _("FDT did not produce a complete local file."));
				return FZ_REPLY_ERROR;
			}
			if (flags_ & transfer_flags::fsync) {
				fz::file file(payload, fz::file::readwrite, fz::file::nocreate);
				if (!file || !file.fsync()) {
					log(logmsg::error, _("Could not flush the FDT download to disk."));
					return FZ_REPLY_WRITEFAILED;
				}
			}

			if (localFileSize_ == fz::aio_base::nosize && localFileTime_.empty()) {
				// An existing file was never approved for overwrite. Publishing
				// with a hard link makes that decision atomic on the same volume.
				std::error_code error;
				std::filesystem::create_hard_link(payload, target, error);
				if (error) {
					log(logmsg::error, _("Could not publish the FDT download at the local destination."));
					return FZ_REPLY_ERROR;
				}
			}
			else if (!fz::rename_file(payload, target, false)) {
				log(logmsg::error, _("Could not replace the local destination with the FDT download."));
				return FZ_REPLY_ERROR;
			}
		}

		if (size > 0) {
			controlSocket_.RecordActivity(download() ? activity_logger::recv : activity_logger::send, size);
			engine_.transfer_status_.Update(size);
		}
		return FZ_REPLY_OK;
	}

private:
	enum class State {
		prepare, list, listing, mkdir, creating, transfer,
		localProbe, remoteProbe, uploadJar, uploadingJar, publishJar, publishingJar,
		startServer, serverStarting, retryServer, waitingToRetry, running
	};
	State state_{State::prepare};
	bool attemptedMkdir_{};
	std::filesystem::path scratch_;
	std::filesystem::path processDirectory_;
	std::unique_ptr<fz::process> process_;
	std::string output_;
	size_t outputLineStart_{};
	fz::native_string java_;
	fz::native_string jar_;
	std::wstring host_;
	unsigned int port_{};
	std::vector<std::wstring> arguments_;
	std::string remoteOutput_;
	CServerPath remoteHome_;
	std::wstring jarStageName_;
	bool hasRemoteJar_{};
	bool remoteJavaMissing_{};
	bool remoteJarFailed_{};
	bool remotePortBusy_{};
	unsigned int serverRetries_{};

	bool Configure();
	int UploadJar();
	std::string ServerCommand() const;
	int OpenRemote(std::string_view command);
	void CloseRemote();
	void OnRemoteEvent(fz::socket_event_source* source, fz::socket_event_flag flag, int error);
	bool OnRemoteLine(std::string_view line);
	void FinishRemote();
	void LogJavaMissing(bool remote);
	int StartProcess(std::vector<std::wstring> const& arguments);
	void StopProcess();
	void operator()(fz::event_base const& event) override;
	void OnProcessEvent(fz::process* process, fz::process_event_flag flag);
	void LogProcessLine(std::string_view line);

	CDirentry LookupRemoteFile()
	{
		CDirentry entry;
		bool directoryExists{};
		bool matchedCase{};
		if (engine_.GetDirectoryCache().LookupFile(entry, currentServer_, remotePath_, remoteFile_,
			directoryExists, matchedCase) && matchedCase)
		{
			return entry;
		}
		return {};
	}

	int StartTransfer()
	{
		if (resume_) {
			log(logmsg::error, _("FDT does not support resuming transfers from this client."));
			return FZ_REPLY_CRITICALERROR;
		}
		if (!ValidFdtName(remoteFile_) || !ValidFdtPath(remotePath_.GetPath())) {
			log(logmsg::error, _("The remote path cannot be used with FDT."));
			return FZ_REPLY_CRITICALERROR;
		}
		if (!download()) {
			// The file-exists dialog may have changed the destination name.
			auto const entry = LookupRemoteFile();
			if (entry && (entry.is_dir() || entry.is_link() || entry.size < 0)) {
				log(logmsg::error, _("FDT can replace only regular remote files."));
				return FZ_REPLY_CRITICALERROR;
			}
		}

		auto const* fileReader = reader_factory_ ? dynamic_cast<fz::file_reader_factory const*>(&*reader_factory_) : nullptr;
		auto const* fileWriter = writer_factory_ ? dynamic_cast<fz::file_writer_factory const*>(&*writer_factory_) : nullptr;
		if ((download() && !fileWriter) || (!download() && !fileReader)) {
			return FZ_REPLY_NOTSUPPORTED;
		}
		auto const local = std::filesystem::path(fz::to_native(localName_));
		if (!local.is_absolute()) {
			return FZ_REPLY_SYNTAXERROR;
		}
		if (!download() && fz::local_filesys::get_file_type(local.native(), true) != fz::local_filesys::file) {
			log(logmsg::error, _("The local source file could not be opened."));
			return FZ_REPLY_CRITICALERROR;
		}
		if (download() && !fz::mkdir(local.parent_path().native(), true)) {
			log(logmsg::error, _("Could not create the local destination directory."));
			return FZ_REPLY_ERROR;
		}

		auto const source = download() ? remotePath_.FormatFilename(remoteFile_) : localName_;
		auto const targetName = download() ? L"payload"s : remoteFile_;
		if (!CanWriteFileListField(source) || !CanWriteFileListField(targetName) ||
			IsFileListSpace(source.back()) || IsFileListSpace(targetName.front()))
		{
			log(logmsg::error, _("The filename cannot be represented in an FDT file list."));
			return FZ_REPLY_CRITICALERROR;
		}

		std::error_code error;
		auto const parent = download() ? local.parent_path() : std::filesystem::temp_directory_path(error);
		if (error) {
			return FZ_REPLY_ERROR;
		}
		scratch_ = CreateScratchDirectory(parent);
		if (scratch_.empty()) {
			log(logmsg::error, _("Could not create an FDT temporary directory."));
			return FZ_REPLY_ERROR;
		}

		auto const listFile = scratch_ / "files.txt";
		auto const list = fz::to_utf8(source + L" / " + targetName + L"\n");
		if (list.empty() || !WriteNewFile(listFile, list)) {
			log(logmsg::error, _("Could not write the FDT file list."));
			return FZ_REPLY_ERROR;
		}

		std::vector<std::wstring> args;
		if (download()) {
			args.emplace_back(L"-pull");
		}
		args.insert(args.end(), {L"-d", download() ? fz::to_wstring(scratch_.native()) : remotePath_.GetPath(),
			L"-fl", fz::to_wstring(listFile.native()), L"-reportDelay", L"1"});

		arguments_ = std::move(args);
		state_ = State::localProbe;
		return StartProcess({L"--zing-check"});
	}
};

bool CFdtFileTransferOp::Configure()
{
	if (!currentServer_.GetBypassProxy() && options_.get_int(OPTION_PROXY_TYPE)) {
		log(logmsg::error, _("FDT file data requires a direct connection. Disable the proxy for this site to use FDT."));
		return false;
	}
	if (currentServer_.GetEncodingType() != ENCODING_UTF8) {
		log(logmsg::error, _("FDT file paths require UTF-8 encoding on the SFTP server."));
		return false;
	}

	auto const port = currentServer_.GetExtraParameter("fdt_port");
	port_ = port.empty() ? 54321 : fz::to_integral<unsigned int>(port);
	if (!port_ || port_ > 65535 || port.find_first_not_of(L"0123456789") != port.npos) {
		log(logmsg::error, _("The FDT port must be a number between 1 and 65535."));
		return false;
	}

	java_ = FindJava();
	if (java_.empty()) {
		LogJavaMissing(false);
		return false;
	}

	auto const jarOverride = GetEnv("FZ_FDT_JAR");
	auto const jarPath = jarOverride.empty() ? options_.get_string(OPTION_FDT_JAR) : jarOverride;
	auto const jar = std::filesystem::path(fz::to_native(jarPath));
	if (!jar.is_absolute() || !FileExists(jarPath)) {
		if (jarOverride.empty()) {
			log(logmsg::error, _("The bundled FDT JAR is missing. Install zing-gui with its resources or set FZ_FDT_JAR to the absolute path of the release JAR."));
		}
		else {
			log(logmsg::error, _("FZ_FDT_JAR must point to an existing FDT release JAR using an absolute path."));
		}
		return false;
	}
	jar_ = jar.native();

	host_ = fz::to_wstring_from_utf8(controlSocket_.socket_ ? controlSocket_.socket_->peer_ip(true) : std::string{});
	if (host_.empty() || host_.find_first_not_of(L"0123456789.") != host_.npos) {
		log(logmsg::error, _("Automatic FDT startup requires a direct IPv4 connection to the SFTP server."));
		return false;
	}
	return true;
}

void CFdtFileTransferOp::LogJavaMissing(bool remote)
{
	if (remote) {
		log(logmsg::error, _("The remote system could not run the FDT JAR. Install an OpenJDK Java Runtime Environment (OpenJRE) on the remote system."));
	}
	else {
		log(logmsg::error, _("The local system could not run the FDT JAR. Install an OpenJDK Java Runtime Environment (OpenJRE) locally and put java on PATH or set FZ_FDT_JAVA."));
	}
}

int CFdtFileTransferOp::UploadJar()
{
	jarStageName_ = L".fdt.jar.upload-" + fz::hex_encode<std::wstring>(fz::random_bytes(16));
	auto reader = fz::file_reader_factory(fz::to_wstring(jar_), engine_.GetThreadPool());
	CFileTransferCommand command(reader, remoteHome_, jarStageName_, transfer_flags::none);
	log(logmsg::status, _("Uploading the FDT JAR to ~/.fdt.jar over SFTP."));
	state_ = State::uploadingJar;
	controlSocket_.Push(std::make_unique<CSftpFileTransferOpData>(controlSocket_, command));
	return FZ_REPLY_CONTINUE;
}

std::string CFdtFileTransferOp::ServerCommand() const
{
	std::string command = R"sh(
exec 2>&1
if ! command -v java >/dev/null 2>&1; then
    printf '%s\n' ZING_FDT_NO_JAVA
    exit 1
fi
)sh";
	command += findRemoteJar;
	command += R"sh(
if [ -z "$jar" ] || ! java -jar "$jar" -version; then
    printf '%s\n' ZING_FDT_INVALID_JAR
    exit 1
fi

# SSH exec sessions may start with an ASCII locale even on a UTF-8 system.
case "$(locale charmap 2>/dev/null)" in
    UTF-8|UTF8) ;;
    *)
        for utf8 in C.UTF-8 en_US.UTF-8 UTF-8; do
            if [ "$(LC_ALL=$utf8 locale charmap 2>/dev/null)" = UTF-8 ]; then
                export LC_ALL=$utf8
                break
            fi
        done
        ;;
esac

# Bind to the SSH server address and allow only the SSH client's IPv4 address.
set -f
set -- ${SSH_CONNECTION-}
for address in "${1-}" "${3-}"; do
    case "$address" in
        ''|*[!0-9.]*) printf '%s\n' 'FDT requires an IPv4 SSH connection.'; exit 1 ;;
    esac
done

# SSH stdin is kept open by FileZilla. Its EOF stops the managed server.
exec 3<&0
)sh";
	auto const dataPort = port_ == 65535 ? port_ - 1 : port_ + 1;
	command += "java -Dfile.encoding=UTF-8 -jar \"$jar\" -noupdates -silent -S -p " + std::to_string(port_) +
		" -tp " + std::to_string(dataPort) + " -f \"$1\" -FDT_LISTEN \"$3\" </dev/null &\n";
	command += R"sh(
server=$!
(while IFS= read -r line <&3; do :; done; kill "$server" 2>/dev/null || :) &
watcher=$!
trap 'kill "$watcher" 2>/dev/null || :; [ -z "$server" ] || kill "$server" 2>/dev/null || :' EXIT
trap 'exit 1' HUP INT TERM
wait "$server"
result=$?
server=
exit "$result"
)sh";
	return command;
}

int CFdtFileTransferOp::OpenRemote(std::string_view command)
{
	auto& channel = controlSocket_.fdtChannel_;
	channel = controlSocket_.ssh_->open_channel(fz::ssh::channel_type::exec, command);
	if (!channel) {
		log(logmsg::error, _("Could not open an SSH command channel to prepare the remote FDT JAR."));
		return FZ_REPLY_ERROR;
	}
	remoteOutput_.clear();
	channel->set_event_handler(this);
	controlSocket_.SetWait(true);
	return FZ_REPLY_WOULDBLOCK;
}

void CFdtFileTransferOp::CloseRemote()
{
	auto& channel = controlSocket_.fdtChannel_;
	if (channel) {
		channel->shutdown();
		channel.reset();
	}
	remoteOutput_.clear();
}

int CFdtFileTransferOp::StartProcess(std::vector<std::wstring> const& arguments)
{
	std::error_code error;
	auto const parent = std::filesystem::temp_directory_path(error);
	if (!error) {
		processDirectory_ = CreateScratchDirectory(parent);
	}
	auto const source = processDirectory_ / "ZingFdtLauncher.class";
	if (processDirectory_.empty() || !WriteNewFile(source, fz::base64_decode_s(fdtLauncherClass))) {
		log(logmsg::error, _("Could not create the FDT Java launcher."));
		return FZ_REPLY_ERROR;
	}

#ifdef FZ_WINDOWS
	auto const separator = fzT(";");
#else
	auto const separator = fzT(":");
#endif
	auto const classpath = processDirectory_.native() + separator + jar_;
	std::vector<fz::native_string> args{fzT("-Dfile.encoding=UTF-8"), fzT("-Duser.language=en"), fzT("-Duser.country=US"),
		fzT("-Djava.io.tmpdir=") + processDirectory_.native(),
		fzT("-cp"), classpath, fzT("ZingFdtLauncher")};
	if (state_ == State::running) {
		args.insert(args.end(), {fzT("-noupdates"), fzT("-silent"), fzT("-c"),
			fz::to_native(host_), fzT("-p"), fz::to_native(std::to_wstring(port_))});
		log(logmsg::status, _("Handing file data to FDT on port %d."), port_);
	}
	for (auto const& argument : arguments) {
		args.emplace_back(fz::to_native(argument));
	}
	output_.clear();
	outputLineStart_ = 0;
	process_ = std::make_unique<fz::process>(engine_.GetThreadPool(), *this);
	if (!process_->spawn(java_, args, fz::process::io_redirection::redirect_except_stderr)) {
		LogJavaMissing(false);
		return FZ_REPLY_ERROR;
	}
	controlSocket_.SetWait(true);
	return FZ_REPLY_WOULDBLOCK;
}

void CFdtFileTransferOp::StopProcess()
{
	process_.reset();
	if (!processDirectory_.empty()) {
		std::error_code error;
		std::filesystem::remove_all(processDirectory_, error);
		processDirectory_.clear();
	}
	output_.clear();
}

void CFdtFileTransferOp::operator()(fz::event_base const& event)
{
	if (!fz::dispatch<fz::process_event, fz::socket_event>(event, this,
		&CFdtFileTransferOp::OnProcessEvent, &CFdtFileTransferOp::OnRemoteEvent))
	{
		CSftpOpData::operator()(event);
	}
}

void CFdtFileTransferOp::OnRemoteEvent(fz::socket_event_source* source, fz::socket_event_flag flag, int error)
{
	auto& channel = controlSocket_.fdtChannel_;
	if (source != channel.get()) {
		return;
	}
	if (error) {
		FinishRemote();
		return;
	}
	if (flag != fz::socket_event_flag::read && flag != fz::socket_event_flag::connection) {
		return;
	}

	char bytes[4096];
	for (;;) {
		int readError{};
		int const count = channel->read(bytes, sizeof(bytes), readError);
		if (count < 0 && readError == EAGAIN) {
			return;
		}
		if (count <= 0) {
			FinishRemote();
			return;
		}
		remoteOutput_.append(bytes, count);
		size_t start{};
		for (auto end = remoteOutput_.find('\n'); end != remoteOutput_.npos;
			end = remoteOutput_.find('\n', start))
		{
			if (!OnRemoteLine(std::string_view(remoteOutput_).substr(start, end - start))) {
				return;
			}
			start = end + 1;
		}
		remoteOutput_.erase(0, start);
		if (remoteOutput_.size() > 64 * 1024) {
			log(logmsg::error, _("The remote FDT command returned an oversized line."));
			trigger_reset(FZ_REPLY_ERROR);
			return;
		}
	}
}

bool CFdtFileTransferOp::OnRemoteLine(std::string_view line)
{
	if (!line.empty() && line.back() == '\r') {
		line.remove_suffix(1);
	}
	if (line == noJava) {
		remoteJavaMissing_ = true;
	}
	else if (line == invalidJar) {
		remoteJarFailed_ = true;
	}
	else if (state_ == State::remoteProbe && line == existingJar) {
		hasRemoteJar_ = true;
	}
	else if (state_ == State::remoteProbe && line.substr(0, missingJar.size()) == missingJar) {
		auto const path = fz::to_wstring_from_utf8(line.substr(missingJar.size()));
		if (ValidFdtPath(path) && path.front() == '/') {
			remoteHome_.SetPath(path);
		}
	}
	else if (state_ == State::serverStarting && line == "READY") {
		state_ = State::running;
		auto const result = StartProcess(arguments_);
		if (result != FZ_REPLY_WOULDBLOCK) {
			trigger_reset(result);
			return false;
		}
		transferInitiated_ = true;
		engine_.transfer_status_.Init(download() ? remoteFileSize_ : static_cast<int64_t>(localFileSize_), 0, false);
		engine_.transfer_status_.SetStartTime();
	}
	else {
		if (state_ == State::serverStarting && line.find("java.net.BindException") != line.npos) {
			remotePortBusy_ = true;
		}
		LogProcessLine(line);
	}
	return true;
}

void CFdtFileTransferOp::FinishRemote()
{
	CloseRemote();
	if (state_ == State::running) {
		// The one-shot listener can exit before the local client reports success.
		return;
	}
	if (remoteJavaMissing_ || remoteJarFailed_) {
		LogJavaMissing(true);
		trigger_reset(FZ_REPLY_CRITICALERROR);
		return;
	}
	if (state_ == State::remoteProbe && (hasRemoteJar_ || !remoteHome_.empty())) {
		state_ = hasRemoteJar_ ? State::startServer : State::uploadJar;
		trigger_next();
		return;
	}
	// The previous managed JVM may still be releasing its port after cancellation.
	if (state_ == State::serverStarting && remotePortBusy_ && serverRetries_ < 4) {
		++serverRetries_;
		state_ = State::retryServer;
		trigger_next();
		return;
	}
	log(logmsg::error, _("Could not start FDT on the remote system. Check that SSH commands are allowed and the FDT ports are free."));
	trigger_reset(FZ_REPLY_ERROR);
}

void CFdtFileTransferOp::OnProcessEvent(fz::process* process, fz::process_event_flag flag)
{
	if (process != process_.get() || flag != fz::process_event_flag::read) {
		return;
	}

	char bytes[8192];
	for (;;) {
		auto const read = process->read(bytes, sizeof(bytes));
		if (!read && read.error_ == fz::rwresult::wouldblock) {
			return;
		}
		if (!read || !read.value_) {
			LogProcessLine(std::string_view(output_).substr(outputLineStart_));
			// libfilezilla reports EOF without a process exit status.
			if (state_ == State::localProbe) {
				bool const ready = read && output_.find(localReady) != output_.npos;
				StopProcess();
				if (!ready) {
					LogJavaMissing(false);
					trigger_reset(FZ_REPLY_CRITICALERROR);
					return;
				}
				state_ = State::remoteProbe;
				auto const result = OpenRemote(RemoteProbeCommand());
				if (result != FZ_REPLY_WOULDBLOCK) {
					trigger_reset(result);
				}
			}
			else {
				auto const result = read ? ParseResponse() : FZ_REPLY_ERROR;
				StopProcess();
				trigger_reset(result);
			}
			return;
		}

		output_.append(bytes, read.value_);
		auto const view = std::string_view(output_);
		for (auto end = view.find('\n', outputLineStart_); end != view.npos;
			end = view.find('\n', outputLineStart_))
		{
			LogProcessLine(view.substr(outputLineStart_, end - outputLineStart_));
			outputLineStart_ = end + 1;
		}
		if (output_.size() > 256 * 1024) {
			auto const removed = output_.size() - 128 * 1024;
			outputLineStart_ = outputLineStart_ > removed ? outputLineStart_ - removed : 0;
			output_.erase(0, removed);
		}
	}
}

void CFdtFileTransferOp::LogProcessLine(std::string_view line)
{
	if (!line.empty() && line.back() == '\r') {
		line.remove_suffix(1);
	}
	if (line.empty()) {
		return;
	}
	// A zero-throughput report does not reset FileZilla's inactivity timer.
	if (line.find("reportStatus Net In: 0.000 b/s\t") == line.npos &&
		line.find("reportStatus Net Out: 0.000 b/s\t") == line.npos)
	{
		controlSocket_.SetAlive();
	}

	auto message = fz::to_wstring_from_utf8(line.substr(0, 4096));
	if (!message.empty()) {
		auto const type = line.find(" WARNING ") != line.npos || line.find(" SEVERE ") != line.npos
			? logmsg::error : logmsg::status;
		log(type, L"FDT: %s", message);
	}
}

std::unique_ptr<COpData> MakeFdtFileTransfer(CSftpControlSocket& socket, CFileTransferCommand const& command)
{
	return std::make_unique<CFdtFileTransferOp>(socket, command);
}
