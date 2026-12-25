# Steam Online in PS5 PC Game Launcher 1.5.0

[Polska wersja](../STEAM_ONLINE.md)

**Experimental feature.** Every game starts offline by default. Enabling online play gives the game and its mods access to your Steam session. Use only files you trust. Anti-cheat systems may block play or ban the account. Start with a private session without anti-cheat. Back up the game’s save files separately.

## First launch

1. Sign in to Steam and install a game. Open **Steam Online (experimental)** in the game details. The option requires a runtime that supports child processes and the Steam helper, planned for [version .45](RUNTIME_45.md).
2. Change **Steam features** and read the risk prompt. The default answer declines. If asked to sign in again, sign out and scan a new QR code. An older session may lack the login name.
3. The launcher restores original files and checks whether the game needs CEG. You can cancel the check. On the first Online launch it downloads the latest Windows client package listed by Valve and checks its contents and compatibility. The game waits for the client to confirm readiness. Both the game directory and its Windows environment must be writable.
4. To return to emulation, choose **Offline emulation**. Saves stay in the same Windows environment. Offline achievements do not transfer to Steam. If Steam Cloud reports a conflict, check the dates and sizes of both copies before choosing.

If the check covers only part of the game, the launcher keeps every confirmed CEG match. With no matches it displays a hint and starts in standard Online mode. A partial check cannot rule out CEG. A read error or cancellation stops the launch.

CEG uses all five environment entries. Custom profile entries are skipped for that launch only.

## Valve client updates

**Settings → Application** shows the installed version. **Check for a new Valve client at startup** is on by default. It checks only an installed client, in the background, and skips tile launches and returns from games. A failed background check stays quiet. Turning it off leaves the installed version in place. **Check the Valve client now** works independently and includes versions you skipped.

The window shows both versions and the download size. **Install** downloads the update. You can cancel until the final switch. **Later** closes the window. **Skip this version** suppresses automatic reminders for that release. Starting a game uses the installed client without updating it. If Steam refuses sign-in, use the check on the results screen. An older client is one possible cause.

The window warns you when a version has not yet been tried with this app. Keep room for the archive and both clients. The backup typically takes about 150 MB. The launcher keeps it until both previously supported modes have worked, or until three successful starts, whichever comes first.

If the client cannot load or fails its compatibility check, the launcher restores the previous version. Recovery also starts after two interrupted starts or three consecutive failures to open a session in the same mode before sign-in. Connection and sign-in errors do not count. A version that failed to start won’t be suggested at startup again with the same app and helpers. A manual check lets you retry it with a reminder of the failure. After a rollback, start each game with a saved PS5 tile sign-in once from the library.

If no previous version is available, or if the installed client supports only one of standard Online and CEG, you can choose the previously verified version **1792618285** if Valve still provides it. A launcher or helper update checks the missing mode again on the next Online launch.

If files are missing or damaged, choose **Repair** in the prompt or use **Settings → Application → Check the Valve client now**. The launcher refreshes its own helpers locally. Repair downloads a clean copy of the installed client. If Valve has removed that package, the launcher checks for the latest version and asks again before downloading it. You can cancel before the switch.

## Signing in from PS5 Home

By default the launcher hands over the session for one launch. If the game opens a separate launcher, you can allow one more handoff to the next process.

**Keep for PS5 Home** leaves a plaintext token in this game’s Windows environment. A game, mod or anyone with access to console files could read it. Avoid copying or sharing the whole prefix. The tile itself contains no token. After changing options, updating the client or letting a session expire, start from the library again.

Turn off saved sign-in before handing over the console. Signing out or switching accounts removes saved sessions and turns off saved sign-in for all accounts. Uninstalling a game, purging its data or resetting its Windows environment turns off saved sign-in for that game on every account. If cleanup fails, check free space and file access, then restart the app. Online launches remain blocked until cleanup succeeds.

Signing out of this launcher removes its local sign-in. It does not revoke the token at Steam. If someone may have copied it, open **Account Details → Manage Steam Guard → Authorized Devices** in Steam and choose **Sign out everywhere**. You will need to sign in again on your devices. See [Steam’s account security guidance](https://help.steampowered.com/en/faqs/view/6639-EB3C-EC79-FF60) ([Polish version](https://help.steampowered.com/pl/faqs/view/6639-EB3C-EC79-FF60)).

## Friends and invitations

Set visibility before opening the friends list. Invisible mode still uses the network. Refresh the list after signing in. Select a friend to join their lobby in the same game, or select up to 16 people to invite. Repeat to clear a selection. Return to game details and launch. Invitations go out once you enter a lobby.

With **Ask**, press L3 and R3 together after the prompt appears. Support depends on the game. There is no Steam overlay. Games that require CEG use a separate helper and need debug register support. The CEG helper lacks invites, visibility controls and its own achievement notifications.

## Steam Workshop

Manage subscriptions in Steam. Once the Windows environment exists, open the Workshop list and sync. Wait for the summary or cancel. If the list is incomplete, refresh it before removing files.

- Disabling an item removes its local copy and skips future downloads. Enable it and sync to get it back.
- Removing just the local copy allows the next sync to download it again. Both actions leave the Steam subscription intact.
- If you edited the mod configuration by hand, keep a copy and review the differences. The launcher protects manual edits. Sync between sessions after installation finishes.
