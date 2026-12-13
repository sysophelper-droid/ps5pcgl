/* SPDX-License-Identifier: GPL-3.0-or-later
 * Author: sysophelper <sysophelper@gmail.com>
 * Console API stubs follow ps5-forwarder-format tests/launcher_stubs.c (GPL-3.0-or-later).
 */
#define main launcher_main
#include "launcher/launcher.c"
#undef main
#include <assert.h>

static const int32_t foreground_user = 0x17bff889;
static uint32_t codes[3];
static int calls;

int sceUserServiceInitialize(void *params)
{
    assert(params == NULL);
    return 0;
}

int sceUserServiceGetForegroundUser(int32_t *user)
{
    *user = foreground_user;
    return 0;
}

int sceSystemServiceLaunchApp(const char *title, char *const argv[], struct launch_param *param)
{
    static const unsigned char zero[24];
    assert(calls < 3);
    assert(strcmp(title, "PPSA99587") == 0);
    assert(strcmp(argv[0], "--launch") == 0 && strcmp(argv[1], "steam:220") == 0 && argv[2] == NULL);
    assert(sizeof(*param) == 32 && param->size == (calls ? sizeof(*param) : 0));
    if (calls < 2) assert(param->user_id == foreground_user && memcmp(param->reserved, zero, sizeof(zero)) == 0);
    else {   /* patch 0004: SkipLaunchCheck, check_flag = 1 at offset 24 of the block (reserved + 16) */
        uint32_t check = 0;
        memcpy(&check, param->reserved + 16, sizeof(check));
        assert(param->user_id == foreground_user && check == 1 && memcmp(param->reserved, zero, 16) == 0);
    }
    return (int)codes[calls++];
}

static void check_request3(uint32_t first, uint32_t second, uint32_t third, int expected_calls, uint32_t stage);
static void check_request(uint32_t first, uint32_t second, int expected_calls, uint32_t stage)
{
    check_request3(first, second, 0x80940033u, expected_calls, stage);
}
static void check_request3(uint32_t first, uint32_t second, uint32_t third, int expected_calls, uint32_t stage)
{
    static const char args[] = "--launch\0steam:220";
    unsigned char request[REQUEST_SIZE] = {0};
    unsigned char response[REPLY_SIZE];
    int pair[2];
    codes[0] = first;
    codes[1] = second;
    codes[2] = third;
    calls = 0;
    put_u32(request, MAGIC);
    put_u32(request + 4, VERSION);
    memcpy(request + 8, "PPSA99587", 10);
    put_u32(request + 0x18, 2);
    put_u32(request + 0x1c, sizeof(args));
    memcpy(request + 0x20, args, sizeof(args));

    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    write_all(pair[0], request, sizeof(request));
    serve(pair[1]);
    close(pair[1]);
    assert(read_all(pair[0], response, sizeof(response)) == sizeof(response));
    assert(read(pair[0], response, 1) == 0);
    close(pair[0]);

    assert(calls == expected_calls);
    assert(get_u32(response) == MAGIC && get_u32(response + 4) == VERSION);
    assert(get_u32(response + 8) == stage && get_u32(response + 0x0c) == first);
    assert(get_u32(response + 0x10) == (expected_calls == 3 ? third : expected_calls == 2 ? second : 0));
    assert(get_u32(response + 0x14) == (uint32_t)foreground_user);
}

int main(void)
{
    assert(LAUNCHER_PORT == 10197);
    check_request(0x80940010u, 0x80020010u, 1, STAGE_LAUNCHED);
    check_request(0x00006018u, 0x80020010u, 1, STAGE_LAUNCHED);
    check_request(0x80940033u, 0x80940010u, 2, STAGE_LAUNCHED);
    /* 0004: both plain blocks refused -> a third try with SkipLaunchCheck (console: 0x00006018, the game started) */
    check_request3(0x80940033u, 0x80940033u, 0x00006018u, 3, STAGE_LAUNCHED);
    check_request3(0x80940033u, 0x80940033u, 0x80940010u, 3, STAGE_LAUNCHED);
    check_request3(0x80940033u, 0x80020010u, 0x80940033u, 3, STAGE_REFUSED);
    return 0;
}
