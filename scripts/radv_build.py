#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Pinned Docker build of the RADV archive for the --gpu native flavour.

Commands:
  build    build the image (docker/radv/Dockerfile) and the archive into
           .toolchain/radv/<mesa-rev-12>/radv (cache volume ps5steam-radv-work)
  verify   check the exported artifacts against SHA256SUMS and the lock
           (third_party/radv/UPSTREAM.json); prints the artifact directory
  lock     record the artifact hashes of a verified build in UPSTREAM.json
  headers  fetch the pinned Khronos Vulkan headers (host compile checks/tests)
  glslang  build the pinned glslangValidator on the host (no CMake, no
           upstream scripts) into .toolchain/glslang/<tag>
  shaders  regenerate src/shaders/*.spv.inc from src/shaders/*.glsl with
           the pinned host glslangValidator; --check compares without writing
  lavapipe compile and run tests/draw_vk_lavapipe.c in the image against
           Mesa's lavapipe (software Vulkan): draws the reference scene
           through draw_vk and compares with draw_cpu (optional check)
  lavapipe-views  every view of tests/ui_screens_harness.c through draw_vk
           on lavapipe vs the CPU raster (item 60 step 3); --dump DIR
           writes cpu/gpu/diff PPMs of views outside the tolerance
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
LOCK_PATH = ROOT / "third_party/radv/UPSTREAM.json"
DOCKER_DIR = ROOT / "docker/radv"
IMAGE = "ps5steam-radv:1"
VOLUME = "ps5steam-radv-work"
SHADER_DIR = ROOT / "src/shaders"
# Artifacts a --gpu link needs (relative to the artifact directory).
REQUIRED = ["lib/libvulkan_radeon.ps5.a", "lib/libps5platform.a", "lib/libclang_rt.builtins-x86_64.a",
            "include/vulkan/vulkan.h", "include/vulkan/vulkan_core.h", "ld/ps5-pie-unwind.ld",
            "PROVENANCE.txt", "SHA256SUMS"]


def lock():
    return json.loads(LOCK_PATH.read_text())


def sha256(path):
    digest = hashlib.sha256()
    with Path(path).open("rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def artifact_dir(data=None):
    data = data or lock()
    return ROOT / data["artifacts_dir"]


def run(args, **kwargs):
    return subprocess.run([str(a) for a in args], check=True, **kwargs)


def docker_platform(requested):
    if requested:
        return requested
    machine = os.uname().machine
    return "linux/arm64" if machine in {"arm64", "aarch64"} else "linux/amd64"


def build_image(platform):
    if not shutil.which("docker"):
        raise RuntimeError("Brak Dockera: budowa RADV wymaga Linuksa w kontenerze.")
    run(["docker", "build", "--platform", platform, "-t", IMAGE, DOCKER_DIR])


def build(platform=None, jobs=6):
    """Builds in a named container and copies /out back with docker cp: no
    bind mount of the project (a bind mount of a folder under ~/Documents
    waits for a macOS privacy prompt and blocks every container start)."""
    data = lock()
    platform = docker_platform(platform)
    build_image(platform)
    out = artifact_dir(data)
    out.parent.mkdir(parents=True, exist_ok=True)
    sources = data["sources"]
    builtins = sources["clang_rt_builtins"]
    env = {"MESA_REVISION": sources["mesa"]["revision"], "SDK_REVISION": sources["sdk_fork"]["revision"],
           "VULKAN_REVISION": sources["ps5_vulkan"]["revision"], "BUILTINS_URL": builtins["url"],
           "BUILTINS_DEB_SHA256": builtins["deb_sha256"], "BUILTINS_SHA256": builtins["member_sha256"],
           "JOBS": str(jobs)}
    name = f"ps5steam-radv-build-{os.getpid()}"
    args = ["docker", "create", "--name", name, "--platform", platform, "-v", f"{VOLUME}:/work"]
    for key, value in env.items():
        args += ["-e", f"{key}={value}"]
    run([*args, IMAGE, "build-radv.sh"], stdout=subprocess.DEVNULL)
    try:
        run(["docker", "start", "-a", name])
        staging = out.with_name(out.name + ".new")
        shutil.rmtree(staging, ignore_errors=True)
        run(["docker", "cp", f"{name}:/out/radv", staging])
        sources_dir = out.parent / "sources"
        sources_dir.mkdir(exist_ok=True)
        run(["docker", "cp", f"{name}:/out/sources/.", sources_dir])
        shutil.rmtree(out, ignore_errors=True)
        staging.rename(out)
    finally:
        subprocess.run(["docker", "rm", "-f", name], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return verify()


def parse_sums(path):
    sums = {}
    for line in path.read_text().splitlines():
        if not line.strip():
            continue
        digest, name = line.split(maxsplit=1)
        name = name.lstrip("*")
        if name.startswith("./"):
            name = name[2:]
        if len(digest) != 64 or ".." in Path(name).parts or name.startswith("/"):
            raise RuntimeError(f"Bledny wpis SHA256SUMS: {line[:80]}")
        sums[name] = digest
    return sums


def verify(quiet=False):
    """Returns the artifact directory after checking every exported file."""
    data = lock()
    directory = artifact_dir(data)
    missing = [name for name in REQUIRED if not (directory / name).is_file()]
    if missing:
        raise RuntimeError(f"Brak artefaktow RADV ({', '.join(missing)}); uruchom scripts/radv_build.py build.")
    sums = parse_sums(directory / "SHA256SUMS")
    unlisted = [name for name in REQUIRED if name != "SHA256SUMS" and name not in sums]
    if unlisted:
        raise RuntimeError(f"SHA256SUMS nie obejmuje: {', '.join(unlisted)}")
    for name, digest in sums.items():
        if not (directory / name).is_file():
            raise RuntimeError(f"Brak artefaktu z SHA256SUMS: {name}")
        if sha256(directory / name) != digest:
            raise RuntimeError(f"Zmieniony artefakt RADV: {name}")
    provenance = (directory / "PROVENANCE.txt").read_text()
    for key, source in [("revision", "mesa"), ("sdk", "sdk_fork"), ("ps5_vulkan", "ps5_vulkan")]:
        if f"\n{key}: {data['sources'][source]['revision']}\n" not in provenance:
            raise RuntimeError(f"PROVENANCE nie odpowiada przypieciu {source}.")
    if sha256(directory / "lib/libclang_rt.builtins-x86_64.a") != data["sources"]["clang_rt_builtins"]["member_sha256"]:
        raise RuntimeError("Bledna suma libclang_rt.builtins-x86_64.a.")
    for name, digest in data.get("artifacts_sha256", {}).items():
        if sums.get(name) != digest:
            raise RuntimeError(f"Artefakt {name} nie odpowiada lockowi third_party/radv/UPSTREAM.json.")
    if not quiet:
        print(directory)
    return directory


def record_lock():
    directory = verify(quiet=True)
    data = lock()
    sums = parse_sums(directory / "SHA256SUMS")
    data["artifacts_sha256"] = {name: sums[name] for name in
                                ["lib/libvulkan_radeon.ps5.a", "lib/libps5platform.a",
                                 "lib/libclang_rt.builtins-x86_64.a", "ld/ps5-pie-unwind.ld"]}
    LOCK_PATH.write_text(json.dumps(data, indent=2) + "\n")
    print(json.dumps(data["artifacts_sha256"], indent=2))


# --- Vulkan headers for host checks ------------------------------------------

def fetch_headers():
    """Downloads the pinned Khronos headers (same VK_HEADER_VERSION as the archive)."""
    import tarfile
    import urllib.request
    data = lock()
    source = data["sources"]["vulkan_headers"]
    target = ROOT / data["vulkan_headers_dir"]
    if (target / "vulkan/vulkan_core.h").is_file():
        print(target)
        return target
    downloads = ROOT / ".toolchain/downloads"
    downloads.mkdir(parents=True, exist_ok=True)
    archive = downloads / f"Vulkan-Headers-{source['tag']}.tar.gz"
    if not archive.is_file() or sha256(archive) != source["sha256"]:
        partial = archive.with_suffix(".part")
        with urllib.request.urlopen(source["url"], timeout=60) as response, partial.open("wb") as out:
            shutil.copyfileobj(response, out)
        partial.replace(archive)
    if sha256(archive) != source["sha256"]:
        raise RuntimeError("Bledna suma Vulkan-Headers.")
    with tempfile.TemporaryDirectory(prefix="vkh-", dir=downloads) as tmp:
        with tarfile.open(archive) as tar:
            members = [m for m in tar.getmembers() if m.isfile() and "/include/" in m.name
                       and ".." not in Path(m.name).parts and not m.name.startswith("/")]
            tar.extractall(tmp, members=members)
        include = next(Path(tmp).glob("Vulkan-Headers-*/include"))
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copytree(include, target)
    print(target)
    return target


