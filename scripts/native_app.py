#!/usr/bin/env python3
"""Build a ShadowMount+ folder app and an exclusive first-install payload."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile

import ps5
import native_imports
from diagnostics import Capture

ROOT = ps5.ROOT
VENDOR = ROOT / "third_party/native-app"
WORK = ps5.BUILD / "native"
HOST = ps5.BUILD / "native-host"
TITLE = "PPSA99587"
APP = ps5.DIST / TITLE
SHIM_SHA = "e6ff45d16adf687855cc3b33b0c8a4132b6504360b221e0a34c7e99fb3ba0036"
# Package layout (docs/DEPLOYMENT.md): the four original files, the Lapy /data
# helper (<app0>/lapy.elf, src/main.c) and the psfwd tile template with its
# launcher (<app0>/psfwd, src/psfwd_tile.c, src/runtime_launch.c). The table
# order is the publish order: param.json stays last.
BASE_FILES = ["eboot.bin", "sce_module/libc.prx", "sce_sys/icon0.png", "sce_sys/param.json"]
ONLINE_HOSTS = ["steam-online/steam.exe", "steam-online/steam-ceg.exe"]
PACKAGE_FILES = ["eboot.bin", "sce_module/libc.prx", "sce_sys/icon0.png", "lapy.elf", "psfwd/eboot.bin",
                 "psfwd/sce_module/libc.prx", "psfwd/launcher.elf", "sce_sys/pic0.dds", "sce_sys/pic1.dds",
                 *ONLINE_HOSTS, "sce_sys/param.json"]
PW_LOCK = ROOT / "third_party/prospero-win/UPSTREAM.json"
LAPY = ps5.TOOLS / "runtime/lapy" / TITLE / "lapy.elf"
PSFWD = ROOT / "third_party/ps5-forwarder-format"
PSFWD_HEADER = ROOT / "src/psfwd_tile.h"
PSFWD_WORK = ps5.BUILD / "forwarder"
PSFWD_PORT = 10197
PSFWD_MACROS = {"eboot.bin": "PSFWD_EBOOT_SHA256", "sce_module/libc.prx": "PSFWD_LIBC_SHA256",
                "launcher.elf": "PSFWD_LAUNCHER_SHA256"}


def companions(forwarder=None):
    """Verified package inputs. With no fork manifest, use the upstream template."""
    lapy = json.loads(PW_LOCK.read_text())["build"]["lapy"]
    if lapy.get("target_title") != TITLE:
        raise RuntimeError("Helper Lapy w UPSTREAM.json nie jest zbudowany dla PPSA99587.")
    sources = {"lapy.elf": (LAPY, lapy["helper_sha256"])}
    built = LAPY.parent / "lapy-manifest.json"
    if built.is_file():
        info = json.loads(built.read_text())
        if (info.get("elf_sha256"), info.get("build_id"), info.get("target_title")) != (
                lapy["helper_sha256"], lapy["helper_build_id"], TITLE):
            raise RuntimeError("lapy-manifest.json nie odpowiada przypietemu helperowi Lapy.")
    if forwarder is None:
        upstream = json.loads((PSFWD / "UPSTREAM.json").read_text())["files_sha256"]
        header = PSFWD_HEADER.read_text()
        for name, macro in PSFWD_MACROS.items():
            digest = upstream["template/" + name]
            if f'#define {macro} "{digest}"' not in header:
                raise RuntimeError(f"src/psfwd_tile.h ({macro}) nie zgadza sie z UPSTREAM.json szablonu psfwd.")
            sources["psfwd/" + name] = (PSFWD / "template" / name, digest)
    else:
        for name in PSFWD_MACROS:
            sources["psfwd/" + name] = (PSFWD_WORK / "template" / name, forwarder["files_sha256"][name])
    for name, (path, digest) in sources.items():
        if not path.is_file():
            hint = "; zbuduj helper: python3 scripts/runtime_build.py lapy" if name == "lapy.elf" else ""
            raise RuntimeError(f"Brak pliku pakietu {name}: {path}{hint}")
        if ps5.sha256(path) != digest:
            raise RuntimeError(f"{name}: suma nie zgadza sie z manifestem.")
    return sources


def stage_online(app):
    """Build the two freestanding PEs locally and verify the same pins as the installer."""
    root = ROOT / "steam_online"
    ps5.run(["sh", root / "build_hosts.sh"], cwd=ROOT)
    table = re.search(r"host_sha\[\]\s*=\s*\{([^}]+)\}", (root / "client.c").read_text())
    pins = re.findall(r'"([0-9a-f]{64})"', table[1]) if table else []
    if len(pins) != len(ONLINE_HOSTS):
        raise RuntimeError("Steam host pins missing")
    (app / "steam-online").mkdir(exist_ok=True)
    for name, digest in zip(ONLINE_HOSTS, pins):
        source = ps5.BUILD / name
        if ps5.sha256(source) != digest:
            raise RuntimeError(f"{name}: Steam host digest mismatch")
        shutil.copyfile(source, app / name)
        if ps5.sha256(app / name) != digest:
            raise RuntimeError(f"{name}: staged Steam host digest mismatch")


def stage_companions(app, forwarder=None):
    """Copies the verified companions into the package folder; returns their sums."""
    staged = {}
    for name, (source, digest) in companions(forwarder).items():
        target = app / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
        if ps5.sha256(target) != digest:
            raise RuntimeError(f"Kopia {name} w pakiecie ma inna sume.")
        staged[name] = digest
    return staged


def _blob(out, blobs, data):
    """One C array per distinct content: unchanged files (libc.prx in both
    places, icon, param.json) are embedded once in the installer and updater."""
    digest = hashlib.sha256(data).hexdigest()
    if digest not in blobs:
        if not data:
            raise RuntimeError("Pusty plik pakietu.")
        blobs[digest] = (f"blob_{len(blobs)}", len(data))
        out.write(f"static const unsigned char {blobs[digest][0]}[] = {{\n")
        for offset in range(0, len(data), 32):
            out.write(",".join(str(v) for v in data[offset:offset+32]) + ",\n")
        out.write("};\n")
    return blobs[digest][0]


def write_install_data(path, folder, files):
    """install_data.h for the installer and repair; returns the embedded bytes."""
    blobs = {}
    with path.open("w") as out:
        rows = [(name, _blob(out, blobs, (folder / name).read_bytes())) for name in files]
        out.write("static const struct { const char *path; const unsigned char *data; size_t size; } install_files[] = {\n")
        for name, blob in rows:
            out.write(f'{{"{name}",{blob},sizeof({blob})}},\n')
        out.write("};\n")
    return sum(size for _, size in blobs.values())


def update_plan(old, new):
    """[(name, present in the previous package)] in PACKAGE_FILES order. A
    package from before the companions gets them as new files (old NULL)."""
    previous, current = set(old["files_sha256"]), set(new["files_sha256"])
    if current != set(PACKAGE_FILES) or not set(BASE_FILES) <= previous <= set(PACKAGE_FILES):
        raise RuntimeError("Nieoczekiwany zestaw plikow aktualizacji.")
    return [(name, name in previous) for name in PACKAGE_FILES]


def unchanged(old_sha256, name, digest):
    """O18: the installed manifest (files_sha256 of the previous package) names this digest for the file."""
    return isinstance(old_sha256, dict) and isinstance(digest, str) and old_sha256.get(name) == digest


def write_update_data(path, old_folder, new_folder, plan, old_sha256=None):
    """update_data.h for console/update_screen.c; returns the embedded bytes.
    The previous package is identified by size + SHA-256 only (no old bytes), so
    the updater stays about one package big (pldmgr, docs/DEPLOYMENT.md).
    O18 (docs/DEPLOYMENT.md "Pliki bez zmian"): a file of the previous package whose bytes are the new
    file's (same size and SHA-256 of the copy kept on this computer, and - when old_sha256, the
    installed manifest's digests, names that same digest) is not embedded: its row has data NULL and
    the updater verifies the installed file's digest and package mode before keeping it. No manifest
    (old_sha256 None, not a dict) or no digest for the file = written as before."""
    blobs = {}
    with path.open("w") as out:
        rows = []
        for name, present in plan:
            old = (old_folder / name).read_bytes() if present else None
            digest = hashlib.sha256(old).hexdigest() if old is not None else None
            previous = f'"{digest}",{len(old)}' if old is not None else "NULL,0"
            data = (new_folder / name).read_bytes()
            if old is not None and old == data and unchanged(old_sha256, name, digest):
                rows.append((name, previous, None, len(data)))   # unchanged: kept on the console, nothing embedded
                continue
            rows.append((name, previous, _blob(out, blobs, data), None))
        out.write("static const struct {const char *path;const char *old_sha256;size_t old_size;"
                  "const unsigned char *data;size_t size;mode_t mode;} update_files[] = {\n")
        for name, previous, new, kept in rows:
            data_size = f"NULL,{kept}" if new is None else f"{new},sizeof({new})"
            out.write(f'{{"{name}",{previous},{data_size},0{release_mode(name):o}}},\n')
        out.write("};\n")
    return sum(size for _, size in blobs.values())


def kept_files(old_folder, new_folder, plan, old_sha256=None):
    """Names write_update_data leaves out (unchanged), for update-build-info.json."""
    kept = []
    for name, present in plan:
        if not present:
            continue
        old, new = (old_folder / name).read_bytes(), (new_folder / name).read_bytes()
        digest = hashlib.sha256(old).hexdigest()
        if old == new and unchanged(old_sha256, name, digest):
            kept.append(name)
    return kept


# --- GPU flavour (RADV linked statically; docs/GPU_RENDERER.md) -------------
# Recipe ported from PS5_Vulkan f410e67 tools/radv-link.sh and
# PS5_VulkanTemplate 91179df ps5/tools/link-title.sh (GPL-3.0-or-later / MIT).
GPU_WRAPS = ["pthread_create", "pthread_join", "pthread_detach", "fclose", "fflush",
             "malloc", "calloc", "realloc", "free", "posix_memalign", "aligned_alloc", "memalign",
             "malloc_usable_size", "reallocf", "reallocarray", "getline", "getdelim"]
GPU_DEFSYMS = ["qsort_r", "mkstemps", "openlog", "popen", "pclose", "open_memstream", "__xuname", "__assert",
               "__memset_chk", "regcomp", "regexec", "regfree", "regerror", "localtime_r", "newlocale",
               "freelocale", "strtod_l", "strtof_l", "dladdr", "utimensat", "localeconv_l", "strtoll_l",
               "strtoull_l", "strtold_l", "snprintf_l", "sscanf_l", "asprintf_l", "strcoll_l", "strxfrm_l",
               "strftime_l", "wcscoll_l", "wcsxfrm_l", "btowc_l", "wctob_l", "iswctype_l", "mbrlen_l",
               "mbrtowc_l", "mbsrtowcs_l", "mbsnrtowcs_l", "wcrtomb_l", "wcsnrtombs_l", "mbtowc_l",
               "___mb_cur_max_l", "___runetype_l", "___tolower_l", "___toupper_l", "__runes_for_locale",
               "catopen", "catgets", "catclose", "backtrace", "backtrace_symbols_fd",
               "__cxa_thread_atexit_impl", "arc4random", "arc4random_buf", "arc4random_uniform", "gmtime_r",
               "statvfs", "fstatvfs", "futimens", "clock_nanosleep", "getaddrinfo", "freeaddrinfo",
               "if_nameindex", "if_freenameindex", "opendir", "fdopendir", "readdir", "rewinddir", "dirfd",
               "closedir", "nl_langinfo", "nl_langinfo_l", "getpwuid_r", "posix_fallocate", "access",
               "openat", "unlinkat", "fchmodat", "fstatat", "mkdirat", "renameat", "memfd_create"]
# Bound only when the platform library defines ps5_<name> (newer SDK fork pins).
GPU_OPTIONAL_DEFSYMS = ["localeconv", "strcasestr", "mkstemp", "readlink", "link", "symlink"]


def gpu_crt(text):
    """CRT for the GPU flavour: IEEE FP state before constructors (ps5_fp_ieee)."""
    declaration = "    void _init_env(void *process_parameters);\n"
    call = "    _init_env(process_parameters);\n"
    if text.count(declaration) != 1 or text.count(call) != 1:
        raise RuntimeError("Nieoczekiwany app_crt.cpp: nie mozna dodac ps5_fp_ieee().")
    text = text.replace(declaration, declaration + "    void ps5_fp_ieee(void);\n")
    return text.replace(call, "    /* PS5Steam --gpu: titles start with FTZ/DAZ on; RADV/ACO need IEEE. */\n"
                        "    ps5_fp_ieee();\n" + call)


def defined_symbols(llvm, path):
    # Read the whole listing (never pipe into grep -q: SIGPIPE, see radv-link.sh).
    listing = ps5.run([llvm / "llvm-nm", "--defined-only", path], capture_output=True, text=True).stdout
    return {line.split()[-1] for line in listing.splitlines() if len(line.split()) >= 3}


def gpu_link_recipe(llvm, radv, work):
    """Returns (linker script args, inputs, flags) for prospero-lld."""
    sdk_lib = ps5.SDK / "target/lib"
    archive = radv / "lib/libvulkan_radeon.ps5.a"
    platform = radv / "lib/libps5platform.a"
    builtins = radv / "lib/libclang_rt.builtins-x86_64.a"
    for path in [archive, platform, builtins, radv / "ld/ps5-pie-unwind.ld", *[sdk_lib / name for name in
                 ["libc++.a", "libc++abi.a", "libunwind.a"]]]:
        if not path.is_file():
            raise RuntimeError(f"Brak wejscia linkowania GPU: {path}")
    script = ["-T", radv / "ld/ps5-pie-unwind.ld", "-L", VENDOR]
    inputs = ["-L", sdk_lib, "--whole-archive", archive, "--no-whole-archive", "--start-group", sdk_lib / "libc++.a",
              sdk_lib / "libc++abi.a", sdk_lib / "libunwind.a", builtins, platform, "--end-group"]
    flags = [f"--wrap={name}" for name in GPU_WRAPS]
    names = list(GPU_DEFSYMS)
    platform_symbols = defined_symbols(llvm, platform)
    missing = [name for name in names if "ps5_" + name not in platform_symbols]
    if missing:
        raise RuntimeError(f"libps5platform.a nie definiuje: {', '.join(missing[:8])}")
    names += [name for name in GPU_OPTIONAL_DEFSYMS if "ps5_" + name in platform_symbols]
    flags += [f"--defsym={name}=ps5_{name}" for name in names]
    local = work / "radv-platform-local.map"
    local.write_text("{\n    local:\n" + "".join(f"        {name};\n" for name in names) + "};\n")
    flags += ["--version-script", local]
    return script, inputs, flags, names


def gpu_post_link_checks(llvm, elf, stubs, names):
    dynamic = ps5.run([llvm / "llvm-readelf", "-d", elf], capture_output=True, text=True).stdout
    for soname in ["libSceAgc.sprx", "libSceAgcDriver.sprx"]:
        if f"[{soname}]" not in dynamic:
            raise RuntimeError(f"Wariant GPU musi importowac {soname}.")
    undefined = ps5.run([llvm / "llvm-nm", "-D", "--undefined-only", elf], capture_output=True, text=True).stdout
    imports = {line.split()[-1].split("@")[0] for line in undefined.splitlines()
               if len(line.split()) >= 2}
    # Mesa's absent entry points are hidden weak references resolved to NULL at
    # link time; a weak import left in .dynsym has no provider for the title
    # converter (archive built without -fvisibility-externs-nodllstorageclass=keep).
    weak = sorted(line.split()[-1].split("@")[0] for line in undefined.splitlines()
                  if len(line.split()) >= 2 and line.split()[-2] == "w")
    if weak:
        raise RuntimeError(f"Slabe importy bez dostawcy ({len(weak)}), np. {weak[0]}; przebuduj RADV.")
    if "localeconv" in names and "localeconv" in imports:
        raise RuntimeError("localeconv nie zostal zwiazany z ps5_localeconv.")
    return check_eboot_providers(llvm, stubs, imports)


def check_eboot_providers(llvm, stubs, imports):
    def exports():
        for stub in sorted(stubs.glob("*.so")):
            if native_imports.title_provider(stub.name):
                listing = ps5.run([llvm / "llvm-nm", "-D", "-g", "-j", "--defined-only", stub],
                                  capture_output=True, text=True).stdout
                for symbol in listing.split():
                    yield stub.name, symbol
    return native_imports.check_title_providers("eboot.bin", imports, exports())


def gpu_link(llvm, env, radv, objdir, crt, objects, archives, stubs, pie):
    """Links the GPU flavour PIE (recipe above) and runs the post-link checks.
    Returns the sorted dynamic imports."""
    script, gpu_inputs, gpu_flags, gpu_names = gpu_link_recipe(llvm, radv, objdir)
    ps5.run([ps5.SDK / "bin/prospero-lld", *script, "--eh-frame-hdr", *gpu_flags,
             "--version-script", VENDOR / "app-symbols.map", "--exclude-libs=ALL", "-e", "_start", "-o", pie, crt, *objects, *archives, *gpu_inputs, "--as-needed", *sorted(stubs.glob("*.so"))],
            env=env)
    return gpu_post_link_checks(llvm, pie, stubs, gpu_names)


# Home tile icon (item 67 rebrand; docs/REBRAND.md "Kafelek na Home"): a monitor with "PS5" and the name below.
ICON_SCRIPT = ("from PIL import Image,ImageDraw,ImageFont; import sys; "
               "im=Image.new('RGB',(512,512),'#172638'); d=ImageDraw.Draw(im); "
               "d.rounded_rectangle((96,96,416,300),radius=28,outline='#7eccef',width=10); "
               "d.rectangle((226,300,286,350),fill='#7eccef'); "
               "d.rounded_rectangle((176,346,336,362),radius=8,fill='#7eccef'); "
               "f=ImageFont.truetype(sys.argv[1],120); d.text((256,203),'PS5',font=f,fill='#edf4f8',anchor='mm'); "
               "f=ImageFont.truetype(sys.argv[1],50); "
               "d.text((256,416),'PC GAME LAUNCHER',font=f,fill='#7eccef',anchor='mm'); im.save(sys.argv[2])")


def render_icon(target):
    ps5.run([ps5.render_python(), "-c", ICON_SCRIPT, ROOT / "assets/fonts/BarlowSemiCondensed-SemiBold.ttf", target])


# The repository carries the icon and the real contentVersion for catalogues that read them from the release tag
# (docs/RELEASE.md "ProsperoStore"): packaging/sce_sys/icon0.png = render_icon's bytes (deterministic, Pillow pinned in
# requirements-render.txt), packaging/sce_sys/param.json contentVersion = VERSION. tests/test_update.py keeps both in step.
REPO_ICON = ROOT / "packaging/sce_sys/icon0.png"


def repo_metadata_check(source=None):
    """Stop when packaging/sce_sys/param.json's contentVersion is not VERSION's or (with source: the built folder) its
    sce_sys/icon0.png differs from packaging/sce_sys/icon0.png: a public release must match what the repository shows."""
    version = (ROOT / "VERSION").read_text().strip()
    committed = json.loads((ROOT / "packaging/sce_sys/param.json").read_text()).get("contentVersion")
    if committed != ps5.content_version(version):
        raise SystemExit(f"packaging/sce_sys/param.json: contentVersion {committed} != {ps5.content_version(version)} (VERSION {version})")
    if source is not None and (source / "sce_sys/icon0.png").read_bytes() != REPO_ICON.read_bytes():
        raise SystemExit("sce_sys/icon0.png pakietu rozni sie od packaging/sce_sys/icon0.png: zapisz nowa ikone w repozytorium")


# Home screen background (docs/PACKAGING.md "Tło na ekranie głównym"): scripts/home_background.py draws 3840x2160 RGBA,
# packaging/bc7_dds.c turns it into BC7 DDS. pic0.dds (selected tile) and pic1.dds (launch transition) share the bytes.
def render_background(sce_sys):
    HOST.mkdir(parents=True, exist_ok=True)
    tool, png, rgba = HOST / "bc7_dds", HOST / "home-background.png", HOST / "home-background.rgba"
    ps5.run(["/usr/bin/clang", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", ROOT / "packaging/bc7_dds.c", "-lm", "-o", tool])
    ps5.run([ps5.render_python(), ROOT / "scripts/home_background.py", png, rgba])
    ps5.run([tool, "3840", "2160", rgba, sce_sys / "pic0.dds"])
    shutil.copy2(sce_sys / "pic0.dds", sce_sys / "pic1.dds")


def write_param(target, version):
    """sce_sys/param.json from packaging/sce_sys/param.json with contentVersion of the app version (docs/VERSIONING.md)."""
    param = json.loads((ROOT / "packaging/sce_sys/param.json").read_text())
    param["contentVersion"] = ps5.content_version(version)
    target.write_text(json.dumps(param, indent=2, ensure_ascii=False) + "\n")


# Steam presence payload (docs/PLAYTIME.md section 2, console/presence_payload.c): an elfldr payload embedded in the
# app (build/presence_elf.h -> steam_presence_embedded) and sent by the app right before a Steam game starts. It is
# never uploaded through pldmgr (no PLDMGR_OURS prefix, no retention slot). Same Steam session code as the app.
PRESENCE_SOURCES = ["steam_presence.c", "steam_native.c", "steam_session_store.c", "session_store.c", "private_store.c",
                    "settings_platform.c", "steam_artwork.c", "steam_vdf.c", "steam_wire.c", "steam_transport.c", "steam_cm.c",
                    "steam_inflate.c", "memory_budget.c", "net_platform.c", "tls_platform.c", "contract_json.c", "qr_code.c",
                    "diagnostics.c"]
PRESENCE_LIMIT = 2 * 1024 * 1024   # STEAM_PRESENCE_ELF_LIMIT


def presence_header(path, data):
    """build/presence_elf.h: the payload bytes as one C array (only the native app includes it)."""
    with path.open("w") as out:
        out.write("/* Generated by scripts/native_app.py (Steam presence payload). */\n")
        out.write("static const unsigned char presence_elf[] = {\n")
        for offset in range(0, len(data), 32):
            out.write(",".join(str(v) for v in data[offset:offset+32]) + ",\n")
        out.write("};\n")


def build_presence(env, tls_source, tls_archive):
    """console/presence_payload.c + the Steam session modules (PS5PCGL_NATIVE_APP flavour as the transport probe;
    --gc-sections drops the app-only AppContent/Sysmodule paths). Uses build/build_info.h of the app build."""
    work = WORK / "presence"
    work.mkdir(parents=True, exist_ok=True)
    output = work / "presence.elf"
    ps5.run([ps5.payload_clang(env["LLVM_CONFIG"]), "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror", "-ffunction-sections",
             "-fdata-sections", "-Wl,--gc-sections", f"-ffile-prefix-map={ROOT}=.", "-DPS5PCGL_NATIVE_APP=1",
             "-I", ps5.BUILD, "-I", ROOT / "src", "-I", tls_source / "include", '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
             "-o", output, ROOT / "console/presence_payload.c", *[ROOT / "src" / name for name in PRESENCE_SOURCES],
             tls_archive, "-lSceNet"], env=env, cwd=ROOT)
    ps5.check_payload(output)
    data = output.read_bytes()
    if data[:7] != b"\x7fELF\x02\x01\x01" or struct.unpack_from("<HH", data, 16) != (3, 62):
        raise RuntimeError("Payload obecnosci: nieoczekiwany typ ELF.")
    if len(data) > PRESENCE_LIMIT:
        raise RuntimeError(f"Payload obecnosci przekracza {PRESENCE_LIMIT} bajtow.")
    presence_header(ps5.BUILD / "presence_elf.h", data)
    return {"sha256": ps5.sha256(output), "bytes": len(data), "sources": ["console/presence_payload.c",
            *["src/" + name for name in PRESENCE_SOURCES]], "embedded_in": "eboot.bin", "pldmgr": False}


# Tile remover (docs/GAME_TILES.md, console/tile_remover_payload.c): ShadowMountPlus refuses games/uninstall while a title
# runs, so the app sends this one-shot payload to elfldr to unregister a retired tile. Embedded (build/tile_remover_elf.h).
REMOVER_LIMIT = 256 * 1024   # PSFWD_REMOVER_ELF_LIMIT


def build_remover(env):
    work = WORK / "remover"
    work.mkdir(parents=True, exist_ok=True)
    output = work / "tile_remover.elf"
    ps5.run([ps5.payload_clang(env["LLVM_CONFIG"]), "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror", f"-ffile-prefix-map={ROOT}=.",
             "-I", ROOT / "src", "-o", output, ROOT / "console/tile_remover_payload.c",
             "-lSceIpmi", "-lSceAppInstUtil", "-lSceUserService", "-lSceSystemService"], env=env, cwd=ROOT)
    ps5.check_payload(output)
    data = output.read_bytes()
    if data[:7] != b"\x7fELF\x02\x01\x01" or struct.unpack_from("<HH", data, 16) != (3, 62):
        raise RuntimeError("Payload usuwania kafelka: nieoczekiwany typ ELF.")
    if len(data) > REMOVER_LIMIT:
        raise RuntimeError(f"Payload usuwania kafelka przekracza {REMOVER_LIMIT} bajtow.")
    with (ps5.BUILD / "tile_remover_elf.h").open("w") as out:
        out.write("/* Generated by scripts/native_app.py (tile remover payload). */\n")
        out.write("static const unsigned char tile_remover_elf[] = {\n")
        for offset in range(0, len(data), 32):
            out.write(",".join(str(v) for v in data[offset:offset+32]) + ",\n")
        out.write("};\n")
    return {"sha256": ps5.sha256(output), "bytes": len(data), "sources": ["console/tile_remover_payload.c"],
            "embedded_in": "eboot.bin", "pldmgr": False}


def private_runtime_version():
    """PS5PCGL_PRIVATE_RUNTIME_VERSION of src/runtime_prospero.h (the runtime this app selects and launches)."""
    import re
    match = re.search(r'#define PS5PCGL_PRIVATE_RUNTIME_VERSION "([^"]+)"', (ROOT / "src/runtime_prospero.h").read_text())
    if not match:
        raise SystemExit("Brak PS5PCGL_PRIVATE_RUNTIME_VERSION w src/runtime_prospero.h")
    return match.group(1)


def release_host():
    """Bytes of dist/release/runtime-<version>/pw.bin for the release zip: copied to a temporary file first, the copy checked
    against pw_bin_sha256 of release.json (written by `runtime_build.py publish` next to it), and exactly those bytes packed.
    A clear stop when it is missing, another file, or a link anywhere on the way (dist, dist/release, the runtime folder)."""
    version = private_runtime_version()
    folder = ps5.DIST / "release" / f"runtime-{version}"
    host, meta = folder / "pw.bin", folder / "release.json"
    for link in [ps5.DIST, ps5.DIST / "release", folder, host, meta]:
        if link.is_symlink():
            raise SystemExit(f"dist/release/runtime-{version}: pw.bin / release.json / ich foldery nie moga byc dowiazaniami")
    if not host.is_file() or host.stat().st_size == 0 or not meta.is_file():
        raise SystemExit(f"Brak dist/release/runtime-{version}/pw.bin albo release.json: najpierw `python3 scripts/runtime_build.py publish` "
                         f"(runtime {version}, pw.bin trafia do zipu aplikacji)")
    info = json.loads(meta.read_text())
    expected = info.get("pw_bin_sha256", "")
    with tempfile.TemporaryDirectory() as work:
        copy = Path(work) / "pw.bin"
        shutil.copyfile(host, copy, follow_symlinks=False)
        data = copy.read_bytes()
    if info.get("version") != version or not expected or hashlib.sha256(data).hexdigest() != expected:
        raise SystemExit(f"dist/release/runtime-{version}/pw.bin nie zgadza sie z release.json (pw_bin_sha256 / version)")
    return data


def release_links(source):
    """Stop when dist, the title folder or any PACKAGE_FILES entry (or a folder on its way) is a link."""
    for name in PACKAGE_FILES:
        chain = [ps5.DIST, source] + [source / part for part in Path(name).parents if str(part) != "."] + [source / name]
        if any(link.is_symlink() for link in chain):
            raise SystemExit(f"{TITLE}/{name}: dowiazanie w pakiecie wydania")


def release_mode(name):
    """Mode for release ZIPs and native updates, matching app_update's mode policy."""
    return 0o755 if name.endswith((".bin", ".elf", ".prx", ".sprx")) else 0o644


