# Library comparison with the official Steam client — task 19

[Polska wersja](../STEAM_LIBRARY_COMPARISON.md)

We compare PS5Steam and the official Steam client signed in to **the same account** with
a private profile and private game details. We do not use the public profile list
or a Web API key. The user verifies the official view; the service and PS5
diagnostics confirm a fresh transfer and the counters.

## Comparison scope

- **AppID**: all owned active entitlements, including DLC, tools and demos.
- **Games**: only applications classified by Steam as Game.
- **Packages**: license sources; they are not a count of games or purchases.
- **Time**: total minutes returned for the signed-in owner. Hours
  in the official Steam client may be rounded. A missing field does not mean zero.

In the official view we turn off search and the filters limiting the list to installed
games and to a single platform. We separate other accounts/Steam Families, non-Steam games,
hidden entries and types other than games. These categories are possible causes of differences;
we do not accept them as the explanation of a specific difference without the user's observation.
Owned active free and time-limited licenses are included; expired and borrowed ones are not.

## Acceptance procedure

1. Re-pairing after the full sign-out from task 18, a new QR code and a matching account.
2. A fresh transfer of the private library to the PS5; recording counters by type,
   the number of packages and the available/zero/missing playtimes.
3. Establishing the official comparison view and its filters. Noting the number of
   games or explicitly describing the lack of a comparable counter.
4. Choosing five games from different parts of the PS5 list: at least three with an available
   playtime and, if present, a game without history and an entry from the end of the list.
   Verifying that the same games are present in the official Steam client and that playtimes match,
   taking rounding into account. Gaps stay explicitly marked.
5. Explaining every observed counter difference based on the actual
   scope and filters. An unresolved difference leaves the task open.
6. A repeated fetch, no data regression and a correct application exit.

## Evidence and limitations

The report stores counters, the filter scope and the comparison result, without SteamID,
secrets, private library titles and individual playtime values. Sample
games may be labelled A–E. Accepting the sample is not a declaration that all
records are equal, nor that PC games are compatible with the PS5. We do not change the classification or
playtime values to make the result match a counter with a different scope.

[Source and classification](STEAM_CATALOG.md), [playtime](STEAM_PLAYTIME.md),
progress. Hardware acceptance and explanation of the 51/49 counter.
