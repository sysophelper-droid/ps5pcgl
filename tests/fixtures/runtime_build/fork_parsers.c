/* SPDX-License-Identifier: GPL-3.0-or-later */
/* tests/test_runtime_build.py: the prospero-win v0.2.0 parsers with our fork
 * patches applied (third_party/prospero-win/patches) accept what PS5Steam's
 * runtime generator emits for a runtime with the return, exit, stick_keys
 * and library128 capabilities, and the unpatched parsers refuse the keys. */
#include "pw_wine_launch.h"
#include "pw_game_profile.h"
#include "pw_profile_catalog.h"
#include <stdio.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("{\"ok\":0,\"line\":%d}\n", __LINE__); return 1; } } while (0)

static const char profile[] =
    "[application]\nid = steam-220\nname = Half-Life 2\nexecutable = Z:\\data\\ps5steam\\games\\steam-220\\hl2.exe\n"
    "working_directory = Z:\\data\\ps5steam\\games\\steam-220\nprefix = steam-220\nruntime = wine-wow64\n"
    "architecture = pe32\ngraphics = dxvk\n\n[input]\nmode = keyboard\nmouse = right_stick\n"
    "left_stick_up = w\nleft_stick_down = s\nleft_stick_left = a\nleft_stick_right = d\ncross = space\n";

int main(void)
{
    static const PwWineApp apps[] = { { "steam-220", "Half-Life 2", "", "Z:\\data\\ps5steam\\games\\steam-220\\hl2.exe" } };
    char *argv[] = { "profile=steam-220", "session=0f8fad5b-d9cb-469f-a165-70867728950e", "return=PPSA99587" };
    char *tile[] = { "profile=steam-220", "exit=1" };
    PwWineLaunch launch;
    static PwGameProfile game;
    static PwProfileCatalog catalog;
    static char lst[129 * 24 + 1];

    CHECK(!pw_wine_launch_parse(3, argv, apps, 1, &launch) && launch.mode == PW_WINE_LAUNCH_GAME);
#ifdef PS5PCGL_FORK
    CHECK(!strcmp(launch.return_title, "PPSA99587") && !strcmp(launch.session, "0f8fad5b-d9cb-469f-a165-70867728950e"));
    CHECK(!pw_wine_launch_parse(2, tile, apps, 1, &launch) && launch.exit_after && !launch.return_title[0]);
    {
        char storage[192], *words[PW_WINE_LAUNCH_RETURN_ARGS];
        CHECK(!pw_wine_launch_parse(3, argv, apps, 1, &launch));
        CHECK(pw_wine_launch_return_argv(&launch, "wine-exit", storage, sizeof(storage), words,
                                         PW_WINE_LAUNCH_RETURN_ARGS) == 4);
        CHECK(!strcmp(words[0], "from=prospero-win") && !strcmp(words[2], "exit=unknown"));
    }
#else
    (void)tile;
#endif
    int stick = pw_game_profile_parse((const uint8_t *)profile, sizeof(profile) - 1, &game);
    lst[0] = 0;
    for (unsigned i = 0; i < 129; i++) {
        char line[24];
        snprintf(line, sizeof(line), "steam-%u.profile\n", 1000u + i);
        strcat(lst, line);
    }
    size_t at128 = 0;
    for (unsigned n = 0; n < 128; n++) at128 = (size_t)(strchr(lst + at128, '\n') - lst) + 1;
    int list128 = pw_profile_catalog_parse((const uint8_t *)lst, at128, &catalog);
    int list129 = pw_profile_catalog_parse((const uint8_t *)lst, strlen(lst), &catalog);
    printf("{\"ok\":1,\"stick_profile\":%d,\"list128\":%d,\"list129\":%d,\"max\":%d}\n", stick == PW_OK,
           list128 == PW_OK, list129 == PW_OK, (int)PW_PROFILE_CATALOG_MAX);
    return 0;
}
