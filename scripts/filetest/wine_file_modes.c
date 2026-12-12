/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * wine_file_modes.exe - runtime 0.2.0-ps5steam.9 (docs/RUNTIME_09.md): how a game may keep many files open, one way at
 * a time, under a host Wine whose server has a descriptor limit (the console's ~256 files from open()). Batman: Arkham
 * Origins (UE3) ran out of files with Wine patch 0993, which parks read-only files: which way of opening keeps the
 * server's descriptors? Usage: wine_file_modes.exe MODE COUNT DIR
 *   sync    GENERIC_READ, synchronous ReadFile
 *   ovl     FILE_FLAG_OVERLAPPED, ReadFile with an OVERLAPPED event (UE3's async loader, Wwise)
 *   ovlnb   ovl + FILE_FLAG_NO_BUFFERING, sector-aligned reads
 *   iocp    ovl, the handle bound to an I/O completion port
 *   rw      GENERIC_READ | GENERIC_WRITE, read only
 *   rwwrite GENERIC_READ | GENERIC_WRITE: each file written through its file pointer between the reads, and every
 *           write checked through a new handle at the end (a parked file opened again keeps what was written)
 *   ovlwrite FILE_FLAG_OVERLAPPED writes at explicit offsets, checked the same way
 *   wattr   GENERIC_READ | FILE_WRITE_ATTRIBUTES
 *   delete  GENERIC_READ | DELETE
 *   map     a section of each file mapped and kept (the file handle closed)
 * COUNT files of 16 KiB are made in DIR, all opened and kept open, then each read three times at other offsets; prints
 * "file-modes mode=<m> opened=<n> read=<n> verdict=pass|fail error=<code>".
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIZE 16384
#define CHUNK 4096

static BYTE expected(int file, int offset) { return (BYTE)(file * 13 + offset / CHUNK); }

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: wine_file_modes MODE COUNT DIR\n"); return 2; }
    const char *mode = argv[1], *dir = argv[3];
    int count = atoi(argv[2]), opened = 0, reads = 0;
    DWORD error = 0;
    HANDLE *files = calloc(count, sizeof(HANDLE)), port = NULL;
    void **views = calloc(count, sizeof(void *));
    BYTE *buffer = VirtualAlloc(NULL, CHUNK, MEM_COMMIT, PAGE_READWRITE), *data = malloc(SIZE);
    char path[MAX_PATH];

    CreateDirectoryA(dir, NULL);
    for (int i = 0; i < count; i++) {
        snprintf(path, sizeof(path), "%s\\f%05d.upk", dir, i);
        HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        DWORD done;
        if (h == INVALID_HANDLE_VALUE) { printf("file-modes create %d error=%lu\n", i, GetLastError()); return 1; }
        for (int o = 0; o < SIZE; o++) data[o] = expected(i, o);
        WriteFile(h, data, SIZE, &done, NULL);
        CloseHandle(h);
    }
    DWORD access = GENERIC_READ, flags = FILE_ATTRIBUTE_NORMAL;
    int ovl = !strcmp(mode, "ovl") || !strcmp(mode, "ovlnb") || !strcmp(mode, "iocp"), map = !strcmp(mode, "map");
    if (ovl) flags |= FILE_FLAG_OVERLAPPED;
    if (!strcmp(mode, "ovlnb")) flags |= FILE_FLAG_NO_BUFFERING;
    int writes = !strcmp(mode, "rwwrite") || !strcmp(mode, "ovlwrite");
    if (!strcmp(mode, "ovlwrite")) ovl = 1, flags |= FILE_FLAG_OVERLAPPED;
    if (!strcmp(mode, "rw") || writes) access |= GENERIC_WRITE;
    if (!strcmp(mode, "wattr")) access |= FILE_WRITE_ATTRIBUTES;
    if (!strcmp(mode, "delete")) access |= DELETE;
    if (!strcmp(mode, "iocp")) port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    for (int i = 0; i < count && !error; i++, opened++) {
        snprintf(path, sizeof(path), "%s\\f%05d.upk", dir, i);
        files[i] = CreateFileA(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                               OPEN_EXISTING, flags, NULL);
        if (files[i] == INVALID_HANDLE_VALUE) { error = GetLastError(); break; }
        if (port && !CreateIoCompletionPort(files[i], port, (ULONG_PTR)i, 0)) { error = GetLastError(); break; }
        if (map) {
            HANDLE section = CreateFileMappingA(files[i], NULL, PAGE_READONLY, 0, 0, NULL);
            if (!section) { error = GetLastError(); break; }
            views[i] = MapViewOfFile(section, FILE_MAP_READ, 0, 0, 0);
            CloseHandle(section);
            CloseHandle(files[i]);
            files[i] = NULL;
            if (!views[i]) { error = GetLastError(); break; }
        }
    }
    if (error) opened--;
    for (int pass = 0; pass < 3 && !error; pass++) {
        for (int i = 0; i < opened && !error; i++) {
            int offset = ((i + pass) % (SIZE / CHUNK)) * CHUNK;
            DWORD done = 0;
            if (map) { if (((BYTE *)views[i])[offset] != expected(i, offset)) error = 0xbad; reads++; continue; }
            if (ovl) {
                OVERLAPPED o = { 0 };
                o.Offset = offset;
                if (!port) o.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
                if (!ReadFile(files[i], buffer, CHUNK, NULL, &o) && GetLastError() != ERROR_IO_PENDING) error = GetLastError();
                else if (port) {
                    ULONG_PTR key; OVERLAPPED *done_o;
                    if (!GetQueuedCompletionStatus(port, &done, &key, &done_o, 5000)) error = GetLastError();
                } else if (!GetOverlappedResult(files[i], &o, &done, TRUE)) error = GetLastError();
                if (o.hEvent) CloseHandle(o.hEvent);
            } else {
                SetFilePointer(files[i], offset, NULL, FILE_BEGIN);
                if (!ReadFile(files[i], buffer, CHUNK, &done, NULL)) error = GetLastError();
            }
            if (!error && (done != CHUNK || buffer[0] != (BYTE)(expected(i, offset) + (writes && pass ? 100 : 0)))) error = 0xbad;
            reads++;
            if (writes && !error) {   /* the next pass reads this chunk: it must find what was written */
                int next = ((i + pass + 1) % (SIZE / CHUNK)) * CHUNK;
                memset(buffer, (BYTE)(expected(i, next) + 100), CHUNK);
                if (ovl) {
                    OVERLAPPED o = { 0 };
                    o.Offset = next;
                    o.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
                    if (!WriteFile(files[i], buffer, CHUNK, NULL, &o) && GetLastError() != ERROR_IO_PENDING) error = GetLastError();
                    else if (!GetOverlappedResult(files[i], &o, &done, TRUE)) error = GetLastError();
                    CloseHandle(o.hEvent);
                } else {
                    SetFilePointer(files[i], next, NULL, FILE_BEGIN);
                    if (!WriteFile(files[i], buffer, CHUNK, &done, NULL)) error = GetLastError();
                }
                if (!error && done != CHUNK) error = 0xbad;
            }
        }
    }
    if (writes && !error) {   /* every handle closed, every file read again: the last writes are there */
        for (int i = 0; i < opened; i++) CloseHandle(files[i]);
        for (int i = 0; i < opened && !error; i++) {
            DWORD done;
            snprintf(path, sizeof(path), "%s\\f%05d.upk", dir, i);
            HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
            int offset = ((i + 3) % (SIZE / CHUNK)) * CHUNK;
            SetFilePointer(h, offset, NULL, FILE_BEGIN);
            if (h == INVALID_HANDLE_VALUE || !ReadFile(h, buffer, CHUNK, &done, NULL)) error = GetLastError();
            else if (done != CHUNK || buffer[0] != (BYTE)(expected(i, offset) + 100) || buffer[CHUNK - 1] != buffer[0]) error = 0xbad;
            CloseHandle(h);
        }
    }
    printf("file-modes mode=%s opened=%d read=%d verdict=%s error=%lu\n", mode, opened, reads,
           !error && opened == count ? "pass" : "fail", (unsigned long)error);
    return !error && opened == count ? 0 : 1;
}
