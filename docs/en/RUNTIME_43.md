# Runtime `0.2.0-ps5pcgl.43` — flexible memory and USB notifications

[Polska wersja](../RUNTIME_43.md)

**Local build, unreleased.** [BeamNG.drive #8](GAME_COMPATIBILITY.md) can still hang the console.
The [previous trial](RUNTIME_42.md) confirmed menu and controller input. Driving remains unverified.

## Where the memory went

Flexible memory ran out after about 126 s. Two samples 22.15 s apart showed a 44 MiB increase in a single group
of anonymous mappings. A previous run without renderers had a similar decline. Instrumenting the Wine server
separated directory reads from comparing snapshots and queuing notifications.

One scan of 16,847 USB entries allocated 82,022 blocks and freed 52,764. That left 29,258 additional allocations,
about 2.45 MiB of live data and 4 MiB of new heap mappings. The scan ran roughly every 2 s.
The next trial observed different file identities for 14,630 otherwise unchanged entries.
The previous code reported removal and addition for each such pair. Unread notifications stayed queued.

## Changes

- **0134 / Wine 1293** detects renumbering within a USB listing when it affects at least 32 entries
  and more than half of those matching by path, mode, size and modification time. That comparison uses
  names, type and metadata. It avoids pairing different names by unstable identifiers. A replacement with
  identical metadata can then go undetected. Notification storage is limited to 256 KiB per watch.
  On overflow the server discards the entire batch and asks the client to enumerate the directory again
  via the existing short-buffer path.
- **0135 / Wine 1294** splits subsequent scans of USB listings with at least 4096 entries in the `PW_CEF_BUDGET=1` profile.
  Each batch yields after at most 128 steps or about 2 ms and resumes after 10 ms. Only one scan can
  retain a single directory stream at a time. Comparison starts only after completing a listing.
  Closing a watch, changing its base or encountering an error releases pending resources.
  The initial scan, sorting, final comparison and individual system calls have no such time limit.

## PS5 observations

Tests used app 1.4.8 `344f287038f6` with the .42 host and a locally replaced `wineserver.prx`
and matching manifest. These measurements did not use the full .43 package.

| Variant | Result |
| --- | --- |
| Instrumented baseline | 218 MiB left at 49 s. Closing from the overlay returned to the launcher. |
| Wine 1293 | 56 samples between 65 and 343 s showed 281–282 MiB free. Empty queue at scans 1, 16 and 60. Zero mapping failures. The player reported a frozen picture, an unresponsive PS button and intermittent music. After restart the recovered log showed that the presentation counter had continued rising. |
| Wine 1293 and 1294 | Last remote sample showed 289 MiB. The player reported loss of controller input and picture, then no HDMI signal after changing monitor inputs. Both network services stopped replying. The cause remains open. |

## Verification

The 134 fork patches applied in both build orders. The test run covered 272 cases, with three skipped and no failures.
Tests replayed 100 comparisons of 16,847 entries with 14,630 changed identifiers, exercised replacement, rename,
modification and queue overflow, and checked a sliced scan on a temporary filesystem including interruption and retry.
The repeated two-second music interruptions matched the old scan interval. We did not confirm a common cause.

## Local package

Test app 1.4.8 `8b21156f43a2` pins .43. The PS5 trials used the earlier app and the individual server modules above.

Incremental build in a copy of the .42 Wine tree. Recompiled `server/change.o` and relinked the server.
Reapplying both patches yielded identical server bytes. The other 157 Wine modules matched the .42 pins.
Both host variants, the template and archives were each built once.

| File | Size (B) | SHA-256 |
| --- | --- | --- |
| `eboot.bin (052acd96bec7)` | 367951 | `eea19ecf47eb1a0f90b11c2bf96ebb47afe577705fb471d2cee4fff9e3514749` |
| `pw.bin` | 369071 | `a9c8a1146026c7f22327ede247d0ab08be65dc660f72aa251d2fe18130bc4ea9` |
| `wineserver.prx` | 802971 | `7980040e42d5a7214c8e16d130b671ed6c351cab9d3bf896fc5797296201ceb9` |
| `ps5pcgl-runtime.json (in-title)` | 505550 | `df3592531d29a5a871bb60e22d6f58e1207e4921b0086cc5e125791233326990` |
| `package.json` | 21304 | `ac479e87be40fb515ffb0c7802ab4b3b8b3c3c5217d47be3d2b45e4bbfed1217` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.43.zip (in-title)` | 374559383 | `c2364934318b83fc5cdbe52a670199dc3d02e95e7a6ce7e6296fb32d4ad00043` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.43.zip (release)` | 374367415 | `a7994b5aa0f956ebf4e7101934b2ca0fd30a569630ea765ccc5ff226a637edbd` |
| `ps5pcgl-template-0.2.0-ps5pcgl.43.zip` | 150526684 | `83dfe46a73524a27f148933ebafa88b6bb1d75697391d77997a876687261682d` |
| `UPSTREAM-0.2.0-ps5pcgl.43.json` | 322517 | `ab645ee47c8907b0516b4d54afe3bad1dac6862efdf1272bf652e1b46a352d9e` |

## Rollback

Close the game and launcher, restore the original .42 runtime with digest verification and use its matching
app build `344f287038f6`. The unmodified .42 version exposes the game to memory exhaustion again.

```sh
lock=.toolchain/runtime/package/0.2.0-ps5pcgl.42-in-title/UPSTREAM-0.2.0-ps5pcgl.42.json
/usr/bin/python3 scripts/runtime_deploy.py --host "$PS5_HOST" --in-title --dry-run --recheck --lock "$lock"
/usr/bin/python3 scripts/runtime_deploy.py --host "$PS5_HOST" --in-title --recheck --lock "$lock"
```
