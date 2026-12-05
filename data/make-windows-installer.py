"""Package a staged 64-bit Windows build with its MinGW runtime DLLs."""

import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


SYSTEM_DLLS = set("""
advapi32 bcrypt cfgmgr32 comctl32 comdlg32 crypt32 d2d1 dbghelp dnsapi
dwmapi dwrite dxgi gdi32 gdiplus imm32 iphlpapi kernel32 mpr msvcrt
msimg32 netapi32 normaliz ntdll ole32 oleacc oleaut32 powrprof propsys
psapi rpcrt4 secur32 setupapi shell32 shlwapi ucrtbase user32 userenv
uxtheme version winhttp wininet winmm winspool ws2_32 wtsapi32
""".split())


def copy_runtime(bin_dir, runtime_dirs, objdump):
    available = {}
    for directory in [bin_dir, *runtime_dirs]:
        for path in sorted(directory.iterdir()):
            if path.suffix.lower() == ".dll" and path.is_file():
                available.setdefault(path.name.lower(), path)

    pending = sorted(bin_dir.glob("*.exe"))
    checked = set()
    while pending:
        binary = pending.pop()
        if binary.name.lower() in checked:
            continue
        checked.add(binary.name.lower())
        info = subprocess.check_output([objdump, "-p", str(binary)], text=True)
        if "file format pei-x86-64" not in info:
            raise ValueError(f"{binary} is not a 64-bit Windows binary")
        for name in re.findall(r"^\s*DLL Name:\s*([^\s]+)", info, re.MULTILINE):
            name = name.lower()
            if name.removesuffix(".dll") in SYSTEM_DLLS or name.startswith(
                ("api-ms-win-", "ext-ms-win-")
            ):
                continue
            if name not in available:
                raise ValueError(f"{binary.name} requires {name}. Add its directory with --runtime-dir.")
            dependency = available[name]
            target = bin_dir / dependency.name
            if not target.exists():
                shutil.copy2(dependency, target)
            pending.append(target)


def nsis_path(path):
    return str(path).replace("/", "\\").replace("$", "$$").replace('"', '$\\"')


def write_payload_manifest(work_dir, payload):
    files = sorted(path.relative_to(payload) for path in payload.rglob("*") if path.is_file())
    groups = {}
    for path in files:
        groups.setdefault(path.parent, []).append(path)

    lines = ["!macro InstallPayload"]
    for directory, paths in groups.items():
        out = "$INSTDIR" if directory == Path(".") else f"$INSTDIR\\{nsis_path(directory)}"
        lines.append(f'  SetOutPath "{out}"')
        for path in paths:
            lines.append(f'  File "{nsis_path(Path("payload") / path)}"')

    lines.extend(["!macroend", "", "!macro UninstallPayload"])
    for path in files:
        lines.append(f'  Delete "$INSTDIR\\{nsis_path(path)}"')
    directories = {parent for path in files for parent in path.parents if parent != Path(".")}
    for directory in sorted(directories, key=lambda path: (-len(path.parts), path)):
        lines.append(f'  RMDir "$INSTDIR\\{nsis_path(directory)}"')
    lines.append("!macroend")
    (work_dir / "payload.nsh").write_text("\n".join(lines) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", type=Path, help="install prefix containing bin/ and share/")
    parser.add_argument("output", type=Path, help="output installer .exe path")
    parser.add_argument("--runtime-dir", action="append", type=Path, default=[])
    parser.add_argument("--license-dir", type=Path, help="directory of additional dependency licenses")
    parser.add_argument("--objdump", default="objdump")
    parser.add_argument("--makensis", default="makensis")
    args = parser.parse_args()

    source_dir = Path(__file__).resolve().parent.parent
    configure = (source_dir / "configure.ac").read_text(encoding="utf-8")
    version = re.search(r"^AC_INIT\(\[zing-gui\],\[(\d+\.\d+\.\d+)\]", configure, re.MULTILINE)
    if not version:
        parser.error("could not locate the version in configure.ac")

    resources = Path("share/zing-gui/resources")
    for path in (Path("bin/zing-gui.exe"), resources / "defaultfilters.xml", resources / "fdt/fdt.jar"):
        if not (args.stage / path).is_file():
            parser.error(f"missing {args.stage / path}. Run make install for the Windows build.")

    with tempfile.TemporaryDirectory(prefix="zing-gui-installer-") as temp:
        work_dir = Path(temp)
        payload = work_dir / "payload"
        bin_dir = payload / "bin"
        bin_dir.mkdir(parents=True)
        for binary in (args.stage / "bin").iterdir():
            if binary.suffix.lower() in {".exe", ".dll"}:
                shutil.copy2(binary, bin_dir)
        copy_runtime(bin_dir, args.runtime_dir, args.objdump)
        shutil.copytree(args.stage / resources, payload / resources)
        locales = Path("share/locale")
        if (args.stage / locales).is_dir():
            shutil.copytree(args.stage / locales, payload / locales)
        shutil.copy2(source_dir / "COPYING", payload)
        shutil.copy2(source_dir / "AUTHORS", payload)
        if args.license_dir:
            shutil.copytree(args.license_dir, payload / "dependency-licenses")

        write_payload_manifest(work_dir, payload)
        shutil.copy2(source_dir / "data/zing-gui.nsi", work_dir)
        subprocess.run(
            [args.makensis, "-V3", f"-DVERSION={version[1]}", "zing-gui.nsi"],
            cwd=work_dir,
            check=True,
        )
        args.output.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(work_dir / "zing-gui-setup.exe", args.output)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        raise SystemExit(str(error))