GLSLANG_SOURCES = ["glslang/GenericCodeGen/*.cpp", "glslang/MachineIndependent/*.cpp",
                   "glslang/MachineIndependent/preprocessor/*.cpp", "glslang/OSDependent/Unix/ossource.cpp",
                   "glslang/ResourceLimits/ResourceLimits.cpp", "glslang/CInterface/glslang_c_interface.cpp",
                   "SPIRV/GlslangToSpv.cpp", "SPIRV/InReadableOrder.cpp", "SPIRV/Logger.cpp", "SPIRV/SpvBuilder.cpp",
                   "SPIRV/SpvPostProcess.cpp", "SPIRV/doc.cpp", "SPIRV/disassemble.cpp", "SPIRV/SPVRemapper.cpp",
                   "SPIRV/SpvTools.cpp", "SPIRV/CInterface/spirv_c_interface.cpp", "StandAlone/StandAlone.cpp"]


def glslang_path():
    data = lock()
    return ROOT / data["glslang_dir"] / "bin/glslangValidator"


def build_glslang():
    """Builds the pinned glslangValidator (same release as the image's
    glslang-tools) with the host clang++, without CMake and without running any
    script from the archive: the two generated headers are written here."""
    import tarfile
    import urllib.request
    from concurrent.futures import ThreadPoolExecutor
    data = lock()
    source = data["sources"]["glslang"]
    binary = glslang_path()
    if binary.is_file():
        print(binary)
        return binary
    downloads = ROOT / ".toolchain/downloads"
    downloads.mkdir(parents=True, exist_ok=True)
    archive = downloads / f"glslang-{source['tag']}.tar.gz"
    if not archive.is_file() or sha256(archive) != source["sha256"]:
        partial = archive.with_suffix(".part")
        with urllib.request.urlopen(source["url"], timeout=60) as response, partial.open("wb") as out:
            shutil.copyfileobj(response, out)
        partial.replace(archive)
    if sha256(archive) != source["sha256"]:
        raise RuntimeError("Bledna suma zrodel glslang.")
    major, minor, patch = source["tag"].split(".")
    with tempfile.TemporaryDirectory(prefix="glslang-", dir=downloads) as tmp:
        tmp = Path(tmp)
        with tarfile.open(archive) as tar:
            members = [m for m in tar.getmembers() if (m.isfile() or m.isdir()) and ".." not in Path(m.name).parts
                       and not m.name.startswith("/")]
            tar.extractall(tmp / "src", members=members)
        tree = next((tmp / "src").glob("glslang-*"))
        gen = tmp / "gen/glslang"
        gen.mkdir(parents=True)
        template = (tree / "build_info.h.tmpl").read_text()
        for key, value in [("@major@", major), ("@minor@", minor), ("@patch@", patch), ("@flavor@", "")]:
            template = template.replace(key, value)
        (gen / "build_info.h").write_text(template)
        # Same content as upstream gen_extension_headers.py produces.
        parts = ["#pragma once\n\n#ifndef _INTRINSIC_EXTENSION_HEADER_H_\n#define _INTRINSIC_EXTENSION_HEADER_H_\n\n"]
        names = []
        for glsl in sorted((tree / "glslang/ExtensionHeaders").glob("*.glsl")):
            name = glsl.name.split(".")[0]
            names.append(name)
            parts.append('std::string %s_GLSL = R"(\n%s\n)";\n\n' % (name, glsl.read_text()))
        parts.append('\nstd::string getIntrinsic(const char* const* shaders, int n) {\n\tstd::string shaderString = "";\n'
                     '\tfor (int i = 0; i < n; i++) {\n')
        for name in names:
            parts.append('\t\tif (strstr(shaders[i], "%s") != nullptr) {\n\t\t    shaderString.append(%s_GLSL);\n\t\t}\n'
                         % (name, name))
        parts.append("\t}\n\treturn shaderString;\n}\n\n#endif\n")
        (gen / "glsl_intrinsic_header.h").write_text("".join(parts))
        sources = sorted({path for pattern in GLSLANG_SOURCES for path in tree.glob(pattern)})
        objects = tmp / "obj"
        objects.mkdir()

        def compile_one(path):
            obj = objects / (str(path.relative_to(tree)).replace("/", "_") + ".o")
            run(["/usr/bin/clang++", "-std=c++17", "-O2", "-w", "-I", tree, "-I", tmp / "gen", "-I", tree / "glslang",
                 "-DENABLE_SPIRV=1", "-DENABLE_OPT=0", "-c", path, "-o", obj])
            return obj

        with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
            built = list(pool.map(compile_one, sources))
        binary.parent.mkdir(parents=True, exist_ok=True)
        run(["/usr/bin/clang++", "-o", binary, *built])
    print(binary)
    return binary