RUNTIME_ASSET_CHECK = ROOT / "scripts" / "release_check_runtime_assets.py"


def runtime_asset_check():
    """Release gate (docs/RELEASE.md): the runtime and prefix template assets the app pins (src/runtime_pin_data.h) must be
    downloadable from GitHub byte for byte - scripts/release_check_runtime_assets.py, exit 0 only then. Anything else stops
    the release before the build (an app pinning a runtime nobody can download would fail on every console)."""
    result = subprocess.run([sys.executable, str(RUNTIME_ASSET_CHECK)])
    if result.returncode != 0:
        raise SystemExit(f"Zasoby runtime'u niedostepne lub inne niz przypiete (release_check_runtime_assets.py kod "
                         f"{result.returncode}): najpierw wydanie runtime-<wersja> na GitHubie, potem wydanie aplikacji")


def release_zip(prerelease=False, skip_runtime_asset_check=False):
    """Public release (docs/RELEASE.md): a build without this computer's addresses, packed as PPSA99587-<version>.zip
    (prerelease: PPSA99587-<version>-test.zip, a name the catalogue bot never matches, docs/VERSIONING.md §4)
    with the PPSA99587/ folder at the top (prosperostore.net), plus its SHA-256 line (of the zip).
    Exactly PACKAGE_FILES of the built folder (no walk: nothing else that happens to lie there) plus the private runtime's
    host PPSA99587/pw.bin (/app0/pw.bin): the runtime downloaded by the app does not have it (docs/NIGHT_PLAN_2026-12-13.md
    decisions); it comes from dist/release/runtime-<PS5PCGL_PRIVATE_RUNTIME_VERSION>/pw.bin, checked against release.json."""
    import zipfile
    # the runtime assets first (docs/RELEASE.md): --skip-runtime-asset-check only for tests, never for a published release
    if not skip_runtime_asset_check: runtime_asset_check()
    host = release_host()   # before the build: a missing, linked or different pw.bin stops here (its checked bytes)
    repo_metadata_check()   # the repository's param.json shows this VERSION's contentVersion
    source = ps5.DIST / TITLE
    release_links(source)   # before build() writes into the folder: a link there would redirect its writes
    package = build(gpu=True, release=True)   # the default GPU (RADV) variant, as on the console
    version = (ROOT / "VERSION").read_text().strip()
    release_links(source)
    repo_metadata_check(source)   # the built icon is the repository's
    inputs = []
    for name in PACKAGE_FILES:
        path = source / name
        if not path.is_file():
            raise SystemExit(f"Brak {TITLE}/{name} w zbudowanym pakiecie")
        inputs.append((name, path))
    inputs.append(("pw.bin", None))
    out = ps5.DIST / "release"; out.mkdir(exist_ok=True)
    target = out / f"{TITLE}-{version}{'-test' if prerelease else ''}.zip"
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as z:
        for name, path in sorted(inputs):
            info = zipfile.ZipInfo(f"{TITLE}/{name}", (2026, 1, 1, 0, 0, 0))
            info.external_attr = release_mode(name) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(info, host if path is None else path.read_bytes())   # pw.bin: the checked bytes of the copy
    digest = ps5.sha256(target)
    (out / f"{target.name}.sha256").write_text(f"{digest}  {target.name}\n")
    print(f"Wydanie {version} / {package.get('build_id', '?') if isinstance(package, dict) else '?'}: {target} ({target.stat().st_size} B, sha256 {digest})")
    return target


