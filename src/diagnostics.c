/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): Fixed-code JSON diagnostics over UDP (no secrets, codes and aggregates only) | Diagnostyka JSON przez UDP ze stałymi kodami (bez sekretów, tylko kody i agregaty) */
#include "diagnostics.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <stdatomic.h>
static atomic_flag emit_lock=ATOMIC_FLAG_INIT;
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
#include "net_platform.h"
#endif

static struct {
    const char *build;
    const char *sdk;
    char run[64];
    int fd;
    struct sockaddr_in destination;
    int64_t start_ms;
    unsigned sequence;
    unsigned stdout_failures;
    unsigned udp_failures;
    const char *host;
    unsigned port;
} logger;

static const struct {
    const char *name;
    const char *level;
    int simulated;
} events[] = {
    {"playtime.complete", "INFO", 0},
    {"playtime.zero", "INFO", 0},
    {"playtime.state", "INFO", 0},
    {"catalog.page", "INFO", 0},
    {"catalog.complete", "INFO", 0},
    {"licenses.page", "INFO", 0},
    {"licenses.complete", "INFO", 0},
    {"app.start", "INFO", 0},
    {"logging.udp_unavailable", "WARN", 0},
    {"notification.ok", "INFO", 0},
    {"notification.failed", "ERROR", 0},
    {"selftest.warning", "WARN", 1},
    {"selftest.error", "ERROR", 1},
    {"app.exit", "INFO", 0},
    {"video.ready", "INFO", 0},
    {"video.frame", "INFO", 0},
    {"video.complete", "INFO", 0},
    {"video.closed", "INFO", 0},
    {"video.open_failed", "ERROR", 0},
    {"video.memory_failed", "ERROR", 0},
    {"video.queue_failed", "ERROR", 0},
    {"video.register_failed", "ERROR", 0},
    {"video.flip_failed", "ERROR", 0},
    {"video.clock_failed", "ERROR", 0},
    {"video.font_failed", "ERROR", 0},
    {"install.created", "INFO", 0},
    {"install.file", "INFO", 0},
    {"install.ready", "INFO", 0},
    {"install.failed", "ERROR", 0},
    {"install.mode", "INFO", 0},
    {"install.permissions_ready", "INFO", 0},
    {"input.init_failed", "ERROR", 0},
    {"input.read_failed", "WARN", 0},
    {"input.connected", "INFO", 0},
    {"input.disconnected", "INFO", 0},
    {"input.ready", "INFO", 0},
    {"input.move", "INFO", 0},
    {"input.repeat", "INFO", 0},
    {"input.accept", "INFO", 0},
    {"input.back", "INFO", 0},
    {"input.exit", "INFO", 0},
    {"install.update_ready", "INFO", 0},
    {"install.rollback_failed", "ERROR", 0},
    {"network.initialized", "INFO", 0},
    {"network.init_failed", "ERROR", 0},
    {"network.phase", "INFO", 0},
    {"network.ready", "INFO", 0},
    {"network.cert_rejected", "INFO", 0},
    {"network.timeout", "WARN", 0},
    {"network.failed", "WARN", 0},
    {"network.cancelled", "INFO", 0},
    {"network.tls_seed_start", "INFO", 0},
    {"network.tls_seed_ready", "INFO", 0},
    {"network.tls_ca_ready", "INFO", 0},
    {"network.tls_handshake_start", "INFO", 0},
    {"network.tls_handshake_ready", "INFO", 0},
    {"storage.default", "INFO", 0},
    {"storage.loaded", "INFO", 0},
    {"storage.recovered", "WARN", 0},
    {"storage.saved", "INFO", 0},
    {"storage.interrupted", "INFO", 0},
    {"storage.failed", "WARN", 0},
    {"storage.generation", "INFO", 0},
    {"storage.space", "INFO", 0},
    {"storage.modes", "INFO", 0},
    {"storage.owner", "INFO", 0},
    {"storage.imports", "INFO", 0},
    {"storage.module", "INFO", 0},
    {"storage.module_list", "INFO", 0},
    {"storage.resolve", "INFO", 0},
    {"storage.initialize", "INFO", 0},
    {"storage.query", "INFO", 0},
    {"storage.file_metadata", "INFO", 0},
    {"storage.file_links", "INFO", 0},
    {"auth.state", "INFO", 0},
    {"auth.qr_ready", "INFO", 0},
    {"pairing.state", "INFO", 0},
    {"pairing.storage_failed", "ERROR", 0},
    {"contract.library", "INFO", 0},
    {"contract.playtime", "INFO", 0},
    {"contract.identity", "INFO", 0},
    {"navigation.focus", "INFO", 0},
    {"cover.result", "INFO", 0},
    {"search.applied", "INFO", 0},
    {"sort.applied", "INFO", 0},
    {"library.failed", "WARN", 0},
    {"library.retry", "INFO", 0},
    {"metadata.loaded", "INFO", 0}, {"metadata.saved", "INFO", 0}, {"metadata.cleared", "INFO", 0}, {"metadata.failed", "WARN", 0}, {"metadata.miss", "INFO", 0},
    {"perf.poll", "INFO", 0},
    {"perf.frame", "INFO", 0},
    {"perf.input", "INFO", 0},
    {"perf.samples", "INFO", 0},
    {"perf.poll_count", "INFO", 0},
    {"perf.memory", "INFO", 0},
    {"perf.graphics", "INFO", 0},
    {"perf.covers", "INFO", 0},
    {"perf.decoder", "INFO", 0},
    {"perf.decode_count", "INFO", 0},
    {"perf.released", "INFO", 0},
    {"perf.probe_size", "INFO", 0},
    {"perf.probe_build", "INFO", 0},
    {"perf.probe_query", "INFO", 0},
    {"perf.probe_page", "INFO", 0},
    {"perf.probe_sort", "INFO", 0},
    {"perf.probe_done", "INFO", 0},
    {"perf.probe_failed", "WARN", 0},
    {"steam.stage", "INFO", 0}, {"steam.result", "INFO", 0}, {"steam.failed", "ERROR", 0},
    {"install.prune_failed", "WARN", 0},
    {"depot.stage", "INFO", 0},
    {"depot.failed", "WARN", 0},
    {"download.state", "INFO", 0},
    {"download.progress", "INFO", 0},
    {"install.stage", "INFO", 0},
    {"install.error", "WARN", 0},
    {"storage.target", "INFO", 0},
    {"runtime.stage", "INFO", 0},
    {"runtime.failed", "WARN", 0},
    {"cloud.stage", "INFO", 0},
    {"cloud.failed", "WARN", 0},
    {"gpu.stage", "INFO", 0},
    {"gpu.failed", "WARN", 0},
    {"ui.renderer", "INFO", 0},
    {"input.raw", "INFO", 0},
    {"profile.stage", "INFO", 0},
    {"steamstub.stage", "INFO", 0},
    {"epic.state", "INFO", 0},
    {"epic.auth", "INFO", 0},
    {"epic.library", "INFO", 0},
    {"rebrand.stage", "INFO", 0},
    {"local.scan", "INFO", 0},
    {"game.meta", "INFO", 0},
    {"gog.state", "INFO", 0},
    {"gog.auth", "INFO", 0},
    {"gog.library", "INFO", 0},
    {"gog.lan", "INFO", 0},
    {"game.data", "INFO", 0},
    {"catalog.breakdown", "INFO", 0},
    {"ui.sound", "INFO", 0},
    {"ui.lightbar", "INFO", 0},
};