def glslang_binary():
    """Host glslangValidator: the pinned local build, else one on PATH, else None."""
    pinned = glslang_path()
    if pinned.is_file():
        return pinned
    found = shutil.which("glslangValidator")
    return Path(found) if found else None


def headers_dir():
    """Vulkan include directory for host compile checks, or None."""
    try:
        return verify(quiet=True) / "include"
    except (RuntimeError, OSError, ValueError):
        pass
    target = ROOT / lock()["vulkan_headers_dir"]
    return target if (target / "vulkan/vulkan_core.h").is_file() else None


# --- shaders ---------------------------------------------------------------

def shader_symbol(path):
    stem = path.name.replace(".glsl", "")            # batch.vert.glsl -> batch.vert
    return "draw_vk_spv_" + stem.replace(".", "_")


def shader_stage(path):
    return path.name.split(".")[-2]                  # vert / frag


def to_inc(symbol, words, source_sha):
    lines = ["/* SPDX-License-Identifier: GPL-3.0-or-later */",
             f"/* Generated by scripts/radv_build.py shaders from {symbol[12:].replace('_', '.')}.glsl",
             f"   (glslangValidator -V --target-env vulkan1.0). Source sha256 {source_sha}. Do not edit. */",
             f"static const uint32_t {symbol}[{len(words)}] = {{"]
    for i in range(0, len(words), 8):
        lines.append("    " + ", ".join(f"0x{w:08x}u" for w in words[i:i + 8]) + ",")
    lines.append("};")
    return "\n".join(lines) + "\n"


