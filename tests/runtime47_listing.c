/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host adapter for the patched Wine routines extracted by test_runtime47_listing.py.
 * Each invocation opens a fresh directory. Only the fixtures' ASCII is needed. */
#define _GNU_SOURCE
#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef int BOOL, BOOLEAN, NTSTATUS, HANDLE;
typedef unsigned int ULONG;
typedef uintptr_t ULONG_PTR;
typedef uint16_t WCHAR, *LPWSTR;
typedef const WCHAR *LPCWSTR;
typedef struct { uint16_t Length, MaximumLength; WCHAR *Buffer; } UNICODE_STRING;
enum { FALSE, TRUE };
enum { STATUS_SUCCESS, STATUS_NO_SUCH_FILE, STATUS_NO_MEMORY, STATUS_OBJECT_NAME_NOT_FOUND };
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define max(a,b) ((a) > (b) ? (a) : (b))
#define debugstr_w(s) ""
#define debugstr_us(s) ""
#define debugstr_a(s) (s)
#define TRACE(...) do { if (0) fprintf(stderr, __VA_ARGS__); } while (0)
#define MESSAGE TRACE
#define ntdll_towupper toupper
#define towupper toupper
#define towlower tolower
#define wcsupr ntdll_wcsupr
#define wcslen ntdll_wcslen
#define wcscpy ntdll_wcscpy
#define wcscmp ntdll_wcscmp
#define wcschr ntdll_wcschr
#define wcsicmp ntdll_wcsicmp
#define wcsnicmp ntdll_wcsnicmp
#define lstrlenW wcslen
#define HeapAlloc(heap,flags,size) malloc(size)
#define get_dir_case_sensitivity(fd,path) TRUE
#define errno_to_status(err) (-(err))

static unsigned ntdll_umbstowcs(const char *s, unsigned n, WCHAR *out, unsigned capacity)
{
    assert(n < capacity);
    for (unsigned i = 0; i < n; i++) out[i] = (unsigned char)s[i];
    return n;
}

static int ntdll_wcstoumbs(const WCHAR *s, unsigned n, char *out, unsigned capacity, BOOL strict)
{
    assert(strict && n < capacity);
    for (unsigned i = 0; i < n; i++) out[i] = (char)s[i];
    return n;
}

#ifdef __PROSPERO__
static const char *config_dir, *dll_paths[2];
static int server_get_unix_name(HANDLE handle, char **name)
{
    assert(handle);
    *name = getcwd(NULL, 0);
    return !*name;
}

/* Feed the real lookup callback from disk, without the PS5 cwd cache. */
int pw_cwd_scan_directory(int fd, const char *path, int (*visit)(const char *, void *),
                          void *context, unsigned *flags)
{
    assert(fd == AT_FDCWD);
    DIR *dir = opendir(path);
    assert(dir);
    *flags = 0;
    int found = 0;
    struct dirent *entry;
    while (!found && (entry = readdir(dir))) found = visit(entry->d_name, context);
    closedir(dir);
    return found;
}
#endif

#include "listing.h"

int main(int argc, char **argv)
{
    int fd = open(".", O_RDONLY);
    assert(fd >= 0);
#ifdef __PROSPERO__
    ps5_listing_handle = 1;
    config_dir = getenv("WINEPREFIX");
    dll_paths[0] = getenv("TEST_DLLS");
#endif
    WCHAR buf[256] = {0};
    unsigned len = argc > 1 ? ntdll_umbstowcs(argv[1], strlen(argv[1]), buf, ARRAY_SIZE(buf)) : 0;
    if (argc == 3)
    {
        char path[512] = ".";
        assert(!strcmp(argv[2], "lookup"));
        assert(!find_file_in_dir(AT_FDCWD, path, 1, buf, len, FALSE, NULL));
        int child = open(path, O_RDONLY);
        assert(child >= 0);
        close(child);
        puts(path);
    }
    else
    {
        UNICODE_STRING mask = {len * sizeof(WCHAR), len * sizeof(WCHAR), buf};
        if (len && has_wildcard(&mask))
        {
            mask.Buffer = fixup_mask(buf);
            assert(mask.Buffer);
            mask.Length = wcslen(mask.Buffer) * sizeof(WCHAR);
        }
        struct dir_data *data = NULL;
        NTSTATUS status = init_cached_dir_data(&data, fd, len ? &mask : NULL);
        assert(data && status == (data->count ? STATUS_SUCCESS : STATUS_NO_SUCH_FILE));
        for (unsigned i = 0; i < data->count; i++) puts(data->names[i].unix_name);
        free_dir_data(data);
        if (mask.Buffer != buf) free(mask.Buffer);
        if (getenv("TEST_NONEMPTY")) assert(is_dir_empty(fd) == 0);
    }
    close(fd);
    return 0;
}