static int64_t monotonic_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
        return -1;
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static const char *identity(const char *text)
{
    if (!text || !*text || strlen(text) > 48)
        return "unknown";
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '.' || *p == '-' || *p == '_'))
            return "unknown";
    return text;
}

void diag_init(const char *build, const char *sdk, const char *host, int port)
{
    int saved_errno = errno;
    memset(&logger, 0, sizeof(logger));
    logger.build = identity(build);
    logger.sdk = identity(sdk);
    logger.host = host;
    logger.port = (unsigned)port;
    logger.fd = -1;
    logger.start_ms = monotonic_ms();
    struct timeval now = {0};
    (void)gettimeofday(&now, NULL);
    snprintf(logger.run, sizeof(logger.run), "%lx-%llx-%lx",
             (unsigned long)getpid(), (unsigned long long)now.tv_sec,
             (unsigned long)now.tv_usec);

    int transport_error = 0;
    if (host && *host) {
        logger.destination.sin_family = AF_INET;
        logger.destination.sin_port = htons((uint16_t)port);
        if (port < 1 || port > 65535 || inet_pton(AF_INET, host, &logger.destination.sin_addr) != 1) {
            transport_error = EINVAL;
        } else {
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
            logger.fd = np_socket(1);
#else
            logger.fd = socket(AF_INET, SOCK_DGRAM, 0);
#endif
            if (logger.fd < 0) {
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
                transport_error = np_error();
#else
                transport_error = errno;
#endif
            }
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
            else if (np_nonblock(logger.fd) < 0) {
                transport_error = np_error();np_close(logger.fd);logger.fd = -1;
            }
#else
            else if (fcntl(logger.fd, F_SETFL, O_NONBLOCK) < 0) {
                transport_error = errno;
                close(logger.fd);
                logger.fd = -1;
            }
#endif
        }
    }
    diag_emit(DIAG_START, 0, 0);
    if (transport_error)
        diag_emit(DIAG_TRANSPORT_UNAVAILABLE, -1, transport_error);
    errno = saved_errno;
}