def compile_spirv(sources, platform=None):
    """Returns {path: spirv bytes}. Uses host glslangValidator or the image."""
    result = {}
    with tempfile.TemporaryDirectory(prefix="spv-") as tmp:
        tmpdir = Path(tmp)
        for path in sources:
            shutil.copy2(path, tmpdir / path.name)
        host = glslang_binary()
        if host is None:
            raise RuntimeError("Brak glslangValidator; uruchom scripts/radv_build.py glslang.")
        for path in sources:
            out = path.name.replace(".glsl", ".spv")
            run([host, "-V", "--target-env", "vulkan1.0", "-S", shader_stage(path), "-o", out, path.name],
                cwd=tmpdir, stdout=subprocess.DEVNULL)
            result[path] = (tmpdir / out).read_bytes()
    return result


def shaders(check=False, platform=None):
    sources = sorted(SHADER_DIR.glob("*.glsl"))
    if not sources:
        raise RuntimeError("Brak zrodel shaderow w src/shaders.")
    stale = []
    for path, spirv in compile_spirv(sources, platform).items():
        if len(spirv) % 4 or spirv[:4] != b"\x03\x02\x23\x07":
            raise RuntimeError(f"Niepoprawny SPIR-V z {path.name}")
        words = [int.from_bytes(spirv[i:i + 4], "little") for i in range(0, len(spirv), 4)]
        text = to_inc(shader_symbol(path), words, sha256(path))
        target = path.with_name(path.name.replace(".glsl", ".spv.inc"))
        if check:
            if not target.is_file() or target.read_text() != text:
                stale.append(target.name)
        else:
            target.write_text(text)
    if stale:
        raise RuntimeError(f"Nieaktualne tablice SPIR-V: {', '.join(stale)}")
    print("Tablice SPIR-V aktualne." if check else "Zapisano tablice SPIR-V.")


