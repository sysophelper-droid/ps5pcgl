#!/usr/bin/env python3
"""Pinned macOS toolchain, reproducible hello ELF and explicit TCP delivery."""
import argparse
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import platform
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import urllib.request
import urllib.parse

from diagnostics import Capture

ROOT = Path(__file__).resolve().parent.parent
LOCK = json.loads((ROOT / "toolchain.lock.json").read_text())
TOOLS = ROOT / ".toolchain"
SDK = TOOLS / LOCK["sdk_version"] / "ps5-payload-sdk"
BUILD = ROOT / "build"
DIST = ROOT / "dist"
ELF = DIST / "ps5pcgl-hello.elf"


# Sources left out of the non-interactive payload: they need Mbed TLS, the
# sockets of net_platform.c or a store/module that does (steam_*.c are left out
# by prefix). Check: tests/test_ps5_build.py links the remaining set.
PAYLOAD_NETWORK_SOURCES = frozenset({
    "network_client.c", "tls_platform.c", "metadata_cache.c", "cover_cache.c", "private_store.c", "net_platform.c",
    "settings_client.c", "settings_store.c", "settings_platform.c", "pairing_store.c",
    # Sections E-G (integration): download manager (network client, steam_*),
    # SteamStub (Mbed TLS AES), game profiles (private_store), console-local
    # TCP clients (net_platform: elfldr/Lapy, ShadowMountPlus, psfwd launcher),
    # the launch pipeline (all of the above).
    "download_manager.c", "offline_install.c", "inno_setup.c", "game_zip.c", "steamstub.c", "game_profile.c", "lapy_client.c", "smp_client.c", "psfwd_tile.c",
    "game_launch.c",
    # Legacy PhysX DLLs from the game's installer (docs/PHYSX.md): part of the launch pipeline, with libmspack.
    "physx_redist.c", "vc_redist.c", "cab_view.c", "dotnet_heap.c", "install_script.c", "gog_script.c", "d3dx_native.c",
    # Generic MSI packages and WiX Burn bundles of install scripts (docs/MSI_PACKAGE.md, PEERS C38): libmspack through cab_view.
    "msi_package.c", "burn_bundle.c", "redist_install.c", "mspack_cabd.c", "mspack_lzxd.c", "mspack_mszipd.c", "mspack_qtmd.c", "mspack_system.c",
    # Custom covers: SteamGridDB client (steam_transport, Mbed TLS) and the per-game choice store
    # (private_store, steam_vdf/steamgriddb validators).
    "steamgriddb.c", "cover_choice.c", "sgdb_match.c",
    # Section H Epic modules: login/library/cloud (steam_transport, Mbed TLS, private_store), manifests and
    # chunks (Mbed TLS AES-GCM/SHA-1). epic_launch.c (prospero-win arguments, EOS scan) has no network code and stays.
    "epic_auth.c", "epic_library.c", "epic_cloud.c", "epic_manifest.c", "epic_chunk.c",
    # Epic A (account integration): the account worker and the Epic provider (epic_auth/epic_library, cover/metadata caches).
    "epic_account.c", "provider_epic.c",
    # Epic B (install/launch/cloud): the installer engine (steam_cdn, Mbed TLS SHA-1), the facts/info store (private_store)
    # and the stored manifest model (install_store files).
    "epic_install.c", "epic_games.c", "epic_store.c", "epic_overlay.c",
    # Item 65: per-provider session store (Mbed TLS AES-GCM, private_store) and the Steam provider (steam_native).
    # provider.c (registry) and game_id.h have no network code and stay.
    "session_store.c", "provider_steam.c",
    # Local games (docs/LOCAL_GAMES.md): the id registry (private_store), the "Lokalne" worker and its provider.
    "local_games.c", "local_batch.c", "local_library.c", "provider_local.c",
    # Local games stage 2 and descriptions (docs/LOCAL_GAMES.md section 11): local-meta.bin (private_store), the copy/verify
    # work (Mbed TLS SHA-256) and the "Dane gier" worker (public store search over steam_transport).
    "local_meta.c", "local_manage.c", "game_meta.c",
    # GOG stage 1 (protocol): login/library (steam_transport, Mbed TLS, session_store/private_store) and the
    # content-system v2 parsers (tinfl from steam_inflate.c); gog_json.c is their private budget-backed cJSON.
    "gog_auth.c", "gog_library.c", "gog_manifest.c", "gog_json.c",
    # GOG A (account integration, docs/GOG.md): the account worker, the GOG provider and the one-time LAN page (listening
    # socket of net_platform: sceNetBind/Listen/Accept).
    "gog_account.c", "provider_gog.c", "lan_paste.c",
    # "Dostęp przez sieć" (1.4.5, docs/LAN_ACCESS.md): the import web page while the app is open (listening socket of net_platform).
    "lan_web.c", "lan_ftp.c", "lan_fs.c",
    # GOG stage 2 (install/launch/cloud): the chunk CDN and secure links (steam_transport, steam_cdn), the install
    # orchestration (steam_cdn, content-system) and GOG Cloud (steam_tls, auth). gog_launch.c (facts file, command line,
    # registry fragment) and gog_playtime.c (queue; transport injected) have no network code and stay.
    "gog_cdn.c", "gog_install.c", "gog_task.c", "gog_cloud.c",
    # Interface language (docs/I18N.md): ui-lang.txt through private_store. i18n.c / i18n_plural.c / i18n_parse.c have no IO
    # and stay.
    "i18n_store.c",
    # "Moje presety" (docs/GAME_PRESETS.md, night 2026-11-15 L3): presets.bin through private_store, records of game_profile.
    "game_preset.c", "game_config.c",
    # App self-update (docs/NIGHT_PLAN_2026-12-13.md 1b): GitHub releases through release_fetch (Mbed TLS, sockets).
    "app_update.c",
    # Private runtime from a GitHub release (docs/NIGHT_PLAN_2026-12-13.md 1a): download/unzip (steam_transport, Mbed TLS,
    # tinfl) and the runtime install job on top of it.
    "release_fetch.c", "runtime_fetch.c",
    # Ustawienia "Runtime" / "Aktualizacja aplikacji" (docs/NIGHT_PLAN_2026-12-13.md row 2): the jobs of both on one worker.
    "system_update.c"})
