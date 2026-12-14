# Game updates and download servers

[Polska wersja](../GAME_UPDATES.md)

## Game updates

Open **Downloads → Updates**. The list shows installed Steam, Epic Games and GOG games with an available update. Each row gives the provider, the estimated download size and the change in game file size after the update. **—** means an estimate is unavailable. The disk change refers to game files. The installation may require more free space while it runs.

Press ✕ to select games and choose **Update selected**, or choose **Update all**. The updates appear in the **Downloads** queue. When it fills up, the remaining updates are added as slots become available.

The launcher schedules a background check after an account connects. It stores a timestamp per provider and checks automatically at most once every six hours. A stored time in the future (wrong console clock) counts as expired. **Check now** also works within that interval and checks a game again even while its check is running. **Cancel check** stops the scan and clears queued checks. Results already found remain available. Each account works independently.

## Size estimates

| Provider | Data to download |
| --- | --- |
| Steam | Chunks identified by the installer plan after comparing depot manifests and accounting for chunks that can be reused. |
| Epic Games | Compressed chunks that the package plan needs to write new or changed files. |
| GOG | Compressed chunks from the game and dependency manifests needed by the same package planner. |

The download worker performs one network check at a time. Automatic checks wait until no queued job is runnable. **Check now** and **Test servers** get one turn between two queue jobs; while a download runs, the screen shows that they wait for it to finish. For Steam, the estimate requests depot keys as the update job does: a DLC depot whose key Steam refuses is skipped and remembered for that build, so the job does not ask for it again. Estimates can change if a newer manifest is published or the installer finds damage that needs repair. Disk change is shown for single-layer installations when both sizes are known.

## Download servers

Open the **Accounts** screen and the **Download servers** row under the provider's account (since 1.4.3; earlier Settings → Download servers); the screen shows that provider, ← → switches the provider, then select **Automatic (fastest)** or a specific hostname. The launcher saves the choice individually for each provider. Automatic is the default.

**Test servers** downloads a sample from the available servers and shows speeds in MB/s. The test can use an installed game or a game from the provider's library. A current installed Steam or Epic Games game needs no manifest download. Without one, the test downloads the manifest of the smallest depot or package, at most 8 MiB. Steam supplies hosts through its content server directory. Epic Games supplies hosts in the game's download information, and GOG supplies them through secure links. **—** means the server did not deliver a sample within the limits or no sample was available for that hostname.

Automatic mode measures up to four candidates when choosing a server. Each sample has a 2 MiB limit and a single 1.2-second deadline covering connection and download. The speed is computed from the bytes received by the deadline: a sample cut off after at least 64 KiB still gives a result, so a slow link does not mark every server as unavailable. A manual test has 12 seconds for samples after fetching the information required for the first measurement. A stored result is valid for up to six hours. A failure invalidates the remembered winner. If a manually selected server fails, the download tries the other servers in an order that takes the automatic result into account. The Steam test downloads the manifest's largest chunk (with an installed game, from the depot holding the largest chunk; without one, the first manifest with a chunk of at least 64 KiB, else the one with the largest; the search without an installed game has one 20-second budget for the manifests and their retries, after which the best chunk found is measured, and only that chunk's data is kept between manifests), not chunk 0: the first chunk of the first file is often a few hundred bytes and measured the latency instead of the link (1.4.3: "0.00 MB/s" for every Steam server). A sample with a small response repeats the same request on the same connection (keep-alive), at most 8 times or up to 256 KiB; a repeat that does not deliver 64 KiB of its own by the deadline does not change the result of the complete responses before it. Only HTTPS hosts are listed. The launcher remembers up to 60 hosts per provider; a new host replaces the one the provider has not offered for the longest time (except the manual choice and the measured winner). Check and measurement state is saved in versioned files with a checksum; a damaged or newer file is ignored, and a failed save is retried.

[Verification](GAME_UPDATES_VERIFICATION.md)
