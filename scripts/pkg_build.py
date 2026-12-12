# SPDX-License-Identifier: GPL-3.0-or-later
"""PS5 .pkg of the app (docs/PACKAGING.md): the native folder app (dist/PPSA99587 from scripts/native_app.py build) packed as a
PS5 homebrew debug fPKG with LibProsperoPkg (packaging/pkgtool, pinned in packaging/pkgtool/UPSTREAM.json). Installable
on a jailbroken console with fPKG support (kstuff + a package installer such as etaHEN), see docs/PACKAGING.md.

Output: dist/pkg/PS5-PC-Game-Launcher-<version>[-<variant>].pkg, its .sha256 and a .json report of the same name."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

import ps5

ROOT = ps5.ROOT
LOCK = ROOT / "packaging/pkgtool/UPSTREAM.json"
PATCHES = ROOT / "packaging/pkgtool/patches"
TOOL_PROJECT = ROOT / "packaging/pkgtool/pkgtool.csproj"
OUT = ps5.DIST / "pkg"
STAGE = ps5.BUILD / "pkg-stage"
TOOL_OUT = ps5.BUILD / "pkgtool"
PKG_NAME = "PS5-PC-Game-Launcher-{version}.pkg"
# .NET on macOS has no SHA3-256 (System.Security.Cryptography.SHA3_256.IsSupported is false), which the PS5 PFS needs for
# its keys and digests: on macOS the tool is built and run in the official .NET SDK container (Linux, OpenSSL 3), with the
# repository mounted at the same path and the NuGet cache kept in .toolchain/nuget.
DOTNET_IMAGE = "mcr.microsoft.com/dotnet/sdk:10.0"
NUGET_CACHE = ROOT / ".toolchain/nuget"


def dotnet(args):
    """The dotnet command line: in the container on macOS, the host SDK elsewhere."""
    if sys.platform != "darwin":
        if not shutil.which("dotnet"):
            raise RuntimeError("Brak .NET SDK 10 (dotnet).")
        return ["dotnet", *map(str, args)]
    if not shutil.which("docker"):
        raise RuntimeError("Na macOS pakiet budujemy w kontenerze .NET (brak SHA3 w .NET dla macOS): uruchom Docker Desktop.")
    NUGET_CACHE.mkdir(parents=True, exist_ok=True)
    return ["docker", "run", "--rm", "-v", f"{ROOT}:{ROOT}", "-v", f"{NUGET_CACHE}:/root/.nuget/packages", "-w", str(ROOT),
            "-e", "DOTNET_CLI_TELEMETRY_OPTOUT=1", "-e", "DOTNET_NOLOGO=1", DOTNET_IMAGE, "dotnet", *map(str, args)]


def pkg_version(version):
    """Package version "NN.NN" (the library's Version): MAJOR.MINOR of the app version; the patch number is in the file
    name and in param.json contentVersion (docs/VERSIONING.md)."""
    major, minor, _ = (int(part) for part in version.split("."))
    if minor > 99:
        raise RuntimeError("Wersja pakietu PS5 ma postac NN.NN: MINOR musi byc <= 99.")
    return f"{major:02d}.{minor:02d}"


def stage(app, files):
    """Exactly the package files (PACKAGE_FILES order) in a clean folder; nothing else of dist/ goes into the pkg."""
    if STAGE.exists():
        shutil.rmtree(STAGE)
    for name in files:
        source = app / name
        if not source.is_file() or source.is_symlink():
            raise RuntimeError(f"Brak pliku pakietu: {name}")
        target = STAGE / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
    return STAGE


def library():
    """Checkout of LibProsperoPkg at the pinned revision (fetched once into .toolchain)."""
    lock = json.loads(LOCK.read_text())
    checkout = ROOT / lock["checkout"]
    if not checkout.is_dir():
        checkout.parent.mkdir(parents=True, exist_ok=True)
        ps5.run(["git", "clone", "--quiet", lock["repository"], checkout])
    head = subprocess.run(["git", "-C", str(checkout), "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    if head != lock["revision"]:
        ps5.run(["git", "-C", checkout, "fetch", "--quiet", "origin", lock["revision"]])
        ps5.run(["git", "-C", checkout, "checkout", "--quiet", "--detach", lock["revision"]])
    # Our managed checkout: back to the pinned revision exactly, then our patches (packaging/pkgtool/patches, docs/PACKAGING.md §6).
    ps5.run(["git", "-C", checkout, "checkout", "--quiet", "--", "."])
    for patch in sorted(PATCHES.glob("*.patch")):
        ps5.run(["git", "-C", checkout, "apply", "--whitespace=nowarn", patch])
    return checkout, lock


def build_tool(checkout):
    # obj/ of a build on the other platform (host SDK vs container) would mix restore data: always restore afresh.
    for obj in (ROOT / "packaging/pkgtool/obj", checkout / "src/LibProsperoPkg/obj"):
        shutil.rmtree(obj, ignore_errors=True)
    ps5.run(dotnet(["build", TOOL_PROJECT, "-c", "Release", "-nologo", "-v", "quiet",
                    f"-p:LibProsperoPkgDir={checkout}", "-o", TOOL_OUT]))
    return TOOL_OUT / "ps5pcgl-pkgtool.dll"


RAW_MODULES = {"eboot.bin": "eboot.elf", "sce_module/libc.prx": "libc.raw.elf"}   # variant "b": file -> raw ELF of the build


def package_name(version, sign="b", diagnostic=False):
    """PS5-PC-Game-Launcher-<version>.pkg; a diagnostic one "-diag-<sign>", the other signing of a distribution one "-<sign>"."""
    suffix = f"-diag-{sign}" if diagnostic else "" if sign == "b" else f"-{sign}"
    return PKG_NAME.format(version=version + suffix)


def build_pkg(app, package, files, sign="b", diagnostic=False, raw_dir=None):
    """Packs app (the verified native package described by native-build-info.json) into dist/pkg.
    sign "a": the modules as native_app signed them (the folder install's bytes); "b" (default since 2026-11-02, the "a"
    package did not start from a .pkg): eboot.bin and sce_module/libc.prx from the build's raw ELFs, fake-signed by
    LibProsperoPkg (docs/PACKAGING.md §6)."""
    if sign not in ("a", "b"):
        raise RuntimeError(f"Nieznany wariant podpisu: {sign}")
    version = package["version"]
    param = json.loads((app / "sce_sys/param.json").read_text())
    if param.get("contentVersion") != ps5.content_version(version):
        raise RuntimeError("param.json pakietu nie ma contentVersion tej wersji; zbuduj aplikacje ponownie.")
    if package.get("diagnostics", {}).get("log_host") and not diagnostic:
        raise RuntimeError("Pakiet do dystrybucji budujemy bez --log-host (diagnostyka UDP do Maca): native_app.py pkg.")
    for name in files:
        if ps5.sha256(app / name) != package["files_sha256"][name]:
            raise RuntimeError(f"{name}: plik nie pasuje do native-build-info.json.")
    raw = {}
    if sign == "b":
        for name, raw_name in RAW_MODULES.items():
            path = Path(raw_dir or "") / raw_name
            if not path.is_file() or ps5.sha256(path) != package.get("raw_sha256", {}).get(raw_name):
                raise RuntimeError(f"{raw_name}: surowy ELF nie pasuje do builda; zbuduj aplikacje ponownie.")
            raw[name] = path
    checkout, lock = library()
    tool = build_tool(checkout)
    source = stage(app, files)
    for name, path in raw.items():
        shutil.copy2(path, source / name)   # pkgtool fake-signs these in the staged folder
    work = OUT / ".work"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    title = param["localizedParameters"]["en-US"]["titleName"]
    print("Pakowanie (LibProsperoPkg; postep ponizej)…", flush=True)
    run = subprocess.run(dotnet([tool, source, work, param["contentId"], title, pkg_version(version), *([",".join(raw)] if raw else [])]),
                         stdout=subprocess.PIPE, text=True)   # stderr (progress) straight to the terminal
    if run.returncode:
        raise RuntimeError("Budowanie pakietu nie powiodlo sie (szczegoly wyzej).")
    report = json.loads(run.stdout.strip().splitlines()[-1])
    built = Path(report["output"])
    if not built.is_file() or built.stat().st_size < 1024 * 1024:
        raise RuntimeError("Narzedzie nie utworzylo pakietu.")
    target = OUT / package_name(version, sign, diagnostic)
    built.replace(target)
    shutil.rmtree(work)
    staged = {name: ps5.sha256(source / name) for name in files}   # after the fake-signing of variant "b"
    digest = hashlib.sha256(target.read_bytes()).hexdigest()
    (OUT / (target.name + ".sha256")).write_text(f"{digest}  {target.name}\n")
    info = {"version": version, "build_id": package["build_id"], "content_id": param["contentId"],
            "content_version": param["contentVersion"], "pkg_version": pkg_version(version), "file": target.name,
            "bytes": target.stat().st_size, "sha256": digest, "files_sha256": staged,
            "library": {"repository": lock["repository"], "revision": lock["revision"], "license": lock["license"]},
            "launch_ready": report["launch_ready"], "issues": report["issues"], "modules": report["modules"],
            "warnings": report["warnings"], "sign": sign, "fake_signed": report.get("fake_signed", []),
            "diagnostic": bool(diagnostic), "log_host": package.get("diagnostics", {}).get("log_host", ""),
            "runtime_test": "NOT_RUN_ON_PS5"}
    (OUT / (target.name[:-4] + ".json")).write_text(json.dumps(info, indent=2) + "\n")
    print(f"Gotowy pakiet {target} ({info['bytes']} B, sha256 {digest[:16]}…)", flush=True)
    return info