def lavapipe(platform=None):
    """Runs tests/draw_vk_lavapipe.c in the image against lavapipe. The sources
    go in as a tar stream on stdin (no bind mount, see build())."""
    import io
    import tarfile
    platform = docker_platform(platform)
    files = ["tests/draw_vk_lavapipe.c", "src/draw_vk.c", "src/draw_vk.h", "src/draw_list.c", "src/draw_list.h",
             "src/draw_cpu.c", "src/draw_cpu.h", "src/font_atlas.c", "src/font_atlas.h", "src/memory_budget.c",
             "src/memory_budget.h", "src/gpu_probe.c", "src/gpu_probe.h", "src/ui_theme.h", "src/diagnostics.h",
             "assets/font_data.h", *[str(p.relative_to(ROOT)) for p in sorted(SHADER_DIR.glob("*.spv.inc"))]]
    stream = io.BytesIO()
    with tarfile.open(fileobj=stream, mode="w") as tar:
        for name in files:
            tar.add(ROOT / name, arcname=name)
    script = ("set -e; mkdir -p /src && cd /src && tar -xf -; "
              "clang -std=c11 -D_GNU_SOURCE -O1 -g -Wall -Wextra -Werror -DPS5PCGL_GPU=1 "
              "-DDRAW_VK_TEST=1 -Isrc -o /tmp/lvp tests/draw_vk_lavapipe.c src/draw_vk.c src/draw_list.c "
              "src/draw_cpu.c src/font_atlas.c src/memory_budget.c src/gpu_probe.c -ldl -lm -lpthread; "
              "export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json; "
              "/tmp/lvp")
    subprocess.run(["docker", "run", "--rm", "-i", "--platform", platform, IMAGE, "bash", "-c", script],
                   input=stream.getvalue(), check=True)


VIEWS_SOURCES = ["tests/draw_vk_views_lavapipe.c", "src/ui_screens.c", "src/ui_forest.c", "src/cover_image.c", "src/performance.c", "src/ui_screens_system.c", "src/ui_widgets.c",
                 "src/ui_render.c", "src/app_shell.c", "src/navigation.c", "src/draw_list.c", "src/draw_cpu.c",
                 "src/draw_vk.c", "src/font_atlas.c", "src/ui_icons.c", "src/memory_budget.c", "src/library_search.c",
                 "src/library_sort.c", "src/game_details.c", "src/playtime_display.c", "src/i18n.c", "src/i18n_plural.c",
                 "src/qr_code.c"]   # 1.4.4: the report screen draws its QR (qr_generate_issue)


