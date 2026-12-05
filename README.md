# Zing GUI

This repository starts from the FileZilla Client 3.71.0 source release. It includes the desktop application, transfer engine, translations, and build files for the FTP, FTPS, and SFTP client. See the upstream [README](README) and [GPL-3.0-or-later license](COPYING).

## Connect to an FDT server

Install an OpenJDK Java Runtime Environment (OpenJRE) on both systems. zing-gui installs and uses its bundled `fdt.jar` by default. To use a different JAR, set `FZ_FDT_JAR` to its absolute path before launching the app. Java is resolved from `PATH` by default. Set `FZ_FDT_JAVA` to the local Java executable's absolute path to select a different runtime. zing-gui checks Java when a queued file starts transferring and logs which system needs a runtime.

Use a POSIX SSH server that permits SFTP and remote commands for the same account. zing-gui uses an existing `~/.fdt.jar` or `~/fdt.jar`. If neither exists, it copies the local JAR over SFTP to `~/.fdt.jar` and starts it over SSH. FDT and SFTP must see the same absolute paths and files, with UTF-8 filenames.

Leave the selected FDT port and its next TCP port available for the managed listener and its data connection. At port 65535, FDT uses the previous port for data. If a standalone FDT server is already running, select a separate port pair. Allow both ports from the client if a firewall is present.

In Site Manager choose **FDT - Fast Data Transfer**, enter the SSH hostname and credentials, and leave **Port** blank to use SSH port **22**. The separate **FDT port** field defaults to **54321**. Quickconnect accepts `fdt://user@host[:ssh-port]` and uses the default FDT port.

Browse and queue files as usual. zing-gui uses SFTP to create remote upload directories, including empty folders. When the queue runs, it launches one FDT file transfer at a time and shows the Java client's output in the message log. Local download directories are created locally.

SFTP protects login, directory operations, and the JAR upload. The managed FDT listener accepts connections from the IPv4 address used for SSH and closes when the transfer or its SSH session ends. FDT carries file contents without encryption. Use direct IPv4 connections over loopback or a trusted private network. FDT file transfers start from the beginning. New downloads use a same-volume hard link to publish the completed file without overwriting a file that appeared during the transfer.

## Build on Linux

Use a C++17 compiler, GNU Make, pkg-config, and the FileZilla development dependencies listed in the [Debian source package metadata](https://deb.debian.org/debian/pool/main/f/filezilla/filezilla_3.71.0-1.dsc). The bundled configure script requires libfilezilla 0.57.0 or newer, libfzssh 1.4.0 or newer, and wxWidgets 3.2.1 or newer. On Linux with GCC, also install Boost Regex 1.76 or newer.

From the repository root, build and install into a local prefix. This works without administrator privileges.

```sh
mkdir -p build-zing-gui
cd build-zing-gui
../configure --prefix="$PWD/install" --with-pugixml=builtin
make -j"$(getconf _NPROCESSORS_ONLN)"
make install
./install/bin/zing-gui
```

zing-gui uses its own profile and cache. On Linux the default locations are `~/.config/zing-gui` and `~/.cache/zing-gui`, or the corresponding directories under `XDG_CONFIG_HOME` and `XDG_CACHE_HOME`. The first launch starts with a separate set of settings and saved sites. Upstream FileZilla update checks are disabled by default.

## Build a Windows x64 installer

Open the [MSYS2 UCRT64 shell](https://www.msys2.org/) and install the build tools and dependencies.

```sh
pacman -S --needed make gettext \
  mingw-w64-ucrt-x86_64-{gcc,pkgconf,python,nsis,boost,libfilezilla,fzssh,sqlite3,wxwidgets3.2-msw}
```

From the repository root, build and stage the Windows application, then package it with NSIS.

```sh
mkdir -p build-windows
cd build-windows
../configure --host=x86_64-w64-mingw32 --prefix="$PWD/stage" --with-pugixml=builtin
make -j"$(nproc)"
make install
python ../data/make-windows-installer.py stage zing-gui-3.71.0-windows-x64-setup.exe \
  --runtime-dir /ucrt64/bin --license-dir /ucrt64/share/licenses
```

The installer defaults to `%LOCALAPPDATA%\Programs\zing-gui` and registers a per-user Start menu shortcut and uninstall entry. It includes the Windows runtime DLLs and the bundled FDT JAR. Install OpenJRE separately to use FDT.

## Source provenance

The baseline release archive came from [Debian's FileZilla source package](https://deb.debian.org/debian/pool/main/f/filezilla/filezilla_3.71.0.orig.tar.xz). Its original license and notices are included.

SHA-256: `bb107bafc2d8fedaf3d9dbb032b967611d4e29a298b10afa3b8bdff15592cc9b`

The bundled `src/interface/resources/fdt/fdt.jar` is the unmodified [FDT 0.27.0 release asset](https://github.com/fast-data-transfer/fdt/releases/tag/0.27.0). Its SHA-256 is `213468ced6c8f76c5b38346f16c91eb7bb24cda4094a915098c02b4c01e3fe1e`. The upstream license files are in the same directory, and the JAR retains its embedded license and notice files.
