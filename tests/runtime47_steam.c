/* SPDX-License-Identifier: GPL-3.0-or-later */
#define PW_DIAGNOSTICS_TESTING 1
#include "pw_diagnostics.c"
#include "pw_log_redact.h"
#include <assert.h>

#define ID "76561197960265728"
#define HI "76561202255233023"
#define MASK "*****************"
#define OUT "76561202255233024"
#define CHECK(s, expected) do { char x[] = s; steam_mask(x, sizeof(x)-1); assert(!strcmp(x, expected)); } while (0)

static char sent[262144], raw[192];
static size_t pos;
int ps5log_line(const char *level, const char *line)
{
    (void)level;
    assert(!strstr(line, ID) && !strstr(line, HI));
    size_t n = strlen(line);
    assert(pos + n + 2 < sizeof(sent));
    memcpy(sent + pos, line, n);
    pos += n;
    sent[pos++] = '\n';
    sent[pos] = 0;
    return 0;
}
int ps5log_raw(const void *p, size_t n) { assert(n < sizeof(raw)); memcpy(raw, p, n); return 0; }
int ps5log_enabled(void) { return 1; }
int ps5log_reconnect(void) { assert(0); }
void ps5log_close(const char *s) { assert(!strcmp(s, MASK)); }

static const char *stream;
static size_t step;
static ssize_t chunk_read(int reader, char *out, size_t size)
{
    assert(reader == 19);
    size_t n = strlen(stream);
    if (n > size) n = size;
    if (n > step) n = step;
    memcpy(out, stream, n);
    stream += n;
    return n;
}
static pthread_mutex_t sink_lock = PTHREAD_MUTEX_INITIALIZER;
static char sink_line[1024];
static size_t sink_used;
static unsigned sink_calls, emfile_lines;
typedef struct { unsigned files, dirs, fds, fifos, sockets, other, highest; } PwFileCensus;
#define file_census_note(x) memset(x, 0, sizeof(*(x)))
#define fdmap_log(why) assert(0)
#define PW_WINE64_EMFILE_CENSUS_MAX 5
#define pw_children_run_cef_stderr(...) assert(0)
#undef PS5LOG_LOG
#define PS5LOG_LOG pw_diagnostics_log
#define read chunk_read
#include "capture.inc"
#undef read

static void capture(const char *input, size_t split)
{
    const char *tags[] = {"STDOUT", "WINESERVER"};
    for (int i = 0; i < 2; ++i) {
        PwFdForward f = {19, tags[i], 0};
        stream = input;
        step = split;
        forward_fd(&f);
    }
    wine_output_sink(input, split);
    wine_output_sink(input + split, strlen(input) - split);
}

int main(void)
{
    CHECK("a" ID "b" HI "!" ID, "a" MASK "b" MASK "!" MASK);
    CHECK(OUT " 76561197960265727 12345678901234567 " ID "1 0" HI, OUT " 76561197960265727 12345678901234567 " ID "1 0" HI);
    CHECK("Łódź [U:1:0] [U:1:4294967295] [U:1:4294967296] [U:2:42] [U:1:1",
          "Łódź [U:1:*] [U:1:**********] [U:1:4294967296] [U:2:42] [U:1:1");
    CHECK("userdata/2 C:\\UserData\\47\\x userdata\\\\99\\\\x", "userdata/* C:\\UserData\\**\\x userdata\\\\**\\\\x");
    CHECK("xuserdata/1 userdata/42.dat userdata/4294967296 userdata/987a",
          "xuserdata/1 userdata/42.dat userdata/4294967296 userdata/987a");
    CHECK("userdata/" HI "/[U:1:" ID "]", "userdata/" MASK "/[U:1:" MASK "]");
    /* Deterministic synchronous pass, no network or disk races. */
    retry_started = 1;
    pw_diagnostics_test_refuse_writer(1);
    assert(!pw_diagnostics_open("logs-test", ID, HI, 1));
    for (size_t split = 1; split < 17; ++split) {
        capture(ID " [U:1:42] userdata/1/data\r\n", split);
        char input[1100];
        size_t lead = 1023 - split;
        memset(input, 'x', lead);
        strcpy(input + lead, HI "\n");
        capture(input, 3);
        assert(!strcmp(input + lead, HI "\n"));
    }
    for (size_t i = 0; i <= 20; ++i) {
        char line[1100];
        memset(line, ' ', 1023 - i);
        strcpy(line + 1023 - i, "userdata\\\\4294967295\\x\n");
        capture(line, 7);
    }
    pw_diagnostics_log("PS5LOG %s - %s", ID, OUT);
    pw_diagnostics_log("cut %1000s%s%200s", "", ID, "");
    pw_diagnostics_log("PW_WINE64 exit sink_calls=%lu", 76561197960265728ul);
    pw_diagnostics_test_settle();
    assert(strstr(sent, "WINE " MASK " [U:1:**] userdata/*/data"));
    assert(strstr(sent, "STDOUT " MASK " [U:1:**] userdata/*/data"));
    assert(strstr(sent, "WINESERVER " MASK " [U:1:**] userdata/*/data"));
    assert(strstr(sent, "PS5LOG " MASK " - " OUT));
    assert(strstr(sent, "exit sink_calls=" MASK));
    assert(!strstr(sent, "76561") || strstr(sent, "76561") == strstr(sent, OUT));
    assert(!strstr(sent, "4294967295"));
    assert(strstr(sent, "******* [truncated]"));
    unsigned hits = 0;
    for (char *p = sent; (p = strstr(p, "userdata\\\\**********\\x")); ++p) hits++;
    assert(hits == 63);
    pw_diagnostics_emergency(11, 0x1234, 0x5678, 1, 0x9);
    assert(strstr(raw, "fault signal=0x000000000000000b"));
    pw_online_trace(1);
    pw_diagnostics_private();
    log_op(NULL, "PW_CHILD 3: 1234:err:module: private " HI);
    log_op(NULL, "PW_CHILD 3: arbitrary private " ID);
    pw_diagnostics_log("WINE %s", "private");
    pw_diagnostics_close(ID);
    assert(strstr(sent, "PW_ONLINE child=6") && !strstr(sent, "private"));
    FILE *f = fopen("logs-test/logs/session-0.log", "rb");
    assert(f);
    char disk[sizeof(sent)];
    disk[fread(disk, 1, sizeof(disk) - 1, f)] = 0;
    fclose(f);
    assert(!strstr(disk, ID) && !strstr(disk, HI) && !strstr(disk, "private"));
    assert(strstr(disk, "PW_REPORT/1 build=" MASK " profile=" MASK));
    assert(strstr(disk, "session_end reason=" MASK));
    assert(strstr(disk, "PW_ONLINE child=6") && strstr(disk, "fault signal="));
    return 0;
}
