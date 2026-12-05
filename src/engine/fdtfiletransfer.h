#ifndef FILEZILLA_ENGINE_FDTFILETRANSFER_HEADER
#define FILEZILLA_ENGINE_FDTFILETRANSFER_HEADER

#include <memory>

class CFileTransferCommand;
class COpData;
class CSftpControlSocket;

std::unique_ptr<COpData> MakeFdtFileTransfer(CSftpControlSocket& socket, CFileTransferCommand const& command);

#endif
