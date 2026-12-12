# Code navigation (clangd / LSP)

Polish version: [../CODE_NAVIGATION.md](../CODE_NAVIGATION.md).

The C code (`src/`, `console/`, `tests/*.c`) has a compilation database `compile_commands.json` at the repository root,
so clangd (in an editor or the agent's LSP tool) sees macros, header paths and the PS5 target exactly like the real build.

## Generating

```sh
python3 scripts/compile_db.py            # writes compile_commands.json (generated file, in .gitignore)
python3 scripts/compile_db.py --check    # exit 1 when the file is missing or stale
```

Regenerate after adding/removing a `.c` file, changing flags in `scripts/native_app.py` or in tests (`-D…`), after
`make setup` (another SDK) or a change of RADV artefacts. Output is deterministic (sorted, no timestamps).

Contents:

| Files | Flags | Source of the flags |
| --- | --- | --- |
| `src/*.c` | `-target x86_64-sie-ps5`, payload SDK `-isysroot`, `-DPS5PCGL_NATIVE_APP=1`, mbedTLS, libmspack (`-idirafter`), GPU flavour (`-DPS5PCGL_GPU=1`, `-DVK_NO_PROTOTYPES`, RADV headers) | `native_app.py build` |
| `console/*.c` | as above (no GPU) + the work directory holding generated headers (`build/native/…`, `build/performance`) | `native_app.py`, `steam_probe.py`, `performance.py` |
| `tests/*.c` | host `/usr/bin/clang`, `-I src -I tests`, parsers from `third_party/prospero-win-parsers`, `ps5-forwarder-format`; `-D…` collected from the `tests/test_*.py` that mention the file | test harnesses |

SDK, mbedTLS and RADV paths come from `toolchain.lock.json`, `network-deps.lock.json` and `third_party/radv/UPSTREAM.json`;
missing optional directories are skipped. The compiler in the database is `clang` from `llvm@18` (lock), falling back to
`/usr/bin/clang`; clangd uses its own parser anyway (Apple clangd 21 at `/usr/bin/clangd` works unchanged).

`.clangd` turns off unused/missing include diagnostics (noise with the compact style) and background indexing of
`console/{install,repair,update,reregister}_screen.c` (their headers embedding the app files are about 120 MB).

## Checking

```sh
clangd --check=src/game_launch.c --check-locations=false   # "All checks completed, 0 errors"
```

State on 2026-11-16: all 136 `src/*.c` files and all `tests/*.c` — 0 errors; `console/*.c` — 0 errors except
`reregister_screen.c` while `build/native/reregister/reregister_data.h` comes from an older build (no `rereg_pic`; goes
away after a `native_app.py` re-register build). Without `--check-locations=false` clangd also counts failed refactoring
self-tests (`tweak: SwapBinaryOperands ==> FAIL`) as "errors" — those are not code errors.

## Agents: LSP instead of grep

Claude Code's `LSP` tool needs a server for `.c`. It is provided by the `clangd-lsp` plugin from the
`claude-plugins-official` marketplace (installed by the user: `/plugin` → `clangd-lsp`, then restart the session; it runs
`clangd` from `PATH`, here `/usr/bin/clangd`). Without the plugin the tool answers "No LSP server available for file type: .c".

Once the server runs:

- symbol definition: `goToDefinition` (file, line, column of a use) instead of `grep -n name src/*.c`;
- all uses: `findReferences` — real references only (no comments or look-alike names), across files once the background
  index is built (`.cache/clangd/`, in `.gitignore`);
- `documentSymbol` — function list of a big module (e.g. `network_client.c`) without reading the whole file;
- `incomingCalls`/`outgoingCalls` — who calls a function / what it calls;
- `hover` — type and signature.

Grep stays for strings, i18n keys, comments and files outside the database (Python, `.lang`, documentation).

Verified on 2026-11-16 directly over the LSP protocol against `/usr/bin/clangd` (same database): definition of
`prefix_registries` from the call in `src/game_launch.c:1334` → `game_launch.c:1666`; references → lines 147, 1334, 1666,
1879, 2008, 2103 (declaration, definition, 4 calls).

Test: `tests/test_compile_db.py` (covers every `src/*.c`, `console/*.c`, `tests/*.c`, valid entries, flags as in the
build, determinism and `--check`, `clangd --check` of a small file — skipped without clangd or the SDK).