# UI 2.0 preview (make preview-ui2): the screens harness of tests/test_ui_screens.py.
PREVIEW_UI2_SOURCES = ["tests/ui_screens_harness.c", "src/ui_screens.c", "src/ui_forest.c", "src/cover_image.c", "src/performance.c", "src/ui_screens_system.c", "src/ui_widgets.c", "src/ui_render.c",
                       "src/app_shell.c", "src/navigation.c", "src/draw_list.c", "src/draw_cpu.c", "src/draw_vk.c", "src/font_atlas.c",
                       "src/ui_icons.c", "src/memory_budget.c", "src/library_search.c", "src/library_sort.c", "src/game_details.c",
                       "src/playtime_display.c", "src/i18n.c", "src/i18n_plural.c", "src/qr_code.c"]


VERSION_PATTERN = re.compile(r"(0|[1-9][0-9]?)\.(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})")


def app_version(path=None):
    """Semantic version of the app (docs/VERSIONING.md): MAJOR.MINOR.PATCH in the VERSION file, MAJOR <= 99 and MINOR,
    PATCH <= 999 so it maps onto param.json contentVersion "MM.mmm.ppp"."""
    text = (path or ROOT / "VERSION").read_text().strip()
    if not VERSION_PATTERN.fullmatch(text):
        raise RuntimeError(f"Plik VERSION musi zawierac MAJOR.MINOR.PATCH (np. 1.0.0), jest: {text!r}")
    return text


def content_version(version):
    """param.json contentVersion of a version: 1.2.3 -> "01.002.003"."""
    major, minor, patch = (int(part) for part in version.split("."))
    return f"{major:02d}.{minor:03d}.{patch:03d}"


def payload_sources(headless=False, interactive=False):
    """C sources of one payload flavour (sorted paths)."""
    sources = sorted((ROOT / "src").glob("*.c"))
    if headless:
        return [p for p in sources if p.name in {"main.c", "diagnostics.c"}]
    if not interactive:
        return [p for p in sources if not p.name.startswith("steam_") and p.name not in PAYLOAD_NETWORK_SOURCES]
    return sources


def run(args, **kwargs):
    return subprocess.run([str(a) for a in args], check=True, **kwargs)


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def llvm_path():
    if not shutil.which("brew"):
        raise RuntimeError("Brak Homebrew. Zainstaluj je z https://brew.sh i ponow make setup.")
    prefix = run(["brew", "--prefix", LOCK["llvm_formula"]], capture_output=True, text=True)
    return Path(prefix.stdout.strip()) / "bin"


PAYLOAD_LOCK = LOCK["payload_sdk"]
PAYLOAD_SDK = TOOLS / f"payload-sdk-{PAYLOAD_LOCK['revision'][:12]}" / "ps5-payload-sdk"


