#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The checks prospero-win's tools/build_wine_ps5.sh makes of each PRX it links
(its report.json "prx" entries), for one module linked outside that script:
unresolved symbols left by the stub link, data imports (they fault between
application PRXs), imports only libkernel_sys or the WebKit libraries export
(a title does not get them: the call jumps to 0) and raw syscall instructions
(fatal in a title). Runs in docker/runtime/Dockerfile.wineps5."""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

SYSCALL_ALLOWED = {"__wine_syscall_dispatcher", "__wine_unix_call_dispatcher"}


def tool(sdk: Path, name: str) -> str:
    return shutil.which(f"{name}-18") or shutil.which(name) or str(sdk / "bin" / name)


def run(*command: str) -> str:
    return subprocess.run(command, capture_output=True, text=True).stdout


def exports(sdk: Path, path: Path) -> set[str]:
    listing = run(str(sdk / "bin/llvm-nm"), "-D", "--defined-only", str(path))
    return {line.split()[-1].split("@")[0] for line in listing.splitlines() if line.split()}


def dyn_symbols(sdk: Path, shared: Path) -> list[list[str]]:
    return [line.split() for line in run(tool(sdk, "llvm-readelf"), "--dyn-syms", "-W", str(shared)).splitlines()]


def raw_syscalls(listing: str) -> list[str]:
    function, found = None, set()
    for line in listing.splitlines():
        match = re.match(r"[0-9a-f]+ <(.+)>:$", line)
        if match:
            function = match.group(1)
        elif re.search(r"\tsyscall\b", line) and function not in SYSCALL_ALLOWED:
            found.add(function)
    return sorted(found)


def report(sdk: Path, prx: Path, shared: Path, link_log: Path, ntdll: Path) -> dict:
    text = link_log.read_text(errors="replace") if link_log.is_file() else ""
    entry = {"built": prx.is_file(), "unresolved": sorted(set(re.findall(r"undefined symbol: (\S+)", text))),
             "errors": sorted(set(re.findall(r"error: (.+)", text)))}
    lib = sdk / "target/lib"
    if shared.is_file():
        entry["needed"] = re.findall(r"Shared library: \[([^\]]+)\]", run(tool(sdk, "llvm-readelf"), "-d", str(shared)))
        symbols = dyn_symbols(sdk, shared)
        entry["data_imports"] = sorted({f[7] for f in symbols if len(f) >= 8 and f[3] == "OBJECT" and f[6] == "UND"})
        imports = {f[7].split("@")[0] for f in symbols if len(f) >= 8 and f[6] == "UND"}
        entry["imports"] = len(imports)
        entry["wine_exports"] = sorted({f[7].split("@")[0] for f in symbols if len(f) >= 8 and f[6] != "UND"
                                        and f[7].startswith("__wine_unix_call")})
        ntdll_exports = exports(sdk, ntdll)
        # A data import from the system libc (__stderrp, as ntdll and opengl32 have)
        # binds; one from another application PRX faults (measured, FW 12.02).
        entry["module_data_imports"] = sorted(set(entry["data_imports"]) & ntdll_exports)
        provided = exports(sdk, lib / "libkernel.so") | exports(sdk, lib / "libSceLibcInternal.so") | ntdll_exports
        entry["title_unbound"] = sorted((imports & exports(sdk, lib / "libkernel_sys.so")) - provided)
        webkit = exports(sdk, lib / "libkernel_web.so") | exports(sdk, lib / "libScePosixForWebKit.so")
        entry["webkit_unbound"] = sorted((imports & webkit) - provided)
        entry["raw_syscalls"] = raw_syscalls(run(tool(sdk, "llvm-objdump"), "-d", "--no-show-raw-insn", str(shared)))
    if prx.is_file():
        data = prx.read_bytes()
        entry.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
    entry["ok"] = bool(entry["built"] and not entry["unresolved"] and not entry["errors"]
                       and not entry.get("module_data_imports") and not entry.get("title_unbound")
                       and not entry.get("webkit_unbound") and not entry.get("raw_syscalls")
                       and set(entry.get("wine_exports", [])) == {"__wine_unix_call_funcs", "__wine_unix_call_wow64_funcs"})
    return entry


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("sdk", "prx", "shared", "link-log", "ntdll", "out"):
        parser.add_argument(f"--{name}", type=Path, required=True)
    args = parser.parse_args(argv)
    entry = report(args.sdk, args.prx, args.shared, args.link_log, args.ntdll)
    args.out.write_text(json.dumps(entry, indent=2) + "\n")
    print(f"{args.prx.name}: built={entry['built']} ok={entry['ok']} "
          f"unresolved={','.join(entry['unresolved']) or 'none'} "
          f"data_imports={','.join(entry.get('data_imports', [])) or 'none'} "
          f"title_unbound={','.join(entry.get('title_unbound', [])) or 'none'} "
          f"webkit_unbound={','.join(entry.get('webkit_unbound', [])) or 'none'} "
          f"raw_syscalls={','.join(entry.get('raw_syscalls', [])) or 'none'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