def native_tool_inputs():
    upstream = json.loads((VENDOR / "UPSTREAM.json").read_text())
    for name, digest in upstream["files_sha256"].items():
        if ps5.sha256(VENDOR / name) != digest:
            raise RuntimeError(f"Zmienione zrodlo narzedzia natywnego: {name}")
    return upstream


def build_native_tools(host, work):
    host.mkdir(parents=True, exist_ok=True)
    work.mkdir(parents=True, exist_ok=True)
    common = ["/usr/bin/clang++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror"]
    ps5.run([*common, VENDOR / "libc_builder.cpp", "-o", host / "libc-builder"])
    # Keep the verified upstream files untouched; record our narrow metadata
    # correction in the source manifest and generated build source.
    reader = work / "elf_object.cpp"
    reader.write_text(native_imports.appcontent_reader((VENDOR / "elf_object.cpp").read_text()))
    tool, libc = host / "ps5-native-tool", work / "libc.prx"
    ps5.run([*common, "-I", VENDOR, *[VENDOR / name for name in ["native_app_builder.cpp", "self_container.cpp",
             "sce_module_writer.cpp"]], reader, "-lz", "-o", tool])
    ps5.run([host / "libc-builder", VENDOR / "runtime/api-surface.txt",
             VENDOR / "runtime/imports.txt", work / "libc.raw.elf"])
    ps5.run([tool, "self", "--sign", "--in", work / "libc.raw.elf", "--out", libc])
    if ps5.sha256(libc) != SHIM_SHA:
        raise RuntimeError("Wygenerowany shim nie pasuje do przypietej sumy.")
    return tool, libc


