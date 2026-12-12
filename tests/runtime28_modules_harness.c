/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for runtime 0.2.0-ps5steam.28 (tests/test_runtime28.py, ASan/UBSan): the fork's user-space loader core
 * (src/pw_prx_elf.c, fork 0098) takes the packaged Wine Unix modules as pw_child.elf now does on the console: each
 * "<name>.prx" (the build's plaintext container) back into its ELF, loaded into host memory, ntdll first; an import
 * whose library is a Wine module the harness holds resolves against that module's export table (the sibling loaded
 * first from the same directory when it is not held yet), a system library's import gets a fake address.
 *   harness dump <container> <out.elf>     the reconstructed ELF, for a byte comparison with ntdll.prx.elf
 *   harness load <dir> <name>...           one line per module, numbers and Wine's module names only */
#include "src/pw_prx_elf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

enum { PAGE = 0x4000, DEPTH = 4 };
typedef struct Load {
    uint8_t *arena;
    size_t arena_size;
    PwPrxElfLibraries libraries;
    unsigned by_module, module_unresolved, system;
} Load;
static PwPrxElfRegistry registry;
static const char *directory;

static uint8_t *read_all(const char *path, size_t *size)
{
    FILE *file = fopen(path, "rb");
    uint8_t *bytes = NULL;
    long length;
    if (!file) return NULL;
    if (!fseek(file, 0, SEEK_END) && (length = ftell(file)) > 0 && !fseek(file, 0, SEEK_SET) &&
        (bytes = malloc((size_t)length)) && fread(bytes, 1, (size_t)length, file) == (size_t)length)
        *size = (size_t)length;
    else { free(bytes); bytes = NULL; }
    fclose(file);
    return bytes;
}

static uint8_t *elf_of(const char *path, size_t *size)
{
    size_t container_size = 0;
    uint8_t *container = read_all(path, &container_size), *elf = NULL;
    if (!container) return NULL;
    if (pw_prx_elf_from_self(container, container_size, NULL, 0, size) != PW_PRX_ELF_OK || !(elf = malloc(*size)) ||
        pw_prx_elf_from_self(container, container_size, elf, *size, size) != PW_PRX_ELF_OK) {
        free(elf);
        elf = NULL;
    }
    free(container);
    return elf;
}

static void *map(void *opaque, uintptr_t address, size_t bytes, int prot)
{
    Load *load = opaque;
    (void)prot;
    if (address < (uintptr_t)load->arena || bytes > load->arena_size ||
        address - (uintptr_t)load->arena > load->arena_size - bytes)
        return NULL;
    return (void *)address;
}
static int protect(void *opaque, uintptr_t address, size_t bytes, int prot)
{
    (void)opaque; (void)address; (void)bytes; (void)prot;
    return 0;
}
static uintptr_t resolve(void *opaque, const char *name, const char *library)
{
    Load *load = opaque;
    int index = library ? pw_prx_elf_library_index(library) : -1;
    const char *wanted = index >= 0 && index < PW_PRX_ELF_MAX_LIBRARIES ? load->libraries.names[index] : "";
    PwPrxElfModule *module = wanted[0] ? pw_prx_elf_registry_library(&registry, wanted) : NULL;
    uintptr_t address;
    if (module) {
        if ((address = pw_prx_elf_export(&module->image, name))) { load->by_module++; return address; }
        load->module_unresolved++;
        return 0x20;   /* counted; the load goes on, as the console's stub does */
    }
    load->system++;
    return 0x1000 + (uintptr_t)(index < 0 ? 0 : index);
}

static int load_module(const char *name, int depth);

static void load_siblings(const PwPrxElfLibraries *libraries, int depth)
{
    char path[1024];
    for (unsigned i = 0; i < PW_PRX_ELF_MAX_LIBRARIES; i++) {
        const char *library = libraries->names[i];
        FILE *file;
        if (!library[0] || !strncmp(library, "libkernel", 9) || !strncmp(library, "libSce", 6) ||
            pw_prx_elf_registry_library(&registry, library) || depth >= DEPTH)
            continue;
        snprintf(path, sizeof(path), "%s/%s.prx", directory, library);
        if (!(file = fopen(path, "rb"))) continue;
        fclose(file);
        printf("needs %s\n", library);
        (void)load_module(library, depth + 1);
    }
}

static int load_module(const char *name, int depth)
{
    char path[1024];
    Load load;
    PwPrxElfImage image;
    PwPrxElfModule *module;
    uintptr_t low = 0, high = 0;
    size_t size = 0;
    uint8_t *elf;
    int status;

    snprintf(path, sizeof(path), "%s/%s.prx", directory, name);
    if (pw_prx_elf_registry_path(&registry, path)) return 0;
    memset(&load, 0, sizeof(load));
    if (!(elf = elf_of(path, &size))) { printf("module=%s container=refused\n", name); return 1; }
    if (pw_prx_elf_span(elf, size, &low, &high) != PW_PRX_ELF_OK) { free(elf); return 1; }
    (void)pw_prx_elf_libraries(elf, size, &load.libraries);
    load_siblings(&load.libraries, depth);
    load.arena_size = (high - (low & ~(uintptr_t)(PAGE - 1)) + PAGE - 1) & ~(size_t)(PAGE - 1);
    load.arena = mmap(NULL, load.arena_size, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (load.arena == MAP_FAILED) { free(elf); return 1; }
    status = pw_prx_elf_load(elf, size, (uintptr_t)load.arena - (low & ~(uintptr_t)(PAGE - 1)), map, protect,
                             resolve, &load, &image);
    free(elf);
    module = status == PW_PRX_ELF_OK ? pw_prx_elf_registry_add(&registry, path, &image) : NULL;
    printf("module=%s load=%d segments=%u symbols=%u by_module=%u module_unresolved=%u system=%u exports=%u "
           "module_start=%d handle=%#x\n", name, status, image.segment_count, image.symbol_count, load.by_module,
           load.module_unresolved, load.system, image.descriptor ? image.descriptor->count : 0,
           image.module_start != NULL, module ? (unsigned)module->handle : 0u);
    return status == PW_PRX_ELF_OK && module ? 0 : 1;   /* the arena stays mapped: later modules import from it */
}

int main(int argc, char **argv)
{
    int failed = 0;
    if (argc == 4 && !strcmp(argv[1], "dump")) {
        size_t size = 0;
        uint8_t *elf = elf_of(argv[2], &size);
        FILE *out = elf ? fopen(argv[3], "wb") : NULL;
        int ok = out && fwrite(elf, 1, size, out) == size;
        if (out) fclose(out);
        free(elf);
        printf("dump=%d size=%zu\n", ok, size);
        return ok ? 0 : 1;
    }
    if (argc < 4 || strcmp(argv[1], "load")) return 2;
    directory = argv[2];
    for (int i = 3; i < argc; i++) failed += load_module(argv[i], 0);
    printf("held=%u failed=%d\n", registry.count, failed);
    return failed ? 1 : 0;
}
