#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generates compile_commands.json (repo root) for clangd / the LSP tool.

The flags mirror the real builds without running them:
  * src/*.c      -> scripts/native_app.py build (default GPU/RADV flavour, x86_64-sie-ps5 + payload SDK sysroot),
  * console/*.c  -> prospero-clang payloads (scripts/native_app.py, steam_probe.py, performance.py),
  * tests/*.c    -> host /usr/bin/clang harnesses from tests/test_*.py (generic flags; per-test -D are not known).
Paths come from toolchain.lock.json, network-deps.lock.json and third_party/radv/UPSTREAM.json; missing optional
include directories (RADV, mbedTLS) are skipped. Output is deterministic (sorted, no timestamps). Docs: docs/CODE_NAVIGATION.md.

  python3 scripts/compile_db.py            # writes compile_commands.json
  python3 scripts/compile_db.py --check    # exit 1 when the file is missing or stale
  python3 scripts/compile_db.py -o PATH    # alternative output path
"""
import argparse, json, re, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUTPUT = ROOT / "compile_commands.json"
LLVM18_CLANG = Path("/opt/homebrew/opt/llvm@18/bin/clang")   # toolchain.lock.json llvm_formula (ps5.llvm_path without brew)
HOST_CLANG = "/usr/bin/clang"


def _lock(path):
    try: return json.loads((ROOT / path).read_text())
    except (OSError, ValueError): return {}


def paths(root=ROOT):
    tools = root / ".toolchain"
    sdk = tools / _lock("toolchain.lock.json").get("sdk_version", "v0.44") / "ps5-payload-sdk"
    tls = tools / ("mbedtls-" + _lock("network-deps.lock.json").get("mbedtls", {}).get("version", "3.6.7"))
    radv_dir = _lock("third_party/radv/UPSTREAM.json").get("artifacts_dir")
    radv = root / radv_dir if radv_dir else None
    return sdk, tls, radv


def ps5_flags(sdk):
    # prospero-clang wrapper + native_app.py build flags (without -O/-Werror: diagnostics only).
    return ["-target", "x86_64-sie-ps5", "-fvisibility-nodllstorageclass=default", "-isysroot", str(sdk),
            "-isystem", str(sdk / "target/include"), "-fno-stack-protector", "-fno-plt", "-femulated-tls"]


# console payloads include headers generated into their own work directories (scripts/native_app.py, performance.py).
CONSOLE_WORK = {"install_screen.c": "build/native", "repair_screen.c": "build/native/repair",
                "update_screen.c": "build/native/update", "reregister_screen.c": "build/native/reregister",
                "presence_payload.c": "build/native/presence", "performance_payload.c": "build/performance"}
DEFINE = re.compile(r"""['"](-D[A-Za-z_][A-Za-z0-9_]*(?:=[^'"\s]*)?)['"]""")
HARNESS = re.compile(r"\b(\w+)\.c\b")


def harness_defines(root=ROOT):
    """-D flags of every tests/test_*.py, attached to the tests/*.c files that test mentions (best effort)."""
    out = {}
    for test in sorted((root / "tests").glob("test_*.py")):
        if test.name == "test_compile_db.py": continue   # names flags/harnesses as assertions, not as a build
        text = test.read_text(errors="replace")
        defines = sorted(d for d in set(DEFINE.findall(text)) if "\\" not in d and not d.endswith("=")
                         and not d.startswith("-DMBEDTLS_CONFIG_FILE"))
        if not defines: continue
        for name in sorted(set(HARNESS.findall(text))):
            if (root / "tests" / (name + ".c")).is_file(): out.setdefault(name + ".c", set()).update(defines)
    return {k: sorted(v) for k, v in out.items()}


def commands(root=ROOT, compiler=None):
    sdk, tls, radv = paths(root)
    cc = compiler or (str(LLVM18_CLANG) if LLVM18_CLANG.is_file() else HOST_CLANG)
    tls_flags = (["-I", str(tls / "include")] if (tls / "include").is_dir() else []) + ['-DMBEDTLS_CONFIG_FILE="tls_config.h"']
    common = ["-I", str(root / "build"), "-I", str(root / "src"), *tls_flags]
    app = [cc, "-std=c11", *ps5_flags(sdk), "-Wall", "-Wextra", "-DPS5PCGL_NATIVE_APP=1", *common,
           "-idirafter", str(root / "third_party/libmspack/mspack")]
    if radv and (radv / "include").is_dir():   # GPU is the default native build since item 60
        app += ["-fdenormal-fp-math=ieee", "-DPS5PCGL_GPU=1", "-DVK_NO_PROTOTYPES", "-isystem", str(radv / "include")]
    console = [cc, "-std=c11", *ps5_flags(sdk), "-Wall", "-Wextra", "-DPS5PCGL_NATIVE_APP=1", *common]
    host = [HOST_CLANG, "-std=c11", "-Wall", "-Wextra", "-pthread", *common, "-I", str(root / "tests")]
    for extra in ["third_party/libmspack/mspack", "third_party/prospero-win-parsers/src",   # pinned runtime parsers
                  "third_party/prospero-win-parsers/include", "third_party/ps5-forwarder-format/include"]:
        host += ["-idirafter", str(root / extra)]
    if radv and (radv / "include").is_dir(): host += ["-isystem", str(radv / "include")]
    extras = {"console": {k: ["-I", str(root / v)] for k, v in CONSOLE_WORK.items()}, "tests": harness_defines(root)}
    extras["console"]["reregister_screen.c"] += ["-DREREGISTER_MODE=2"]   # native_app.py REREGISTER_MODES["full"]
    out = []
    app += ["-I", str(root / "steam_online"), "-DPS5PCGL_STEAM_ONLINE=1"]
    for folder, flags in [("src", app), ("steam_online", app), ("steam_online/host/core", app), ("console", console), ("tests", host)]:
        for source in sorted((root / folder).glob("*.c")):
            rel = source.relative_to(root).as_posix()
            extra = extras.get(folder, {}).get(source.name, [])
            out.append({"directory": str(root), "file": str(source),
                        "arguments": [*flags, *extra, "-c", rel, "-o", "/dev/null"]})
    return out


def render(entries):
    return json.dumps(entries, indent=1, ensure_ascii=False) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("-o", "--output", type=Path, default=OUTPUT)
    parser.add_argument("--check", action="store_true", help="fail when the output is missing or stale")
    args = parser.parse_args(argv)
    text = render(commands())
    if args.check:
        current = args.output.read_text() if args.output.is_file() else None
        if current != text:
            print(f"{args.output} jest nieaktualny / is stale: python3 scripts/compile_db.py", file=sys.stderr)
            return 1
        return 0
    args.output.write_text(text)
    print(f"{args.output}: {text.count(chr(10) + ' {')} wpisow / entries")
    return 0


if __name__ == "__main__":
    sys.exit(main())
