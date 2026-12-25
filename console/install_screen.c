/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(payload): First-installation payload of the app folder | Payload pierwszej instalacji folderu aplikacji
 * First installation only. Never updates or overwrites an existing title.
 * param.json is published last, after every other file is synced and read back.
 * The package also carries lapy.elf and the psfwd template (<app0>/psfwd).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "build_info.h"
#include "diagnostics.h"
#include "install_data.h"
#include "console_lang.h"

#ifndef INSTALL_ROOT
#define INSTALL_ROOT "/data/homebrew"
#endif
#define APP_PATH INSTALL_ROOT "/PPSA99587"
/* Created in this order, removed in reverse on failure. */
static const char *const install_dirs[] = {"sce_sys", "sce_module", "psfwd", "psfwd/sce_module", "steam-online"};
#define INSTALL_DIRS (sizeof(install_dirs) / sizeof(install_dirs[0]))

typedef struct { char reserved[45]; char message[3075]; } notification_request;
int sceKernelSendNotificationRequest(int, notification_request *, size_t, int);

static int write_verified(const char *path, const unsigned char *data, size_t size)
{
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0755);
    if (fd < 0) return -1;
    if (fchmod(fd, 0755)) { close(fd); return -1; }
    size_t offset = 0;
    while (offset < size) {
        ssize_t count = write(fd, data + offset, size - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) { close(fd); return -1; }
        offset += (size_t)count;
    }
    int synced = fsync(fd), saved = errno;
    int closed = close(fd);
    if (synced < 0 || closed < 0) { if (synced < 0) errno = saved; return -1; }
    fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    unsigned char buffer[4096];
    offset = 0;
    while (offset < size) {
        size_t wanted = size - offset;
        if (wanted > sizeof(buffer)) wanted = sizeof(buffer);
        ssize_t count = read(fd, buffer, wanted);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0 || memcmp(buffer, data + offset, (size_t)count)) {
            close(fd); errno = EIO; return -1;
        }
        offset += (size_t)count;
    }
    int ended = read(fd, buffer, 1) == 0;
    close(fd);
    if (!ended) { errno = EIO; return -1; }
    return 0;
}

int main(void)
{
    int created = 0, failed_step = 0, saved = 0;
    unsigned dirs = 0;
    diag_init(PS5PCGL_BUILD_ID, PS5PCGL_SDK_VERSION,
              PS5PCGL_LOG_HOST, PS5PCGL_LOG_PORT);
    if (mkdir(INSTALL_ROOT, 0755) < 0 && errno != EEXIST) goto failed;
    /* mkdir is the exclusive ownership check: even an empty existing title
     * or a symlink is refused, with no writes inside it. */
    if (mkdir(APP_PATH, 0755) < 0) goto failed;
    created = 1;
    diag_emit(DIAG_INSTALL_CREATED, 0, 0);
    for (; dirs < INSTALL_DIRS; ++dirs) {
        char path[256];
        snprintf(path, sizeof(path), APP_PATH "/%s", install_dirs[dirs]);
        if (mkdir(path, 0755) < 0) goto failed;
    }
    for (unsigned i = 0; i < sizeof(install_files) / sizeof(install_files[0]); ++i) {
        char path[256];
        failed_step = (int)i + 1;
        int length = snprintf(path, sizeof(path), APP_PATH "/%s", install_files[i].path);
        if (length < 0 || (size_t)length >= sizeof(path)) { errno = ENAMETOOLONG; goto failed; }
        if (write_verified(path, install_files[i].data, install_files[i].size)) goto failed;
        diag_emit(DIAG_INSTALL_FILE, failed_step, 0);
    }
    diag_emit(DIAG_INSTALL_READY, (int)(sizeof(install_files) / sizeof(install_files[0])), 0);
    notification_request request = {0};
    console_notice(request.message, sizeof(request.message), PS5PCGL_BUILD_ID, I18N_CONSOLE_INSTALL_DONE, NULL, 0);
    int rc = sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
    diag_emit(rc == 0 ? DIAG_NOTIFICATION_OK : DIAG_NOTIFICATION_FAILED, rc, 0);
    diag_finish(rc == 0 ? 0 : 1);
    return rc == 0 ? 0 : 1;

failed:
    saved = errno;
    if (created) {
        /* Only paths created by this invocation; never recursive deletion. */
        for (unsigned i = 0; i < sizeof(install_files) / sizeof(install_files[0]); ++i) {
            char path[256];
            snprintf(path, sizeof(path), APP_PATH "/%s", install_files[i].path);
            unlink(path);
        }
        while (dirs > 0) {
            char path[256];
            snprintf(path, sizeof(path), APP_PATH "/%s", install_dirs[--dirs]);
            rmdir(path);
        }
        rmdir(APP_PATH);
    }
    diag_emit(DIAG_INSTALL_FAILED, failed_step, saved);
    diag_finish(1);
    return 1;
}
