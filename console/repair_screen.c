/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(payload): Repair payload: fixes permissions after a byte-for-byte check | Payload naprawy: poprawia uprawnienia po porównaniu bajt po bajcie
 * Change permissions only after comparing every installed byte with our app.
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
typedef struct { char reserved[45]; char message[3075]; } notification_request;
int sceKernelSendNotificationRequest(int, notification_request *, size_t, int);

static int check_directory(const char *path)
{
    struct stat status;
    if (lstat(path, &status)) return -1;
    if (!S_ISDIR(status.st_mode)) { errno = EINVAL; return -1; }
    return 0;
}

int main(void)
{
    int step = 0;
    diag_init(PS5PCGL_BUILD_ID, PS5PCGL_SDK_VERSION, PS5PCGL_LOG_HOST, PS5PCGL_LOG_PORT);
    if (check_directory(APP_PATH) || check_directory(APP_PATH "/sce_sys") ||
        check_directory(APP_PATH "/sce_module")) goto failed;
    for (unsigned i = 0; i < sizeof(install_files) / sizeof(install_files[0]); ++i) {
        step = (int)i + 1;
        char path[256];
        snprintf(path, sizeof(path), APP_PATH "/%s", install_files[i].path);
        int fd = open(path, O_RDONLY | O_NOFOLLOW);
        if (fd < 0) goto failed;
        struct stat status;
        if (fstat(fd, &status) || !S_ISREG(status.st_mode) ||
            status.st_size != (off_t)install_files[i].size) {
            close(fd); errno = EINVAL; goto failed;
        }
        if (i == 0) diag_emit(DIAG_INSTALL_MODE, status.st_mode & 0777, 0);
        unsigned char buffer[4096];
        size_t offset = 0;
        while (offset < install_files[i].size) {
            size_t wanted = install_files[i].size - offset;
            if (wanted > sizeof(buffer)) wanted = sizeof(buffer);
            ssize_t count = read(fd, buffer, wanted);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0 || memcmp(buffer, install_files[i].data + offset, (size_t)count)) {
                close(fd); errno = EIO; goto failed;
            }
            offset += (size_t)count;
        }
        close(fd);
        diag_emit(DIAG_INSTALL_FILE, step, 0);
    }
    /* All four files matched. No binary content or registrations are changed. */
    for (unsigned i = 0; i < sizeof(install_files) / sizeof(install_files[0]); ++i) {
        char path[256];
        snprintf(path, sizeof(path), APP_PATH "/%s", install_files[i].path);
        if (chmod(path, 0755)) goto failed;
    }
    notification_request request = {0};
    console_notice(request.message, sizeof(request.message), PS5PCGL_BUILD_ID, I18N_CONSOLE_REPAIR_DONE, NULL, 0);
    int rc = sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
    diag_emit(DIAG_INSTALL_PERMISSIONS_READY, 0755, 0);
    diag_emit(rc == 0 ? DIAG_NOTIFICATION_OK : DIAG_NOTIFICATION_FAILED, rc, 0);
    diag_finish(rc == 0 ? 0 : 1);
    return rc == 0 ? 0 : 1;
failed:
    diag_emit(DIAG_INSTALL_FAILED, step, errno);
    diag_finish(1);
    return 1;
}
