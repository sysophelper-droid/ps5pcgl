/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include "native/pw_children_run.c"

/* Use the production wire decoder, fold policy and tail ring. No sockets. */
static char seen[2048];
static void capture(void *ctx, const char *line)
{
    (void)ctx;
    assert(!strncmp(line, "PW_CHILD 7: ", 12));
    size_t off = strlen(seen);
    assert(strlen(line) < sizeof(seen) - off);
    strcpy(seen + off, line + 12);
    steam_mask(seen + off, strlen(seen + off));
}

static void split(const char *token, const char *masked)
{
    for (size_t i = 0; i <= strlen(token); i++) {
        Child c = {.pid = 7};
        char raw[600], copy[600];
        pw_children_log_init(&c.log);
        size_t prefix = PW_CHILDREN_LINE - 1 - i;
        memset(raw, ' ', prefix);
        strcpy(raw + prefix, token);
        strcat(raw, "\r\n");
        strcpy(copy, raw);
        seen[0] = 0;
        for (size_t j = 0; raw[j]; ++j) feed_output(&c, raw + j, 1);
        assert(!strcmp(raw, copy) && !c.out.used);
        assert(!strcmp(seen + prefix, masked));
    }
}

int main(void)
{
    ops.log = capture;
    split("76561197960265728", "*****************");
    split("76561202255233023", "*****************");
    split("76561202255233024", "76561202255233024");
    split("176561197960265728", "176561197960265728");
    split("[U:1:1234567890]", "[U:1:**********]");
    split("userdata/76543/", "userdata/*****/");
    split("UserData\\\\4294967295\\", "UserData\\\\**********\\");
    Child c = {.pid = 7};
    pw_children_log_init(&c.log);
    c.log.live = PW_CHILDREN_LOG_LIVE;
    char line[512];
    memset(line, 'x', 310);
    strcpy(line + 310, "76561197960265728\n");
    feed_output(&c, line, strlen(line));
    assert(c.ring_writes == 1 && !strcmp(c.ring[0] + 310, "*********"));
    free(c.ring);
}