def payload_clang(config):
    """prospero-clang of the payload SDK (toolchain.lock.json "payload_sdk"), built from its source once a revision."""
    clang, marker = PAYLOAD_SDK / "bin/prospero-clang", PAYLOAD_SDK.parent / "revision"
    revision = PAYLOAD_LOCK["revision"]
    if clang.is_file() and marker.is_file() and marker.read_text().strip() == revision:
        return clang
    TOOLS.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="payload-sdk-", dir=TOOLS) as directory:
        source, staging = Path(directory) / "source", Path(directory) / "install"
        run(["git", "init", "-q", source])
        run(["git", "-C", source, "fetch", "-q", "--depth", "1", PAYLOAD_LOCK["repository"] + ".git", revision])
        run(["git", "-C", source, "checkout", "-q", "--detach", "FETCH_HEAD"])
        if run(["git", "-C", source, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip() != revision:
            raise RuntimeError("SDK payloadow: pobrano inna rewizje niz w toolchain.lock.json.")
        table = (source / "crt/kernel.c").read_text()
        for firmware in PAYLOAD_LOCK["firmware"]:
            if f"case 0x{firmware.replace('.', '')}0000:" not in table:
                raise RuntimeError(f"SDK payloadow nie zna firmware {firmware}.")
        (staging / "ps5-payload-sdk").mkdir(parents=True)
        run(["make", "-C", source, f"DESTDIR={staging / 'ps5-payload-sdk'}", "install", f"LLVM_CONFIG={config}"], capture_output=True)
        (staging / "revision").write_text(revision + "\n")
        shutil.rmtree(PAYLOAD_SDK.parent, ignore_errors=True)
        staging.replace(PAYLOAD_SDK.parent)
    return clang


def check_payload(path):
    """The crt linked into an elfldr/pldmgr payload has the newest kernel's table; an older crt ends before main() there."""
    offset = int(PAYLOAD_LOCK["rootvnode_offset"], 16)
    if struct.pack("<I", offset) not in Path(path).read_bytes():
        raise RuntimeError(f"{Path(path).name}: crt bez obslugi firmware {PAYLOAD_LOCK['firmware'][-1]} (toolchain.lock.json payload_sdk).")


def environment():
    llvm = llvm_path()
    config = llvm / "llvm-config"
    if not config.is_file() or not (SDK / "bin/prospero-clang").is_file():
        raise RuntimeError("Brak toolchainu; wykonaj make setup.")
    version = run([config, "--version"], capture_output=True, text=True).stdout.strip()
    if version != LOCK["llvm_version"]:
        raise RuntimeError(f"LLVM {version} nie pasuje do locka {LOCK['llvm_version']}.")
    env = os.environ.copy()
    env["LLVM_CONFIG"] = str(config)
    env["PS5_PAYLOAD_SDK"] = str(SDK)
    return llvm, env


def setup():
    if platform.system() != "Darwin":
        raise RuntimeError("Ten bootstrap jest przygotowany dla macOS.")
    llvm = llvm_path()
    if not (llvm / "llvm-config").is_file():
        env = os.environ.copy()
        env.update(HOMEBREW_NO_AUTO_UPDATE="1", HOMEBREW_NO_INSTALL_CLEANUP="1")
        run(["brew", "install", LOCK["llvm_formula"]], env=env)
    archive = TOOLS / "downloads" / f"ps5-payload-sdk-{LOCK['sdk_version']}.zip"
    archive.parent.mkdir(parents=True, exist_ok=True)
    if not archive.exists():
        partial = archive.with_suffix(".part")
        try:
            with urllib.request.urlopen(LOCK["sdk_url"], timeout=60) as response, partial.open("wb") as output:
                shutil.copyfileobj(response, output)
            partial.replace(archive)
        finally:
            partial.unlink(missing_ok=True)
    if sha256(archive) != LOCK["sdk_sha256"]:
        raise RuntimeError(f"Bledna suma SDK: {archive}. Usun archiwum i ponow setup.")
    destination = SDK.parent
    marker = destination / "archive.sha256"
    if not destination.exists():
        with tempfile.TemporaryDirectory(prefix="sdk-", dir=TOOLS) as tmp:
            staging = Path(tmp) / "install"
            staging.mkdir()
            run(["unzip", "-q", archive, "-d", staging])
            (staging / "archive.sha256").write_text(LOCK["sdk_sha256"] + "\n")
            staging.rename(destination)
    if not marker.is_file() or marker.read_text().strip() != LOCK["sdk_sha256"]:
        raise RuntimeError("Istniejaca instalacja SDK nie odpowiada lockowi; sprawdz .toolchain.")
    doctor()


def doctor():
    llvm, env = environment()
    for name in ["clang", "ld.lld", "llvm-readelf", "llvm-config"]:
        if not (llvm / name).is_file():
            raise RuntimeError(f"Brak narzedzia: {llvm / name}")
    run([SDK / "bin/prospero-clang", "--version"], env=env)
    print(f"Host: {platform.system()} {platform.machine()}")
    print(f"SDK: {SDK}\nLLVM: {llvm}\nCel: {LOCK['target']}")


def build(log_host=None, log_port=9022, selftest=False, headless=False, screen_seconds=20, interactive=False, performance_probe=False,
          variant="", release=False, loadexec_probe=False):
    if log_host:
        log_host = str(ipaddress.IPv4Address(log_host))
    else:
        log_host = ""
    if not 1 <= log_port <= 65535:
        raise RuntimeError("Port logow musi byc z zakresu 1–65535.")
    if not 1 <= screen_seconds <= 45:
        raise RuntimeError("Czas ekranu musi byc z zakresu 1–45 sekund.")
    llvm, env = environment()
    BUILD.mkdir(exist_ok=True)
    DIST.mkdir(exist_ok=True)
    inputs = [str(p.relative_to(ROOT)) for p in sorted((ROOT / "src").glob("*")) if p.suffix in {".c", ".h"}]
    inputs += [str(p.relative_to(ROOT)) for p in sorted((ROOT / "steam_online").rglob("*"))
               if p.suffix in {".c", ".h", ".sh", ".def"} and "tests" not in p.parts]
    inputs += [str(p.relative_to(ROOT)) for p in sorted((ROOT / "src/shaders").glob("*")) if p.is_file()]
    inputs += ["scripts/ps5.py", "scripts/diagnostics.py", "toolchain.lock.json", "Makefile"]
    inputs += [str(p.relative_to(ROOT)) for p in sorted((ROOT / "service").rglob("*")) if p.is_file() and "node_modules" not in p.parts]
    inputs += ["scripts/lan_assets.py", "scripts/network_deps.py", "scripts/service.py", "network-deps.lock.json", "steam-protocol.lock.json"]
    inputs += ["scripts/contract.py", "scripts/contract_http.py", "scripts/steam_adapter.py",
               "scripts/contract_setup.py", "scripts/contract_codegen.py"]
    inputs += [str(p.relative_to(ROOT)) for p in sorted((ROOT / "contract").rglob("*")) if p.is_file()]
    # Release builds use the built-in network configuration. Local test CAs and
    # development addresses must not influence the public build ID or manifest.
    if not release:
        inputs += [str(p.relative_to(ROOT)) for p in sorted((ROOT / "config").glob("*")) if p.is_file()]
    inputs += [str(p.relative_to(ROOT)) for p in sorted((ROOT / "assets").rglob("*")) if p.is_file()]
    inputs += [str(p.relative_to(ROOT)) for folder in ["third_party", "packaging", "console"]
               for p in sorted((ROOT / folder).rglob("*")) if p.is_file()]
    if (ROOT / "scripts/native_app.py").exists():
        inputs.append("scripts/native_app.py")
        inputs.append("scripts/native_imports.py")
    fingerprints = {name: sha256(ROOT / name) for name in inputs}
    import contract_codegen
    contract_codegen.check()
    cjson=json.loads((ROOT / "third_party/cjson/UPSTREAM.json").read_text())
    for name,digest in cjson["files_sha256"].items():
        if sha256(ROOT / "third_party/cjson" / name)!=digest:
            raise RuntimeError("Zmienione przypiete zrodlo cJSON.")
    qr=json.loads((ROOT / "third_party/qrcodegen/UPSTREAM.json").read_text())
    for name,digest in qr["files_sha256"].items():
        if sha256(ROOT / "third_party/qrcodegen" / name)!=digest:
            raise RuntimeError("Zmienione przypiete zrodlo QR.")
    stb=json.loads((ROOT / "third_party/stb/UPSTREAM.json").read_text())
    for name,digest in stb["sha256"].items():
        if sha256(ROOT / "third_party/stb" / name)!=digest: raise RuntimeError("Zmienione przypiete zrodlo stb_image.")
    config = {"log_host": log_host, "log_port": log_port, "selftest": bool(selftest)}
    screen = {"enabled": not headless, "seconds": None if interactive else screen_seconds,
              "interactive": bool(interactive), "width": 1920, "height": 1080, "performance_probe": bool(performance_probe)}
    if loadexec_probe:
        # docs/research/RUNTIME_PRIVATE.md R1: a test build only, with its own build ID.
        screen["loadexec_probe"] = True
    if variant:
        # Native GPU flavours (native_app.py --gpu/--gpu-probe) get their own build ID.
        screen["variant"] = str(variant)
    version = app_version()
    build_id = hashlib.sha256(json.dumps({"sources": fingerprints, "diagnostics": config, "screen": screen, "version": version}, sort_keys=True).encode()).hexdigest()[:12]
    (BUILD / "build_info.h").write_text(
        f'#define PS5PCGL_BUILD_ID "{build_id}"\n'
        f'#define PS5PCGL_VERSION "{version}"\n'
        f'#define PS5PCGL_SDK_VERSION "{LOCK["sdk_version"]}"\n'
        f'#define PS5PCGL_LOG_HOST "{log_host}"\n'
        f'#define PS5PCGL_LOG_PORT {log_port}\n'
        f'#define PS5PCGL_DIAG_SELFTEST {int(bool(selftest))}\n'
        f'#define PS5PCGL_SCREEN_ENABLED {int(not headless)}\n'
        f'#define PS5PCGL_INTERACTIVE {int(bool(interactive))}\n'
        f'#define PS5PCGL_SCREEN_SECONDS {screen_seconds}\n'
        f'#define PS5PCGL_PERF_PROBE {int(bool(performance_probe))}\n'
        f'#define PS5PCGL_LOADEXEC_PROBE {int(bool(loadexec_probe))}\n')
    candidate = BUILD / "ps5pcgl-hello.next.elf"
    sources = payload_sources(headless, interactive)
    args = [SDK / "bin/prospero-clang", "-std=c11", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
            f"-ffile-prefix-map={ROOT}=.", "-fdebug-compilation-dir=.",
            "-I", BUILD, "-idirafter", ROOT / "third_party/libmspack/mspack", "-o", candidate, *sources]
    if not headless:
        args += ["-lSceVideoOut", "-lSceSystemService", "-lScePad", "-lSceUserService"]
    if interactive:
        import lan_assets
        import network_deps
        lan_assets.generate(BUILD)
        tls_source,tls_archive=network_deps.build()
        network_deps.configuration(BUILD, release=release)
        args += ["-I", tls_source / "include", "-I", ROOT / "src", '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                 tls_archive, "-lSceNet", "-lSceRandom"]
    run(args, env=env, cwd=ROOT)
    report = verify(candidate)
    candidate.replace(ELF)
    manifest = {"build_id": build_id, "version": version, "elf": ELF.name, "sha256": sha256(ELF),
                "sdk": LOCK, "source_sha256": fingerprints, "elf_checks": report, "diagnostics": config, "screen": screen,
                "host": f"{platform.system()} {platform.machine()}",
                "clang": run([llvm / "clang", "--version"], capture_output=True, text=True).stdout.splitlines()[0],
                "runtime_test": "NOT_RUN_ON_PS5"}
    (DIST / "build-info.json").write_text(json.dumps(manifest, indent=2) + "\n")
    (DIST / "ps5pcgl-hello.elf.sha256").write_text(f"{manifest['sha256']}  {ELF.name}\n")
    print(f"Build {build_id}: {ELF} ({ELF.stat().st_size} bajtow)")
    print("Kompilacja i weryfikacja statyczna OK. Uruchomienie na PS5: jeszcze niepotwierdzone.")


def verify(path=None):
    path = ELF if path is None else path
    data = path.read_bytes()
    if len(data) < 64 or data[:7] != b"\x7fELF\x02\x01\x01":
        raise RuntimeError("Plik nie jest ELF64 little-endian.")
    kind, machine = struct.unpack_from("<HH", data, 16)
    entry, phoff = struct.unpack_from("<QQ", data, 24)
    phsize, phcount = struct.unpack_from("<HH", data, 54)
    if kind != 3 or machine != 62 or not phcount or phsize != 56:
        raise RuntimeError("Nieoczekiwany typ ELF, architektura lub naglowki programu.")
    if phoff + phsize * phcount > len(data):
        raise RuntimeError("Uciete naglowki programu.")
    executable_entry = False
    for i in range(phcount):
        ptype, flags, offset, vaddr, _, filesz, memsz, _ = struct.unpack_from("<IIQQQQQQ", data, phoff + i * phsize)
        if ptype == 1:
            if offset + filesz > len(data) or filesz > memsz:
                raise RuntimeError("Niepoprawny segment LOAD.")
            executable_entry |= bool(flags & 1 and vaddr <= entry < vaddr + memsz)
    if not executable_entry:
        raise RuntimeError("Punkt wejscia nie lezy w wykonywalnym segmencie LOAD.")
    if b"PS5 PC Game Launcher: ELF dziala! Build" not in data:
        raise RuntimeError("Brak komunikatu identyfikujacego nasz payload.")
    llvm, _ = environment()
    BUILD.mkdir(exist_ok=True)
    report = run([llvm / "llvm-readelf", "-h", "-l", "-d", "-r", path], capture_output=True, text=True)
    (BUILD / "elf-report.txt").write_text(report.stdout)
    print("ELF64 x86-64 ET_DYN: naglowki, segmenty i punkt wejscia poprawne.")
    return {"class": "ELF64", "machine": "x86-64", "type": "ET_DYN",
            "entry": hex(entry), "program_headers": phcount}


def send(host, port, idle_timeout, trace=None):
    if not host:
        raise RuntimeError("Podaj adres: PS5_HOST=192.168.1.50 make send (przykladowy adres).")
    if not 1 <= port <= 65535 or not 0 < idle_timeout <= 60:
        raise RuntimeError("Port musi byc z zakresu 1–65535, timeout z zakresu (0, 60].")
    verify()
    manifest = json.loads((DIST / "build-info.json").read_text())
    if sha256(ELF) != manifest["sha256"] or any(
            sha256(ROOT / name) != digest for name, digest in manifest["source_sha256"].items()):
        raise RuntimeError("ELF lub zrodla nie pasuja do manifestu; najpierw wykonaj make.")
    payload = ELF.read_bytes()
    if trace:
        trace("transfer.start", host=host, port=port, bytes=len(payload), sha256=sha256(ELF))
    print(f"Wysylanie {len(payload)} bajtow do {host}:{port}...", flush=True)
    with socket.create_connection((host, port), timeout=5) as connection:
        if trace:
            trace("transfer.connected")
        connection.settimeout(10)
        connection.sendall(payload)
        connection.shutdown(socket.SHUT_WR)
        if trace:
            trace("transfer.sent", bytes=len(payload))
        connection.settimeout(idle_timeout)
        received = 0
        while received < 262144:
            try:
                chunk = connection.recv(min(4096, 262144 - received))
            except socket.timeout:
                print("Brak dalszej odpowiedzi loadera w wyznaczonym czasie.")
                break
            if not chunk:
                break
            received += len(chunk)
            print(chunk.decode("utf-8", errors="replace"), end="", flush=True)
    print("\nTransfer zakonczony. Potwierdz start po powiadomieniu PS5 PC Game Launcher z numerem builda.")
    print("Sam udany transfer TCP nie potwierdza wykonania kodu na konsoli.")


def send_pldmgr(host, port, trace=None, artifact=None, manifest_path=None, prefix="ps5pcgldiag"):
    """Explicit pldmgr 0.6.3 upload/import and launch; never alters autoload."""
    artifact = Path(artifact) if artifact else ELF
    verify(artifact)
    manifest = json.loads((Path(manifest_path) if manifest_path else DIST / "build-info.json").read_text())
    digest = sha256(artifact)
    if digest != manifest["sha256"] or any(
            sha256(ROOT / name) != expected for name, expected in manifest["source_sha256"].items()):
        raise RuntimeError("ELF lub zrodla nie pasuja do manifestu; najpierw wykonaj make.")
    base = f"http://{host}:{port}"
    def request(route, data=None):
        req = urllib.request.Request(base + route, data=data,
                                     headers={"X-PLDMGR-Request": "1", "Content-Type": "application/octet-stream"})
        with urllib.request.urlopen(req, timeout=10) as response:
            return response.read(1024 * 1024)
    version = request("/version").decode().strip()
    if version not in PLDMGR_TESTED:
        raise RuntimeError(f"API testowane dla pldmgr {', '.join(sorted(PLDMGR_TESTED))}; konsola zglasza {version!r}.")
    filename = f"{prefix}{manifest['build_id']}.elf"
    if not PLDMGR_OURS.fullmatch(filename):
        raise RuntimeError("Payload filename must use a tracked PS5 PC Game Launcher prefix and build ID.")
    def installed():
        listing = json.loads(request("/list_payloads"))
        return [item for item in listing["items"] if item.get("filename") == filename]
    items = installed()
    if not items:
        size = pldmgr_upload_size(artifact, trace)
        prune_pldmgr_uploads(host, port, keep=1, trace=trace)
        if trace:
            trace("pldmgr.upload.start", host=host, port=port, filename=filename, sha256=digest)
        query = urllib.parse.urlencode({"filename": filename, "mode": "new"})
        try:
            response = request("/manage:upload?" + query, artifact.read_bytes())
        except OSError as error:
            raise RuntimeError(f"Pldmgr przerwal wysylke {size} B ({type(error).__name__}); "
                               "przy duzym ELF zobacz docs/DEPLOYMENT.md (FTP).") from error
        if response.strip() != b"OK":
            raise RuntimeError("Pldmgr nie potwierdzil importu ELF.")
        items = installed()
    if len(items) != 1:
        raise RuntimeError("Nie mozna jednoznacznie wskazac zaimportowanego ELF; nie uruchamiam.")
    remote_digest = items[0].get("checksum")
    if remote_digest and remote_digest != digest:
        raise RuntimeError("Pldmgr zglasza inna sume ELF; nie uruchamiam.")
    slot = items[0]["slot"]
    if trace:
        trace("pldmgr.upload.accepted", filename=filename, slot=slot,
              local_sha256=digest, remote_checksum_verified=bool(remote_digest))
        trace("pldmgr.launch.requested", slot=slot)
    receipt = remember_pldmgr_upload(host, port, {
        "filename": filename, "slot": slot, "sha256": digest,
        "build": manifest["build_id"], "artifact": str(artifact.resolve())})
    response = request("/loadpayload:" + urllib.parse.quote(slot, safe=""), b"")
    if response.strip() != b"OK":
        raise RuntimeError("Pldmgr nie potwierdzil zlecenia uruchomienia ELF.")
    if trace:
        trace("pldmgr.launch.accepted", slot=slot)
    print(f"Pldmgr przyjal uruchomienie {filename}. Czekam na logi aplikacji.", flush=True)
    return receipt


def remove_pldmgr_upload(host, port, upload, completed, trace=None):
    """Remove exactly this run's temporary payload after a verified clean exit.

    Keep a hash-verified local ELF for recovery. This never enumerates payloads
    for deletion by prefix or touches the installed native app or its data.
    """
    if not (completed.get("outcome") == "success" and completed.get("complete") and
            completed.get("exit_code") == 0 and completed.get("build") == upload.get("build")):
        raise RuntimeError("Temporary payload is not confirmed finished.")
    filename, slot = upload.get("filename", ""), upload.get("slot", "")
    if (not re.fullmatch(r"(?:ps5pcgl|ps5steam)(?:diag|install|repair|reregister|update|readprobe|perf|nativeprobe)[0-9a-f]{12}\.elf", filename)
            or not slot.startswith("local/") or "/" in slot[6:] or ".." in slot):
        raise RuntimeError("Refusing an unrelated payload cleanup.")
    artifact = Path(upload["artifact"])
    if not artifact.is_file() or sha256(artifact) != upload["sha256"]:
        raise RuntimeError("Local recovery artifact differs from the upload.")
    backup = ROOT / ".toolchain/pldmgr-uploads" / filename
    backup.parent.mkdir(parents=True, exist_ok=True)
    if backup.exists() and sha256(backup) != upload["sha256"]:
        raise RuntimeError("Existing recovery copy differs from the upload.")
    if artifact.resolve() != backup.resolve(): shutil.copy2(artifact, backup)
    if sha256(backup) != upload["sha256"]:
        raise RuntimeError("Recovery copy verification failed.")
    base = f"http://{host}:{port}"
    def request(route, data=None):
        req = urllib.request.Request(base + route, data=data,
                headers={"X-PLDMGR-Request": "1", "Content-Type": "application/octet-stream"})
        with urllib.request.urlopen(req, timeout=10) as response:
            return response.read(1024 * 1024)
    if request("/version").decode().strip() not in PLDMGR_TESTED:
        raise RuntimeError("Payload cleanup requires the verified pldmgr API version.")
    def matching():
        items = json.loads(request("/list_payloads"))["items"]
        return [x for x in items if x.get("slot") == slot or x.get("filename") == filename]
    items = matching()
    if not items: return False  # Already removed, e.g. by the user.
    if (len(items) != 1 or items[0].get("slot") != slot or items[0].get("filename") != filename or
            (items[0].get("checksum") and items[0]["checksum"] != upload["sha256"])):
        raise RuntimeError("Remote payload identity changed; cleanup refused.")
    request("/manage:delete?" + urllib.parse.urlencode({"slot": slot}), b"")
    if matching(): raise RuntimeError("Temporary payload is still listed after removal.")
    if trace: trace("pldmgr.cleanup.removed", filename=filename, slot=slot, sha256=upload["sha256"])
    return True



PLDMGR_MAX_VERSIONS = 2
# Largest pldmgr 0.6.3 upload confirmed on the console (FW 13.60): CPU updater
# 007cd38f1389, 2026-10-24. Bigger ones are sent but reported as unconfirmed
# (docs/DEPLOYMENT.md, "Rozmiar wysylki pldmgr").
PLDMGR_CONFIRMED_BYTES = 8107664


def pldmgr_upload_size(artifact, trace=None):
    """Reports the upload size against the confirmed maximum; never refuses."""
    size = Path(artifact).stat().st_size
    confirmed = size <= PLDMGR_CONFIRMED_BYTES
    if trace:
        trace("pldmgr.upload.size", bytes=size, confirmed_bytes=PLDMGR_CONFIRMED_BYTES, within_confirmed=confirmed)
    if not confirmed:
        print(f"Uwaga: ELF ma {size} B, wiecej niz potwierdzone {PLDMGR_CONFIRMED_BYTES} B dla pldmgr; "
              "przy bledzie wysylki uzyj FTP (docs/DEPLOYMENT.md).", flush=True)
    return size
# "ps5steam..." entries were uploaded by builds before the rename (item 67): still ours for the two-version limit.
# 0.6.6 (2026-12-12): same /list_payloads items (filename, slot; checksum still optional), same upload/load/delete routes.
PLDMGR_TESTED = frozenset({"0.6.3", "0.6.6"})
PLDMGR_OURS = re.compile(r"(?:ps5pcgl|ps5steam)(?:diag|install|repair|reregister|update|readprobe|perf|nativeprobe)[0-9a-f]{12}\.elf")

def _pldmgr_ledger(host, port):
    path = ROOT / ".toolchain/pldmgr-uploads/ledger.json"
    if path.exists():
        data = json.loads(path.read_text())
        if data.get("version") != 1 or not isinstance(data.get("targets"), dict):
            raise RuntimeError("Invalid local payload retention ledger.")
    else: data = {"version": 1, "targets": {}}
    return path, data, str(host) + ":" + str(port)

def _save_pldmgr_ledger(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(".tmp")
    temporary.write_text(json.dumps(data, indent=2) + "\n")
    temporary.replace(path)

def remember_pldmgr_upload(host, port, receipt):
    """Keep immutable recovery bytes on the Mac, never another console copy."""
    artifact = Path(receipt["artifact"])
    backup = ROOT / ".toolchain/pldmgr-uploads" / receipt["filename"]
    backup.parent.mkdir(parents=True, exist_ok=True)
    if sha256(artifact) != receipt["sha256"]: raise RuntimeError("Upload artifact changed.")
    if backup.exists() and sha256(backup) != receipt["sha256"]: raise RuntimeError("Recovery copy conflicts.")
    if artifact.resolve() != backup.resolve(): shutil.copy2(artifact, backup)
    if sha256(backup) != receipt["sha256"]: raise RuntimeError("Recovery copy verification failed.")
    receipt = {**receipt, "artifact": str(backup.resolve())}
    path, data, target = _pldmgr_ledger(host, port)
    entries = [x for x in data["targets"].get(target, []) if x["upload"]["filename"] != receipt["filename"]]
    entries.append({"upload": receipt, "completed": None})
    data["targets"][target] = entries;_save_pldmgr_ledger(path, data)
    return receipt

def finish_pldmgr_upload(host, port, receipt, completed, trace=None):
    if not (completed.get("outcome") == "success" and completed.get("complete") and
            completed.get("exit_code") == 0 and completed.get("build") == receipt["build"]):
        raise RuntimeError("Payload completion is not verified.")
    path, data, target = _pldmgr_ledger(host, port)
    for entry in data["targets"].get(target, []):
        if entry["upload"] == receipt:
            entry["completed"] = {k: completed[k] for k in ["outcome", "complete", "exit_code", "build"]}
            _save_pldmgr_ledger(path, data)
            return prune_pldmgr_uploads(host, port, keep=PLDMGR_MAX_VERSIONS, trace=trace)
    raise RuntimeError("Payload completion does not match the upload ledger.")

def prune_pldmgr_uploads(host, port, keep=PLDMGR_MAX_VERSIONS, trace=None):
    """Prune completed tracked runs before a third console entry is uploaded."""
    if keep not in (1, PLDMGR_MAX_VERSIONS): raise RuntimeError("Payload retention limit must be one or two.")
    base = f"http://{host}:{port}"
    def listing():
        req = urllib.request.Request(base + "/list_payloads", headers={"X-PLDMGR-Request": "1"})
        with urllib.request.urlopen(req, timeout=10) as response: items = json.loads(response.read(1024*1024))["items"]
        return [x for x in items if PLDMGR_OURS.fullmatch(x.get("filename", ""))]
    current = listing()
    if len(current) <= keep: return 0
    path, data, target = _pldmgr_ledger(host, port);entries = data["targets"].get(target, []);removed=0
    for entry in entries:
        if len(current) <= keep: break
        receipt, completed = entry["upload"], entry["completed"]
        if not any(x.get("slot")==receipt["slot"] and x.get("filename")==receipt["filename"] for x in current): continue
        if not completed:
            raise RuntimeError("PS5 PC Game Launcher payload limit reached; oldest run is not confirmed finished.")
        if remove_pldmgr_upload(host, port, receipt, completed, trace): removed+=1
        current = listing()
    if len(current) > keep:
        raise RuntimeError("PS5 PC Game Launcher payload limit reached; unfinished/untracked entries will not be deleted automatically.")
    return removed

def diagnose(host, port, log_port, timeout, selftest, transport="tcp", manager_port=8084, headless=False, screen_seconds=20):
    if not host:
        raise RuntimeError("Podaj PS5_HOST, np. PS5_HOST=192.168.1.50 make diagnose.")
    target = socket.gethostbyname(host)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as route:
        route.connect((target, log_port))
        local = route.getsockname()[0]
    # Bind before transferring so even an immediately exiting payload is captured.
    with Capture(ROOT / "logs", local, log_port, target, "pending") as capture:
        build(local, log_port, selftest, headless, screen_seconds)
        manifest = json.loads((DIST / "build-info.json").read_text())
        capture.expected_build = manifest["build_id"]
        capture.path.with_suffix(".build.json").write_text(json.dumps(manifest, indent=2) + "\n")
        capture.host_event("build.ready", build=manifest["build_id"], sha256=manifest["sha256"],
                           log_host=local, selftest=selftest)
        upload = None
        try:
            if transport == "pldmgr":
                upload = send_pldmgr(target, manager_port, trace=capture.host_event)
            else:
                send(target, port, 1, trace=capture.host_event)
        except (OSError, RuntimeError, ValueError) as error:
            capture.host_event("transfer.failed", error_number=getattr(error, "errno", None),
                               error_type=type(error).__name__, http_status=getattr(error, "code", None))
            print(f"Problem transportu: {error}", file=sys.stderr)
        result = capture.collect(timeout)
        if upload and result["outcome"] == "success":
            finish_pldmgr_upload(target, manager_port, upload, result, capture.host_event)
    if result["outcome"] != "success":
        raise RuntimeError("Brak pelnego pozytywnego wyniku aplikacji; sprawdz plik sesji diagnostycznej.")


def capture_logs(host, log_port, timeout):
    manifest = json.loads((DIST / "build-info.json").read_text())
    target = socket.gethostbyname(host) if host else None
    with Capture(ROOT / "logs", "0.0.0.0", log_port, target, manifest["build_id"]) as capture:
        capture.path.with_suffix(".build.json").write_text(json.dumps(manifest, indent=2) + "\n")
        result = capture.collect(timeout)
    if result["outcome"] != "success":
        raise RuntimeError("Nie odebrano pelnej poprawnej sesji; sprawdz zapisane logi.")
    return result


def render_python():
    python = TOOLS / "render-python/bin/python"
    if not python.exists():
        run([sys.executable, "-m", "venv", TOOLS / "render-python"])
    check = subprocess.run([str(python), "-c", "import PIL; assert PIL.__version__ == '12.0.0'"], capture_output=True)
    if check.returncode:
        run([python, "-m", "pip", "install", "-r", ROOT / "requirements-render.txt"])
    return python


def fonts():
    run([render_python(), ROOT / "scripts/generate_fonts.py"])


def preview():
    BUILD.mkdir(exist_ok=True)
    program = BUILD / "preview-screen"
    run(["/usr/bin/clang", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-I", ROOT / "src",
         ROOT / "src/renderer.c", ROOT / "src/library_search.c", ROOT / "src/library_sort.c", ROOT / "src/game_details.c", ROOT / "src/playtime_display.c", ROOT / "src/navigation.c", ROOT / "src/qr_code.c", ROOT / "src/i18n.c", ROOT / "src/i18n_plural.c", ROOT / "tests/preview_main.c", "-o", program])
    for variant in ["menu", "detail", "disconnected", "exit", "network", "network-error", "network-pairing", "login", "login-authenticated", "logout", "licenses", "catalog", "playtime", "settings", "settings-interrupted", "connection", "connection-pairing", "connection-error", "game", "game-time-zero", "game-time-short", "game-time-hour", "game-time-missing", "game-time-max", "library-time", "game-long", "game-missing", "game-loading", "game-stale", "game-disconnected", "library-focus", "storage", "library-games", "library-cover", "library-cover-missing", "library-cover-loading", "library-cover-stale", "search", "search-limit", "search-disconnected", "library-sort-name", "library-sort-time", "library-search", "library-search-empty", "library-loading", "library-empty", "library-no-games", "library-empty-filter", "library-error", "library-error-4", "library-error-7", "library-error-5", "library-retry", "library-time-unavailable", "library-cache", "library-cache-refresh", "library-cache-error", "library-cache-retry", "game-cache"]:
        ppm = BUILD / f"screen-{variant}.ppm"
        png = BUILD / f"screen-{variant}.png"
        run([program, ppm, variant])
        run([render_python(), "-c", "from PIL import Image; import sys; Image.open(sys.argv[1]).save(sys.argv[2])", ppm, png])
        print(f"Podglad renderowany tym samym kodem C: {png}")


def preview_ui2():
    """UI 2.0 screens (every view of tests/ui_screens_harness.c) as PNG files."""
    BUILD.mkdir(exist_ok=True)
    program = BUILD / "preview-ui2"
    run(["/usr/bin/clang", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-I", ROOT / "src",
         *[ROOT / name for name in PREVIEW_UI2_SOURCES], "-o", program])
    folder = BUILD / "ui2-preview"
    folder.mkdir(exist_ok=True)
    run([program, "views", folder], capture_output=True)
    images = sorted(folder.glob("*.ppm"))
    script = "from PIL import Image; import sys\nfor p in sys.argv[1:]: Image.open(p).save(p[:-4] + '.png')"
    run([render_python(), "-c", script, *images])
    print(f"Podglad UI 2.0: {len(images)} widokow w {folder} (PNG, ten sam kod C co testy)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["setup", "doctor", "build", "verify", "send", "diagnose", "capture", "preview", "preview-ui2", "fonts", "clean"])
    parser.add_argument("--host", default=os.environ.get("PS5_HOST"))
    parser.add_argument("--port", type=int, default=int(os.environ.get("PS5_PORT", "9021")))
    parser.add_argument("--idle-timeout", type=float, default=5)
    parser.add_argument("--log-host", default=os.environ.get("PS5_LOG_HOST", ""))
    parser.add_argument("--log-port", type=int, default=int(os.environ.get("PS5_LOG_PORT", "9022")))
    parser.add_argument("--timeout", type=float, default=40)
    parser.add_argument("--selftest", action="store_true", default=os.environ.get("PS5_DIAG_SELFTEST") == "1")
    parser.add_argument("--transport", choices=["tcp", "pldmgr"], default=os.environ.get("PS5_TRANSPORT", "tcp"))
    parser.add_argument("--manager-port", type=int, default=8084)
    parser.add_argument("--headless", action="store_true", default=os.environ.get("PS5_HEADLESS") == "1")
    parser.add_argument("--screen-seconds", type=int, default=int(os.environ.get("PS5_SCREEN_SECONDS", "20")))
    args = parser.parse_args()
    if not 0 < args.timeout <= 60 or not 1 <= args.log_port <= 65535 or not 1 <= args.manager_port <= 65535:
        parser.error("Timeout musi nalezec do (0, 60], port logow do 1–65535.")
    if args.action == "send":
        send(args.host, args.port, args.idle_timeout)
    elif args.action == "diagnose":
        diagnose(args.host, args.port, args.log_port, args.timeout, args.selftest, args.transport,
                 args.manager_port, args.headless, args.screen_seconds)
    elif args.action == "capture":
        capture_logs(args.host, args.log_port, args.timeout)
    elif args.action == "build":
        build(args.log_host, args.log_port, args.selftest, args.headless, args.screen_seconds)
    elif args.action == "clean":
        for directory in [BUILD, DIST]:
            if directory.exists():
                shutil.rmtree(directory)
    elif args.action == "preview-ui2":
        preview_ui2()
    else:
        globals()[args.action]()


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, OSError, subprocess.CalledProcessError) as error:
        print(f"Blad: {error}", file=sys.stderr)
        sys.exit(1)
