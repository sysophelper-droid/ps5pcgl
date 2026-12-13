/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_SETTINGS_STORE_H
#define PS5PCGL_SETTINGS_STORE_H
#include <stdint.h>

/* Legacy private root; the client opens app_paths_private_root() (app_paths.h). */
#define SETTINGS_DIRECTORY "/download0/ps5steam"
enum { SETTINGS_DEFAULT, SETTINGS_LOADED, SETTINGS_RECOVERED, SETTINGS_SAVED,
       SETTINGS_INTERRUPTED, SETTINGS_ERROR, SETTINGS_LOADING };
enum { SETTINGS_SAVE, SETTINGS_INTERRUPT, SETTINGS_RELOAD };
typedef struct {
    int state,error,busy;
    uint32_t startup_tile,generation,free_mib,directory_mode,file_mode,revision;
    uint32_t stage,owner,effective_uid;
    uint32_t observed_file_mode,observed_file_owner,observed_file_links;
    char directory[64];   /* store directory shown by the diagnostics screen ("" unknown, cut at 63 bytes) */
} SettingsStatus;
typedef struct {
    int directory_fd,lock_fd;
    char directory[1024];
    SettingsStatus status;
} SettingsStore;

int settings_store_open(SettingsStore *store,const char *directory);
int settings_store_load(SettingsStore *store);
int settings_store_save(SettingsStore *store,unsigned startup_tile,int interrupt);
void settings_store_close(SettingsStore *store);
int settings_available_bytes(int directory_fd,uint64_t *available);
int settings_file_links_valid(const char *directory,uint64_t links);
/* Exclusive flock with a bounded wait (SETTINGS_LOCK_WAIT_MS); -1 with errno. */
#define SETTINGS_LOCK_WAIT_MS 3000u
int settings_lock_wait(int fd);

/* Separate preferences file, so an older version can still read settings.bin.
 * Empty host selects automatic. Only normalized DNS hostnames reach the file. */
#define SETTINGS_CDN_FILE "cdn-hosts-v1.bin"
#define SETTINGS_CDN_HOST_BYTES 128u
typedef struct { char host[SETTINGS_CDN_HOST_BYTES]; } SettingsCdnHost;
int settings_cdn_host(SettingsCdnHost *out,const char *host);
int settings_cdn_decode(SettingsCdnHost *out,unsigned count,const void *data,unsigned size);

typedef struct SettingsClient SettingsClient;
SettingsClient *settings_create(void);
int settings_request(SettingsClient *client,int action,unsigned startup_tile);
void settings_status(SettingsClient *client,SettingsStatus *status);
void settings_destroy(SettingsClient *client);
#endif