def native_compile_flags():
    return ["-target", "x86_64-sie-ps5", "-fvisibility-nodllstorageclass=default",
            "-isysroot", ps5.SDK, "-isystem", ps5.SDK / "target/include/c++/v1",
            "-isystem", ps5.SDK / "target/include", "-fno-stack-protector", "-fno-plt",
            "-femulated-tls", "-O2", "-Wall", "-Wextra", "-Werror", "-ffunction-sections",
            "-fdata-sections", f"-ffile-prefix-map={ROOT}=."]


def prepare_forwarder(work):
    """Verify the vendored inputs before applying the ordered local patch series."""
    upstream = json.loads((PSFWD / "UPSTREAM.json").read_text())
    prefix = "src-upstream/"
    sources = {name: digest for name, digest in upstream["files_sha256"].items() if name.startswith(prefix)}
    patches = upstream["patches_sha256"]
    series = {path.relative_to(PSFWD).as_posix() for path in (PSFWD / "patches").glob("*.patch")}
    if not sources or not patches or series != patches.keys():
        raise RuntimeError("Niepelne przypiecie zrodel lub latek forwardera.")
    inputs = {**sources, **patches}
    contents = {}
    for name, digest in inputs.items():
        path = PSFWD / name
        if not path.is_file():
            raise RuntimeError(f"Forwarder SHA-256: {name}")
        data = path.read_bytes()
        if hashlib.sha256(data).hexdigest() != digest:
            raise RuntimeError(f"Forwarder SHA-256: {name}")
        contents[name] = data
    for name in sources:
        target = work / name[len(prefix):]
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(contents[name])
    git_env = {**os.environ, "GIT_CEILING_DIRECTORIES": str(work.resolve().parent)}
    ps5.run(["git", "apply", "--no-index"], cwd=work, env=git_env,
            input=b"".join(contents[name] for name in sorted(patches)))
    return upstream["revision"], inputs


