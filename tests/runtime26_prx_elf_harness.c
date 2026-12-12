/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for runtime 0.2.0-ps5steam.26 (tests/test_runtime26.py, ASan/UBSan): the fork's user-space loader core
 * (src/pw_prx_elf.c, fork 0096, ported from PS5_MihawkOS) loads the packaged ntdll.prx.elf into host memory with a
 * resolver that answers every import, as pw_child.elf does on the console. Prints key=value lines, numbers only. */
#include "src/pw_prx_elf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

enum { PAGE = 0x4000, MAX_ASKED = 16, MAX_RUNS = 32 };
static uint8_t *arena;
static size_t arena_size;
static PwPrxElfProtection asked[MAX_ASKED];
static unsigned asked_count, by_library[PW_PRX_ELF_MAX_LIBRARIES], plain, module_info_imports;

static void *map(void *opaque, uintptr_t address, size_t bytes, int prot)
{
    (void)opaque; (void)prot;
    if (address < (uintptr_t)arena || bytes > arena_size || address - (uintptr_t)arena > arena_size - bytes) return NULL;
    return (void *)address;
}
static int protect(void *opaque, uintptr_t address, size_t bytes, int prot)
{
    (void)opaque;
    if (asked_count == MAX_ASKED) return -1;
    asked[asked_count++] = (PwPrxElfProtection){ address, bytes, prot };
    return 0;
}
static uintptr_t resolve(void *opaque, const char *name, const char *library)
{
    int index = pw_prx_elf_library_index(library);
    (void)opaque;
    if (!strcmp(name, "kUpgrXIrz7Q")) module_info_imports++;   /* sceKernelGetModuleInfo: pw_child serves it */
    if (index < 0) { plain++; return 0x10; }
    by_library[index]++;
    return 0x1000 + (uintptr_t)index;
}

int main(int argc, char **argv)
{
    PwPrxElfLibraries libraries;
    PwPrxElfImage image;
    PwPrxElfProtection runs[MAX_RUNS];
    PwPrxSegment segments[PW_PRX_MAX_SEGMENTS];
    const PwPrxDescriptor *descriptor = NULL;
    uint8_t info[PW_PRX_MODULE_INFO_BYTES];
    uint64_t word = sizeof(info);
    uintptr_t low = 0, high = 0;
    uint32_t count = 0;
    uint8_t *bytes;
    long size;
    int status, run_count;
    FILE *file;

    if (argc != 2 || !(file = fopen(argv[1], "rb"))) return 2;
    if (fseek(file, 0, SEEK_END) || (size = ftell(file)) <= 0 || fseek(file, 0, SEEK_SET)) return 2;
    if (!(bytes = malloc((size_t)size)) || fread(bytes, 1, (size_t)size, file) != (size_t)size) return 2;
    fclose(file);
    printf("span=%d low=%#lx high=%#lx\n", pw_prx_elf_span(bytes, (size_t)size, &low, &high), (unsigned long)low,
           (unsigned long)high);
    status = pw_prx_elf_libraries(bytes, (size_t)size, &libraries);
    printf("libraries=%d tags=%u lib0=%s lib1=%s\n", status, libraries.count, libraries.names[0], libraries.names[1]);
    arena_size = (high - low + PAGE - 1) & ~(size_t)(PAGE - 1);
    arena = mmap(NULL, arena_size, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (arena == MAP_FAILED) return 2;
    status = pw_prx_elf_load(bytes, (size_t)size, (uintptr_t)arena - low, map, protect, resolve, NULL, &image);
    printf("load=%d segments=%u exports=%u module_start=%d wine_main=%d dl_adopt=%d set_spawn=%d set_thread_registry=%d\n",
           status, image.segment_count, image.descriptor ? image.descriptor->count : 0, image.module_start != NULL,
           pw_prx_lookup(image.descriptor, "__wine_main") != NULL, pw_prx_lookup(image.descriptor, "pw_wine_dl_adopt") != NULL,
           pw_prx_lookup(image.descriptor, "__wine_ps5_set_spawn") != NULL,
           pw_prx_lookup(image.descriptor, "__wine_ps5_set_thread_registry") != NULL);
    for (uint32_t i = 0; i < image.segment_count; i++)
        printf("segment=%u offset=%#lx size=%#x prot=%u\n", i, (unsigned long)((uintptr_t)image.segments[i].address -
               (uintptr_t)arena), image.segments[i].size, image.segments[i].protection);
    printf("imports lib0=%u lib1=%u plain=%u module_info=%u\n", by_library[0], by_library[1], plain, module_info_imports);
    run_count = pw_prx_elf_protection_runs(asked, asked_count, (uintptr_t)arena, arena_size, PAGE, runs, MAX_RUNS);
    printf("runs=%d\n", run_count);
    for (int i = 0; i < run_count; i++)
        printf("run=%d offset=%#lx bytes=%#zx prot=%d\n", i, (unsigned long)(runs[i].address - (uintptr_t)arena),
               runs[i].bytes, runs[i].prot);
    memset(info, 0, sizeof(info));
    memcpy(info, &word, sizeof(word));
    printf("module_info=%d", pw_prx_elf_module_info(&image, "ntdll.prx", info));
    printf(" parsed=%d count=%u", pw_prx_parse_module_info(info, NULL, segments, &count), count);
    printf(" descriptor=%d same=%d\n", pw_prx_find_descriptor(segments, count, &descriptor), descriptor == image.descriptor);
    munmap(arena, arena_size);
    free(bytes);
    return status == PW_PRX_ELF_OK ? 0 : 1;
}
