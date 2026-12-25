# Steam Online dependencies

[Polska wersja](../DEPENDENCIES.md)

The launcher uses its existing Steam CM, HTTPS, ZIP and PE modules. LLVM 18 builds `steam.exe` and `steam-ceg.exe` locally. The installer verifies the latest Windows package against the SHA-256 from Valve’s HTTPS manifest and checks both bundled helpers. The helpers use private client interfaces. A checksum verifies file content, while a client update also requires compatibility testing. See the [complete licence list](../../THIRD_PARTY.en.md).

The [helper sources and core tests](../../steam_online/host) adapt `tools/steam-host` and `tests/steam_host_core_test.cpp` from [Playden](https://github.com/leolobato/playden-ps5/tree/885008491202515f8c22ab4e5b3f8e2f7a8fa2ae) by Leonardo Lobato, GPL-3.0-or-later. Changes include bilingual messages, session expiry and the ready handshake. Persistent helper logging and the test login bypass were removed.

The notification channel and Wine 1307 adapt [prospero-win](https://github.com/leolobato/prospero-win/tree/e15fc3af1137f73b37e7a31295a000df5733fd24) from Playden, including Wine patches 1034 and 1059, [LGPL-2.1-or-later](../../steam_online/runtime/COPYING.LGPL). See fork patches 0164 and 0165. Distribute corresponding sources and notices with the binaries. The app package excludes Valve’s client.