def lavapipe_views(platform=None, dump=None, negative=False, budget_mib=None):
    """Item 60 step 3: tests/draw_vk_views_lavapipe.c (every view of
    tests/ui_screens_harness.c, draw_vk on lavapipe vs the CPU raster) in the
    image. Returns (harness JSON, comparison JSON). dump: a local directory
    that receives the cpu/gpu/diff PPMs of views outside the tolerance.
    negative: control run, Vulkan frames without image sources (must fail).
    budget_mib: texture budget of draw_vk (small: LRU evictions between views)."""
    import io
    import tarfile
    platform = docker_platform(platform)
    names = sorted({str(p.relative_to(ROOT)) for pattern in ("src/*.c", "src/*.h", "src/shaders/*.spv.inc")
                    for p in ROOT.glob(pattern)})
    names += ["assets/font_data.h", "assets/forest_jpeg.h", "third_party/stb/stb_image.h", "tests/ui_screens_harness.c", "tests/draw_vk_views_lavapipe.c",
              "third_party/qrcodegen/qrcodegen.c", "third_party/qrcodegen/qrcodegen.h"]
    stream = io.BytesIO()
    with tarfile.open(fileobj=stream, mode="w") as tar:
        for name in names:
            tar.add(ROOT / name, arcname=name)
    script = ("set -e; mkdir -p /src /out && cd /src && tar -xf -; "
              "clang -std=c11 -D_GNU_SOURCE -O2 -g -Wall -Wextra -Werror -DPS5PCGL_GPU=1 "
              "-DDRAW_VK_TEST=1 -Isrc -Itests -o /tmp/lvpv " + " ".join(VIEWS_SOURCES) + " -ldl -lm -lpthread >&2; "
              "export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json; "
              + ("export LVP_NEGATIVE=1; " if negative else "")
              + (f"export LVP_TEXTURE_BUDGET={int(budget_mib)}; " if budget_mib else "")
              + "".join(f"export {k}={v}; " for k, v in os.environ.items()   # debugging: instances over one row
                        if k in ("LVP_TRACE", "LVP_TRACE_Y") and v.replace(".", "", 1).isdigit()) +
              "rc=0; /tmp/lvpv /out > /tmp/result.json || rc=$?; cat /tmp/result.json >&2; "
              + ("tar -cf - -C /out .; " if dump else "") + "exit $rc")
    done = subprocess.run(["docker", "run", "--rm", "-i", "--platform", platform, IMAGE, "bash", "-c", script],
                          input=stream.getvalue(), stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=1800)
    text = done.stderr.decode("utf-8", "replace")
    if dump and done.stdout:
        Path(dump).mkdir(parents=True, exist_ok=True)
        with tarfile.open(fileobj=io.BytesIO(done.stdout)) as tar:
            members = [m for m in tar.getmembers() if m.isfile() and ".." not in Path(m.name).parts and
                       not m.name.startswith("/") and m.name.endswith(".ppm")]
            tar.extractall(dump, members=members)
    lines = [line for line in text.splitlines() if line.startswith("{")]
    if len(lines) < 2:
        raise RuntimeError("lavapipe-views: brak wyniku\n" + text[-4000:])
    return json.loads(lines[-2]), json.loads(lines[-1])


def views_report(harness, result, limit=15):
    """Worst views first: name, max, mean, pixels over the tolerance, box."""
    names = [v["name"] for v in harness["views"]]
    rows = sorted(zip(names, result["views"]), key=lambda r: (max(r[1]["max"], r[1]["anim_max"]), r[1]["mean_x1000"]),
                  reverse=True)
    out = [f"{'widok':38} {'max':>4} {'srednia':>8} {'>16 px':>8} {'anim max':>8} {'anim sr.':>8}  obszar"]
    for name, v in rows[:limit]:
        out.append(f"{name:38} {v['max']:>4} {v['mean_x1000'] / 1000:>8.3f} {v['over']:>8} {v['anim_max']:>8} "
                   f"{v['anim_mean_x1000'] / 1000:>8.3f}  {v['box']}")
    return "\n".join(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("action", choices=["build", "verify", "lock", "headers", "glslang", "shaders", "lavapipe",
                                           "lavapipe-views"])
    parser.add_argument("--platform", help="linux/arm64 (domyslnie na Apple silicon) albo linux/amd64")
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--check", action="store_true", help="shaders: tylko porownaj")
    parser.add_argument("--dump", help="lavapipe-views: katalog na PPM (cpu/gpu/diff) widokow poza progiem")
    args = parser.parse_args()
    if not 1 <= args.jobs <= 32:
        parser.error("--jobs musi byc w zakresie 1–32")
    if args.action == "build":
        build(args.platform, args.jobs)
    elif args.action == "verify":
        verify()
    elif args.action == "lock":
        record_lock()
    elif args.action == "headers":
        fetch_headers()
    elif args.action == "glslang":
        build_glslang()
    elif args.action == "shaders":
        shaders(args.check, args.platform)
    elif args.action == "lavapipe-views":
        harness, result = lavapipe_views(args.platform, args.dump)
        print(views_report(harness, result))
        print(json.dumps({k: v for k, v in result.items() if k != "views"}))
        if not result["ok"]:
            sys.exit(1)
    else:
        lavapipe(args.platform)


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"Blad: {error}", file=sys.stderr)
        sys.exit(1)