void diag_emit(diag_event event, int result, int error_number)
{
    int saved_errno = errno;
    if ((unsigned)event >= sizeof(events) / sizeof(events[0]))
        return;
    /* The holder may block in stdout/UDP IO: sleep instead of burning a core. */
    while(atomic_flag_test_and_set_explicit(&emit_lock,memory_order_acquire)) usleep(100);
    int64_t now = monotonic_ms();
    long long elapsed = logger.start_ms >= 0 && now >= logger.start_ms
                            ? (long long)(now - logger.start_ms) : -1;
    char line[768];
    int length = snprintf(line, sizeof(line),
        "{\"app\":\"ps5pcgamelauncher\",\"schema\":1,\"build\":\"%s\",\"sdk\":\"%s\","
        "\"run\":\"%s\",\"seq\":%u,\"elapsed_ms\":%lld,\"level\":\"%s\","
        "\"event\":\"%s\",\"result\":%d,\"error\":%d,\"simulated\":%s,"
        "\"udp_enabled\":%s,\"stdout_failures\":%u,\"udp_failures\":%u}\n",
        logger.build, logger.sdk, logger.run, ++logger.sequence, elapsed,
        events[event].level, events[event].name, result, error_number,
        events[event].simulated ? "true" : "false",
        logger.fd >= 0 ? "true" : "false", logger.stdout_failures, logger.udp_failures);
    if (length > 0 && (size_t)length < sizeof(line)) {
        if (fputs(line, stdout) == EOF || fflush(stdout) != 0)
            ++logger.stdout_failures;
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
        if (logger.fd >= 0 && np_send_udp(logger.fd,logger.host,logger.port,line,(size_t)length)!=length)
#else
        if (logger.fd >= 0 && sendto(logger.fd, line, (size_t)length, 0,
                (struct sockaddr *)&logger.destination, sizeof(logger.destination)) != length)
#endif
            ++logger.udp_failures;
    }
    atomic_flag_clear_explicit(&emit_lock,memory_order_release);
    errno = saved_errno;
}

void diag_finish(int exit_code)
{
    int saved_errno = errno;
    diag_emit(DIAG_EXIT, exit_code, 0);
    if (logger.fd >= 0) {
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
        np_close(logger.fd);
#else
        close(logger.fd);
#endif
        logger.fd = -1;
    }
    errno = saved_errno;
}