def forwarder_defines(manifest):
    return [f"#define PSFWD_LAUNCHER_PORT {manifest['port']}u",
            *[f'#define {macro} "{manifest["files_sha256"][name]}"' for name, macro in PSFWD_MACROS.items()]]


def build_forwarder(llvm, env, tool, libc):
    """Build the Home tile and resident launcher from the offline source pin."""
    PSFWD_WORK.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="work-", dir=PSFWD_WORK) as directory:
        work = Path(directory)
        revision, inputs = prepare_forwarder(work)
        template = work / "template"
        (template / "sce_module").mkdir(parents=True)
        ps5.run([ps5.payload_clang(env["LLVM_CONFIG"]), "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                 f"-DLAUNCHER_PORT={PSFWD_PORT}", f"-ffile-prefix-map={work}=.",
                 "-o", "template/launcher.elf", "launcher/launcher.c", "-lSceSystemService", "-lSceUserService"],
                cwd=work, env=env)
        ps5.check_payload(template / "launcher.elf")
        ps5.run([sys.executable, "forwarder/embed_payload.py", "template/launcher.elf",
                 "forwarder/src/launcher_payload.inc"], cwd=work)
        flags = [*native_compile_flags(), f"-ffile-prefix-map={work}=.", f"-DPSFWD_LAUNCHER_PORT={PSFWD_PORT}",
                 "-I", "include"]
        objects = []
        for source in ["forwarder/src/main.c", "forwarder/src/psfwd_lib.c"]:
            obj = Path(source).with_suffix(".o")
            ps5.run([llvm / "clang", "-std=c11", *flags, "-c", source, "-o", obj], cwd=work)
            objects.append(obj)
        crt, pie, elf = work / "app_crt.o", work / "llvm-pie.elf", work / "eboot.elf"
        ps5.run([llvm / "clang++", "-std=c++20", *flags, "-fno-exceptions", "-fno-rtti",
                 "-c", VENDOR / "app_crt.cpp", "-o", crt], cwd=work)
        stubs = ps5.SDK / "target/lib"
        ps5.run([ps5.SDK / "bin/prospero-lld", "-T", VENDOR / "ps5-pie.ld", "--eh-frame-hdr",
                 "--version-script", VENDOR / "app-symbols.map", "-e", "_start", "-o", pie,
                 crt, *objects, "--as-needed", *sorted(stubs.glob("*.so"))], cwd=work, env=env)
        ps5.run([tool, "link", "--in", pie, "--out", elf, "--stub-dir", stubs, "--module-sdk", "0x02000009",
                 "--companion-sdk", "0x08050001", "--file-name", "eboot.elf"])
        ps5.run([tool, "self", "--sign", "--in", elf, "--out", template / "eboot.bin", "--magic", "0x1D3D154F"])
        shutil.copyfile(libc, template / "sce_module/libc.prx")
        if (template / "eboot.bin").read_bytes()[:4] != struct.pack("<I", 0x1D3D154F):
            raise RuntimeError("Forwarder eboot.bin nie jest SELF.")
        files = {name: ps5.sha256(template / name) for name in PSFWD_MACROS}
        build_inputs = ["toolchain.lock.json", "third_party/native-app/UPSTREAM.json",
                        "scripts/native_app.py", "scripts/native_imports.py"]
        manifest = {"revision": revision, "port": PSFWD_PORT, "inputs_sha256": inputs, "files_sha256": files,
                    "build_inputs_sha256": {name: ps5.sha256(ROOT / name) for name in build_inputs}}
        (work / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
        output = PSFWD_WORK / "template"
        (output / "sce_module").mkdir(parents=True, exist_ok=True)
        for name in files:
            (template / name).replace(output / name)
        (work / "manifest.json").replace(PSFWD_WORK / "manifest.json")
    return manifest


def network_configuration(release):
    # A partial local configuration still fails the normal validation.
    if release:
        return "builtin-release"
    if any((ROOT / "config" / f).exists() for f in ("network.json", "server-ca.pem")):
        return "local"
    print("Brak lokalnej konfiguracji sieci, używam wbudowanej. / No local network configuration, using built-in defaults.")
    return "builtin-fallback"


def build(log_host="", seconds=20, performance_probe=False, gpu=False, gpu_probe=False, release=False, loadexec_probe=False):
    gpu = gpu or gpu_probe
    if release: log_host = ""   # docs/RELEASE.md: no address of this computer in a public build
    upstream = native_tool_inputs()
    configuration = network_configuration(release)
    builtin = configuration != "local"
    ps5.build(log_host=log_host, screen_seconds=seconds, interactive=True, performance_probe=performance_probe,
              variant="gpu-probe" if gpu_probe else "gpu" if gpu else "", release=builtin, loadexec_probe=loadexec_probe)
    base = json.loads((ps5.DIST / "build-info.json").read_text())
    llvm, env = ps5.environment()
    import network_deps
    tls_source,tls_archive=network_deps.build()
    WORK.mkdir(parents=True, exist_ok=True)
    presence = build_presence(env, tls_source, tls_archive)
    remover = build_remover(env)
    tool, libc = build_native_tools(HOST, WORK)
    forwarder = build_forwarder(llvm, env, tool, libc)
    # Apply the package's hashes and port after reading the legacy header.
    # Host tests and the upstream template still use the source header directly.
    pins = WORK / "forwarder_pins.h"
    pins.write_text('#include "psfwd_tile.h"\n' +
                    ''.join(f'#undef {value}\n' for value in ["PSFWD_LAUNCHER_PORT", *PSFWD_MACROS.values()]) +
                    '\n'.join(forwarder_defines(forwarder)) + '\n')
    flags = [*native_compile_flags(), "-I", ps5.BUILD, "-DPS5PCGL_NATIVE_APP=1"]
    flags += ["-I",tls_source / "include","-I",ROOT / "src",'-DMBEDTLS_CONFIG_FILE="tls_config.h"',
              "-idirafter",ROOT / "third_party/libmspack/mspack"]   # libmspack's own headers (docs/PHYSX.md), searched last
    radv = None
    objdir = WORK
    if gpu:
        import radv_build
        radv = radv_build.verify(quiet=True)
        objdir = WORK / "gpu"
        objdir.mkdir(parents=True, exist_ok=True)
        flags += ["-fdenormal-fp-math=ieee", "-DPS5PCGL_GPU=1", "-DVK_NO_PROTOTYPES", "-isystem", radv / "include"]
        if gpu_probe:
            flags += ["-DPS5PCGL_GPU_PROBE=1"]
    # Link-only metadata for an API absent from the pinned payload SDK.
    # This shared stub is never copied to the console or linked statically.
    stubs=WORK / "stubs"
    stubs.mkdir(exist_ok=True)
    for source in sorted((ps5.SDK / "target/lib").glob("*.so")):
        dest=stubs / source.name
        if not dest.exists(): dest.symlink_to(source)
    appcontent=stubs / "libSceAppContent.so"
    appcontent_object=WORK / "appcontent_stub.o"
    ps5.run([llvm / "clang", "-target", "x86_64-sie-ps5", "-isysroot", ps5.SDK,
             "-fvisibility-nodllstorageclass=default",
             "-isystem",ps5.SDK / "target/include","-fPIC","-O2","-c",ROOT / "console/appcontent_stub.c",
             "-o",appcontent_object])
    ps5.run([llvm / "ld.lld","-shared","-soname","libSceAppContent.sprx",appcontent_object,"-o",appcontent])
    objects = []
    online = ROOT / "steam_online"
    flags += ["-I", online, "-DPS5PCGL_STEAM_ONLINE=1"]
    sources = sorted((ROOT / "src").glob("*.c"))
    for source in [*sources, *sorted(online.glob("*.c")), online / "host/core/shc.c"]:
        prefix = "" if source.parent == ROOT / "src" else "steam_online_"
        obj = objdir / (prefix + source.stem + ".o")
        extra = []
        if source.name in {"psfwd_tile.c", "runtime_launch.c"}:
            extra += ["-include", pins]
        if gpu_probe and source.name == "video_ps5.c":
            # gpu_probe.c provides video_show_screen and falls back to this one.
            extra = ["-Dvideo_show_screen=video_show_screen_cpu"]
        ps5.run([llvm / "clang", "-std=c11", *flags, *extra, "-c", source, "-o", obj])
        objects.append(obj)
    crt = objdir / "app_crt.o"
    crt_source = VENDOR / "app_crt.cpp"
    if gpu:
        crt_source = objdir / "app_crt_gpu.cpp"
        crt_source.write_text(gpu_crt((VENDOR / "app_crt.cpp").read_text()))
    ps5.run([llvm / "clang++", "-std=c++20", *flags, "-fno-exceptions", "-fno-rtti",
             "-c", crt_source, "-o", crt])
    pie = objdir / "llvm-pie.elf"
    if gpu:
        gpu_link(llvm, env, radv, objdir, crt, objects, [tls_archive], stubs, pie)
    else:
        ps5.run([ps5.SDK / "bin/prospero-lld", "-T", VENDOR / "ps5-pie.ld", "--eh-frame-hdr",
                 "--version-script", VENDOR / "app-symbols.map", "-e", "_start", "-o", pie,
                 crt, *objects, tls_archive, "--as-needed", *sorted(stubs.glob("*.so"))], env=env)
        imports = ps5.run([llvm / "llvm-nm", "-D", "-j", "--undefined-only", pie],
                          capture_output=True, text=True).stdout.split()
        check_eboot_providers(llvm, stubs, imports)
    dynamic=ps5.run([llvm / "llvm-readelf","-d",pie],capture_output=True,text=True).stdout
    undefined=ps5.run([llvm / "llvm-nm","-u",pie],capture_output=True,text=True).stdout
    relocations=ps5.run([llvm / "llvm-readelf","-r",pie],capture_output=True,text=True).stdout
    if "[libSceAppContent.sprx]" not in dynamic or not all(
        any(line.endswith(" "+name) for line in undefined.splitlines()) for name in
        ["sceAppContentDownloadDataGetAvailableSpaceKb","sceAppContentInitialize"]):
        raise RuntimeError("AppContent musi pozostac importem systemowym z poprawnym SONAME.")
    for name in ["sceAppContentDownloadDataGetAvailableSpaceKb","sceAppContentInitialize"]:
        if not any(name in line and "R_X86_64_GLOB_DAT" in line for line in relocations.splitlines()):
            raise RuntimeError("AppContent musi uzywac sprawdzonych relokacji GOT.")
    ps5.run([tool, "link", "--in", pie, "--out", WORK / "eboot.elf",
             "--stub-dir", stubs, "--module-sdk", "0x02000009",
             "--companion-sdk", "0x08050001", "--file-name", "eboot.elf"])
    data = (WORK / "eboot.elf").read_bytes()
    native_imports.verify_appcontent_import(data)
    if data[:4] != b"\x7fELF" or struct.unpack_from("<HH", data, 16) != (0xfe10, 62):
        raise RuntimeError("Natywny ELF ma zly typ lub architekture.")
    (APP / "sce_sys").mkdir(parents=True, exist_ok=True)
    (APP / "sce_module").mkdir(exist_ok=True)
    ps5.run([tool, "self", "--sign", "--in", WORK / "eboot.elf", "--out", APP / "eboot.bin",
             "--magic", "0x1D3D154F"])
    shutil.copy2(libc, APP / "sce_module/libc.prx")
    write_param(APP / "sce_sys/param.json", base["version"])
    render_icon(APP / "sce_sys/icon0.png")
    render_background(APP / "sce_sys")
    stage_companions(APP, forwarder)
    stage_online(APP)
    files = PACKAGE_FILES
    lapy = json.loads(PW_LOCK.read_text())["build"]["lapy"]
    package = {**base, "network_configuration": configuration, "kind": "native-folder-app", "title_id": TITLE, "content_version": ps5.content_version(base["version"]),
               "files_sha256": {name: ps5.sha256(APP / name) for name in files},
               "native_tool_revision": upstream["revision"], "runtime_test": "NOT_RUN_ON_PS5"}
    package["companions"] = {"lapy.elf": {"helper_build_id": lapy["helper_build_id"], "lock": "third_party/prospero-win/UPSTREAM.json"},
                             "psfwd": {**forwarder, "lock": "third_party/ps5-forwarder-format/UPSTREAM.json"}}
    package["native_import_module_aliases"] = {"libSceAppContent": "libSceAppContentUtil"}
    # Raw ELFs before our signing: the .pkg variant "b" lets LibProsperoPkg fake-sign them (docs/PACKAGING.md §6).
    package["raw_sha256"] = {"eboot.elf": ps5.sha256(WORK / "eboot.elf"), "libc.raw.elf": ps5.sha256(WORK / "libc.raw.elf")}
    package["presence_payload"] = presence
    package["tile_remover_payload"] = remover
    if gpu:
        provenance = (radv / "PROVENANCE.txt").read_text()
        field = lambda key: next((line.split(": ", 1)[1] for line in provenance.splitlines()
                                  if line.startswith(key + ": ")), "")
        package["gpu"] = {"renderer": "radv", "probe": bool(gpu_probe), "mesa_revision": field("revision"),
                          "sdk_fork_revision": field("sdk"), "archive_sha256": field("archive sha256"),
                          "platform_sha256": field("platform sha256"),
                          "eboot_bytes": (APP / "eboot.bin").stat().st_size}
    (ps5.DIST / "native-build-info.json").write_text(json.dumps(package, indent=2) + "\n")
    embedded = write_install_data(WORK / "install_data.h", APP, files)
    installer = ps5.DIST / "ps5pcgl-install-screen.elf"
    ps5.run([ps5.payload_clang(env["LLVM_CONFIG"]), "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
             "-I", ps5.BUILD, "-I", WORK, "-I", ROOT / "src", "-o", installer,
             ROOT / "console/install_screen.c", ROOT / "src/diagnostics.c", *CONSOLE_LANG_SOURCES,
             "-lSceSystemService"], env=env)
    ps5.verify(installer)
    ps5.check_payload(installer)
    manifest = {**base, "elf": installer.name, "sha256": ps5.sha256(installer), "kind": "first-install-only",
                "target": f"/data/homebrew/{TITLE}", "package": package, "embedded_bytes": embedded,
                "bytes": installer.stat().st_size}
    (ps5.DIST / "installer-build-info.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"Gotowy pakiet {APP}; instalator odmawia nadpisania istniejacego {TITLE}.", flush=True)
    return package


# Language of the console payloads (docs/I18N.md, console/console_lang.h): the built-in Polish/English tables and the
# console's language from libSceSystemService (the same library the app links).
CONSOLE_LANG_SOURCES = [ROOT / "src/i18n.c", ROOT / "src/i18n_plural.c"]
CONSOLE_LANG_INPUTS = ["console/console_lang.h", "src/i18n.c", "src/i18n_plural.c", "src/i18n.h", "src/i18n_keys.h", "src/i18n_builtin.h"]


def build_repair(log_host):
    package = json.loads((ps5.DIST / "native-build-info.json").read_text())
    for name, digest in package["files_sha256"].items():
        if ps5.sha256(APP / name) != digest:
            raise RuntimeError("Pakiet lokalny nie odpowiada zainstalowanej wersji.")
    inputs = ["scripts/native_app.py", "scripts/ps5.py", "scripts/diagnostics.py",
              "console/repair_screen.c", "src/diagnostics.c", "src/diagnostics.h", *CONSOLE_LANG_INPUTS]
    inputs += [str((APP / name).relative_to(ROOT)) for name in package["files_sha256"]]
    sources = {name: ps5.sha256(ROOT / name) for name in inputs}
    build_id = hashlib.sha256(json.dumps({"sources": sources, "log_host": log_host}, sort_keys=True).encode()).hexdigest()[:12]
    work = WORK / "repair"
    work.mkdir(parents=True, exist_ok=True)
    (work / "build_info.h").write_text(
        f'#define PS5PCGL_BUILD_ID "{build_id}"\n'
        f'#define PS5PCGL_SDK_VERSION "{ps5.LOCK["sdk_version"]}"\n'
        f'#define PS5PCGL_LOG_HOST "{log_host}"\n#define PS5PCGL_LOG_PORT 9022\n')
    # Existing install_data.h is checked against its literal embedded files by
    # rebuilding it here from the verified package rather than trusting a cache.
    write_install_data(work / "install_data.h", APP, list(package["files_sha256"]))
    _, env = ps5.environment()
    artifact = ps5.DIST / "ps5pcgl-repair-screen.elf"
    ps5.run([ps5.payload_clang(env["LLVM_CONFIG"]), "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
             "-I", work, "-I", ROOT / "src", "-o", artifact,
             ROOT / "console/repair_screen.c", ROOT / "src/diagnostics.c", *CONSOLE_LANG_SOURCES,
             "-lSceSystemService"], env=env)
    ps5.verify(artifact)
    ps5.check_payload(artifact)
    manifest = {"build_id": build_id, "sha256": ps5.sha256(artifact), "source_sha256": sources,
                "kind": "verify-and-repair-permissions", "package": package}
    path = ps5.DIST / "repair-build-info.json"
    path.write_text(json.dumps(manifest, indent=2) + "\n")
    return path


def expected_package():
    """Local expectation only; the console updater still verifies every byte."""
    deployed = ps5.TOOLS / "deployed" / TITLE
    manifest = deployed / "manifest.json"
    if not manifest.exists():
        verified = ps5.DIST / "known-good/75985242846c"
        if not json.loads((verified / "verification.json").read_text()).get("full_screen"):
            raise RuntimeError("Brak zachowanej potwierdzonej wersji do pierwszej aktualizacji.")
        deployed.mkdir(parents=True, exist_ok=True)
        shutil.copytree(verified / TITLE, deployed / "package", dirs_exist_ok=True)
        shutil.copy2(verified / "native-build-info.json", manifest)
    package = json.loads(manifest.read_text())
    for name, digest in package["files_sha256"].items():
        if ps5.sha256(deployed / "package" / name) != digest:
            raise RuntimeError("Kopia poprzedniego pakietu nie pasuje do manifestu.")
    return deployed, package


def installed_digests(old, from_deployed, full=False):
    """O18 skip metadata, apart from the trusted baseline (expected_package: the old package's bytes the console must hold):
    the digests of the installed manifest only when it is the deployed one (never the known-good stand-in of a first
    update), well-formed (every name 64 lowercase hex) and --full was not asked; otherwise None = every file embedded."""
    digests = old.get("files_sha256") if isinstance(old, dict) else None
    if full or not from_deployed or not isinstance(digests, dict) or not digests:
        return None
    if not all(isinstance(k, str) and isinstance(v, str) and len(v) == 64 and all(c in "0123456789abcdef" for c in v)
               for k, v in digests.items()):
        return None
    return digests


def build_update(log_host, full=False):
    from_deployed = (ps5.TOOLS / "deployed" / TITLE / "manifest.json").is_file()   # before expected_package may stand one in
    deployed, old = expected_package()
    new = json.loads((ps5.DIST / "native-build-info.json").read_text())
    plan = update_plan(old, new)
    for name, digest in new["files_sha256"].items():
        if ps5.sha256(APP / name) != digest:
            raise RuntimeError("Pakiet lokalny nie odpowiada native-build-info.json.")
    inputs = ["scripts/native_app.py", "scripts/ps5.py", "scripts/diagnostics.py",
              "console/update_screen.c", "src/diagnostics.c", "src/diagnostics.h", *CONSOLE_LANG_INPUTS]
    inputs += [str((APP / name).relative_to(ROOT)) for name, _ in plan]
    inputs += [str((deployed / "package" / name).relative_to(ROOT)) for name, present in plan if present]
    sources = {name: ps5.sha256(ROOT / name) for name in inputs}
    identity = {"sources": sources, "log_host": log_host, "old": old["build_id"], "new": new["build_id"]}
    build_id = hashlib.sha256(json.dumps(identity, sort_keys=True).encode()).hexdigest()[:12]
    work = WORK / "update"
    work.mkdir(parents=True, exist_ok=True)
    (work / "build_info.h").write_text(
        f'#define PS5PCGL_BUILD_ID "{build_id}"\n'
        f'#define PS5PCGL_SDK_VERSION "{ps5.LOCK["sdk_version"]}"\n'
        f'#define PS5PCGL_LOG_HOST "{log_host}"\n#define PS5PCGL_LOG_PORT 9022\n')
    # O18: files whose bytes did not change are kept on the console after digest and mode checks.
    installed = installed_digests(old, from_deployed, full)
    embedded = write_update_data(work / "update_data.h", deployed / "package", APP, plan, installed)
    kept = kept_files(deployed / "package", APP, plan, installed)
    _, env = ps5.environment()
    artifact = ps5.DIST / "ps5pcgl-update-screen.elf"
    ps5.run([ps5.payload_clang(env["LLVM_CONFIG"]), "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
             "-I", work, "-I", ROOT / "src", "-o", artifact,
             ROOT / "console/update_screen.c", ROOT / "src/diagnostics.c", *CONSOLE_LANG_SOURCES,
             "-lSceSystemService"], env=env)
    ps5.verify(artifact)
    ps5.check_payload(artifact)
    manifest = {"build_id": build_id, "sha256": ps5.sha256(artifact), "source_sha256": sources,
                "kind": "verified-package-update", "previous_package": old, "package": new,
                "added_files": [name for name, present in plan if not present], "kept_files": kept,
                "embedded_bytes": embedded, "bytes": artifact.stat().st_size}
    path = ps5.DIST / "update-build-info.json"
    path.write_text(json.dumps(manifest, indent=2) + "\n")
    return path


# --- Home tile re-registration (docs/REBRAND.md "Kafelek na Home", console/reregister_screen.c) -------------
REREGISTER_MODES = {"meta": 1, "full": 2, "restore": 3}
TILE_NAME = "PS5 PC Game Launcher"


def tile_name_ok(param):
    """param.json bytes carry the rebranded name in every localized entry."""
    names = json.loads(param.decode("utf-8")).get("localizedParameters", {})
    titles = [value.get("titleName") for key, value in names.items() if isinstance(value, dict)]
    return bool(titles) and all(title == TILE_NAME for title in titles)


def write_reregister_data(path, folder, package):
    """reregister_data.h: the installed package's param.json, icon0.png and pic0.dds (= pic1.dds) (the bytes SMP and the system cache)
    and size + SHA-256 of every package file (backup/repair in the FULL mode); returns the embedded bytes."""
    files = package["files_sha256"]
    if set(files) != set(PACKAGE_FILES):
        raise RuntimeError("Nieoczekiwany zestaw plikow pakietu do ponownej rejestracji.")
    rows = []
    for name in PACKAGE_FILES:
        data = (folder / name).read_bytes()
        if hashlib.sha256(data).hexdigest() != files[name]:
            raise RuntimeError(f"{name}: kopia pakietu nie pasuje do manifestu.")
        rows.append((name, files[name], len(data)))
    param, icon = (folder / "sce_sys/param.json").read_bytes(), (folder / "sce_sys/icon0.png").read_bytes()
    pic = (folder / "sce_sys/pic0.dds").read_bytes()
    if pic[:4] != b"DDS " or (folder / "sce_sys/pic1.dds").read_bytes() != pic:
        raise RuntimeError("pic0.dds/pic1.dds pakietu: oczekiwany ten sam plik DDS (tlo na ekranie glownym).")
    if not tile_name_ok(param):
        raise RuntimeError(f"param.json pakietu nie ma nazwy {TILE_NAME!r}; najpierw zaktualizuj aplikacje.")
    if icon[:8] != b"\x89PNG\r\n\x1a\n":
        raise RuntimeError("icon0.png pakietu nie jest plikiem PNG.")
    with path.open("w") as out:
        for symbol, data in [("rereg_param", param), ("rereg_icon", icon), ("rereg_pic", pic)]:
            out.write(f"static const unsigned char {symbol}[] = {{\n")
            for offset in range(0, len(data), 32):
                out.write(",".join(str(v) for v in data[offset:offset+32]) + ",\n")
            out.write("};\n")
        out.write("static const struct {const char *path;const char *sha256;size_t size;} rereg_package[] = {\n")
        out.writelines(f'{{"{name}","{digest}",{size}}},\n' for name, digest, size in rows)
        out.write("};\n")
    return len(param) + len(icon) + len(pic)


def reregister_source():
    """The package on the console (last successful update, .toolchain/deployed): the payload refreshes the
    cached metadata to exactly these bytes. A newer local dist/ package is reported, never embedded."""
    deployed, package = expected_package()
    local = ps5.DIST / "native-build-info.json"
    if local.is_file() and json.loads(local.read_text()).get("files_sha256") != package["files_sha256"]:
        print("Uwaga: dist/PPSA99587 rozni sie od pakietu na konsoli; ponowna rejestracja uzyje wersji z konsoli "
              f"({package.get('build_id', '?')}). Nowa ikona/nazwa z dist/ wymaga najpierw 'update'.", flush=True)
    return deployed / "package", package


def pldmgr_prefix(action):
    """Payload name prefix tracked by scripts/ps5.py (two-version limit, cleanup). Until ps5.py lists
    'reregister', the re-registration payload shares the repair pool (same kind: a one-shot fixer)."""
    prefix = f"ps5pcgl{action}"
    return prefix if ps5.PLDMGR_OURS.fullmatch(f"{prefix}{'0' * 12}.elf") else "ps5pcglrepair"


def build_reregister(log_host, mode):
    if mode not in REREGISTER_MODES:
        raise RuntimeError(f"Nieznany tryb ponownej rejestracji: {mode}")
    folder, package = reregister_source()
    inputs = ["scripts/native_app.py", "scripts/ps5.py", "scripts/diagnostics.py",
              "console/reregister_screen.c", "src/diagnostics.c", "src/diagnostics.h", *CONSOLE_LANG_INPUTS]
    inputs += [str((folder / name).relative_to(ROOT)) for name in PACKAGE_FILES]
    sources = {name: ps5.sha256(ROOT / name) for name in inputs}
    identity = {"sources": sources, "log_host": log_host, "mode": mode, "package": package["build_id"]}
    build_id = hashlib.sha256(json.dumps(identity, sort_keys=True).encode()).hexdigest()[:12]
    work = WORK / "reregister"
    work.mkdir(parents=True, exist_ok=True)
    (work / "build_info.h").write_text(
        f'#define PS5PCGL_BUILD_ID "{build_id}"\n'
        f'#define PS5PCGL_SDK_VERSION "{ps5.LOCK["sdk_version"]}"\n'
        f'#define PS5PCGL_LOG_HOST "{log_host}"\n#define PS5PCGL_LOG_PORT 9022\n')
    embedded = write_reregister_data(work / "reregister_data.h", folder, package)
    _, env = ps5.environment()
    artifact = ps5.DIST / "ps5pcgl-reregister-screen.elf"
    ps5.run([ps5.payload_clang(env["LLVM_CONFIG"]), "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
             f"-DREREGISTER_MODE={REREGISTER_MODES[mode]}", "-I", work, "-I", ROOT / "src", "-o", artifact,
             ROOT / "console/reregister_screen.c", ROOT / "src/diagnostics.c", *CONSOLE_LANG_SOURCES,
             "-lSceSystemService"], env=env)
    ps5.verify(artifact)
    ps5.check_payload(artifact)
    manifest = {"build_id": build_id, "sha256": ps5.sha256(artifact), "source_sha256": sources,
                "kind": "home-tile-reregistration", "mode": mode, "package": package,
                "embedded_bytes": embedded, "bytes": artifact.stat().st_size}
    path = ps5.DIST / "reregister-build-info.json"
    path.write_text(json.dumps(manifest, indent=2) + "\n")
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["build", "forwarder", "install", "capture", "repair", "update", "reregister", "pkg", "release"])
    parser.add_argument("--mode", choices=sorted(REREGISTER_MODES), default="meta",
                        help="reregister: meta (odswiezenie metadanych), full (SMP uninstall + ponowna rejestracja), "
                             "restore (przywrocenie kopii); docs/REBRAND.md")
    parser.add_argument("--host", default=os.environ.get("PS5_HOST"))
    parser.add_argument("--log-host", default=os.environ.get("PS5_LOG_HOST", ""))
    parser.add_argument("--seconds", type=int, default=20)
    parser.add_argument("--performance-probe",action="store_true",help="Synthetic index benchmark worker; never modifies account/cache")
    parser.add_argument("--gpu", action="store_true", help="Wariant z RADV (Vulkan) — od 2026-11-01 domyslny (pozycja 60); flaga zostaje dla zgodnosci")
    parser.add_argument("--cpu", action="store_true", help="Wariant zapasowy bez Vulkan (renderer CPU, osobny build id)")
    parser.add_argument("--gpu-probe", action="store_true", help="Wariant GPU z proba renderera (zadanie 59); implikuje --gpu")
    parser.add_argument("--timeout", type=int, default=180)
    parser.add_argument("--loadexec-probe", action="store_true",
                        help="Wariant testowy (docs/research/RUNTIME_PRIVATE.md R1): LoadExec do kopii /app0/pw.bin i z powrotem")
    parser.add_argument("--sign", choices=["a", "b"], default="b",
                        help="pkg: a = moduly podpisane przez native_app (jak instalacja folderowa), b = eboot.bin i libc.prx "
                             "podpisane przez LibProsperoPkg z surowych ELF (docs/PACKAGING.md §6)")
    parser.add_argument("--prerelease", action="store_true",
                        help="release: zip PPSA99587-X.Y.Z-test.zip dla wydania testowego (prerelease; docs/VERSIONING.md §4)")
    parser.add_argument("--skip-runtime-asset-check", action="store_true",
                        help="release: bez sprawdzenia zasobow runtime'u na GitHubie (scripts/release_check_runtime_assets.py) - "
                             "tylko do testow, nigdy dla publikowanego wydania (docs/RELEASE.md)")
    parser.add_argument("--diagnostic", action="store_true", help="pkg: pakiet z --log-host (tylko dla konsoli autora)")
    parser.add_argument("--full", action="store_true",
                        help="update: osadza i zapisuje wszystkie pliki, takze niezmienione (O18; np. gdy plik na konsoli ma inny tryb "
                             "albo drugie dowiazanie twarde i aktualizator go odrzuca)")
    args = parser.parse_args()
    if not 1 <= args.timeout <= 300: parser.error("Timeout musi byc w zakresie 1–300 s.")
    if args.cpu and (args.gpu or args.gpu_probe): parser.error("--cpu wyklucza --gpu i --gpu-probe.")
    args.gpu = not args.cpu and not args.performance_probe   # GPU (RADV) by default since 2026-11-01 (PROGRESS.md item 60)
    if args.action == "forwarder":
        native_tool_inputs()
        llvm, env = ps5.environment()
        PSFWD_WORK.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="tools-", dir=PSFWD_WORK) as directory:
            work = Path(directory)
            tool, libc = build_native_tools(work, work)
            forwarder = build_forwarder(llvm, env, tool, libc)
        print(PSFWD_WORK / "manifest.json")
        print("\n".join(forwarder_defines(forwarder)))
        return
    if args.action == "build":
        build(args.log_host, args.seconds, args.performance_probe, args.gpu, args.gpu_probe, loadexec_probe=args.loadexec_probe)
        return
    if args.action == "release":
        release_zip(prerelease=args.prerelease, skip_runtime_asset_check=args.skip_runtime_asset_check)
        return
    if args.action == "pkg":
        # Distribution package (docs/PACKAGING.md): without a log host (no UDP diagnostics to this Mac); a --diagnostic
        # package (named "-diag-<sign>") needs --log-host and is for the author's console only.
        if args.log_host and not args.diagnostic:
            parser.error("pkg buduje pakiet do dystrybucji: bez --log-host (albo --diagnostic).")
        if args.diagnostic and not args.log_host:
            parser.error("--diagnostic wymaga --log-host <IP Maca>.")
        import pkg_build
        package = build(args.log_host if args.diagnostic else "", args.seconds, gpu=args.gpu, gpu_probe=False)
        pkg_build.build_pkg(APP, package, PACKAGE_FILES, sign=args.sign, diagnostic=args.diagnostic, raw_dir=WORK)
        return
    if not args.host:
        raise RuntimeError("Podaj PS5_HOST.")
    target = socket.gethostbyname(args.host)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as route:
        route.connect((target, 9022))
        local = route.getsockname()[0]
    if args.action == "install":
        build(local, args.seconds, gpu=args.gpu, gpu_probe=args.gpu_probe, loadexec_probe=args.loadexec_probe)
        manifest_path = ps5.DIST / "installer-build-info.json"
        manifest = json.loads(manifest_path.read_text())
    elif args.action == "repair":
        manifest_path = build_repair(local)
        manifest = json.loads(manifest_path.read_text())
    elif args.action == "update":
        build(local, args.seconds, gpu=args.gpu, gpu_probe=args.gpu_probe, loadexec_probe=args.loadexec_probe)
        manifest_path = build_update(local, full=args.full)
        manifest = json.loads(manifest_path.read_text())
    elif args.action == "reregister":
        manifest_path = build_reregister(local, args.mode)
        manifest = json.loads(manifest_path.read_text())
    else:
        manifest = json.loads((ps5.DIST / "native-build-info.json").read_text())
    with Capture(ROOT / "logs", local, 9022, target, manifest["build_id"]) as capture:
        capture.path.with_suffix(".build.json").write_text(json.dumps(manifest, indent=2) + "\n")
        upload = None
        if args.action in {"install", "repair", "update", "reregister"}:
            upload = ps5.send_pldmgr(target, 8084, capture.host_event,
                            artifact=ps5.DIST / f"ps5pcgl-{args.action}-screen.elf",
                            manifest_path=manifest_path, prefix=pldmgr_prefix(args.action))
        # The FULL re-registration waits up to 120 s for ShadowMountPlus.
        wait = args.timeout if args.action == "capture" else 180 if args.action == "reregister" else 30
        result = capture.collect(wait)
        # A verified update or first install is what the console now has (the base of the next update).
        ready = {"update": "install.update_ready", "install": "install.ready"}.get(args.action)
        if ready and any(event["event"] == ready and event["result"] == len(PACKAGE_FILES) for event in capture.records.values()):
            deployed, _ = expected_package()
            shutil.copytree(APP, deployed / "package", dirs_exist_ok=True)
            shutil.copy2(ps5.DIST / "native-build-info.json", deployed / "manifest.json")
        if upload and result["outcome"] == "success":
            ps5.finish_pldmgr_upload(target, 8084, upload, result, capture.host_event)
    if result["outcome"] != "success":
        raise RuntimeError("Brak pelnych poprawnych logow; sprawdz sesje.")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"Blad: {error}", file=sys.stderr)
        sys.exit(1)
