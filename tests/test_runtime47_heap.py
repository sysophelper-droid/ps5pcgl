# SPDX-License-Identifier: GPL-3.0-or-later
"""Private .47 driver. Replay the SDK and Mesa changes only in scratch space."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import unittest

from tests.test_runtime47 import OFFLINE, PATCHES, ROOT, ctest, function, private_series, replay

HEAP = PATCHES / 'deathloop'
RECIPE = ROOT / 'docker/runtime/deathloop/build47.sh'
SDK = 'PS5_PayloadSDK-611893fc25ef3e138f5bc2c90d829d8b58174cd2'
ARCHIVE = ROOT / '.toolchain/radv/1ba9874f4786/sources' / (SDK + '.tar.gz')


def apply(folder, diff):
    subprocess.run(['git', 'apply', '--whitespace=error', HEAP / diff], cwd=folder, check=True,
                   env=dict(OFFLINE, GIT_CEILING_DIRECTORIES=str(folder.parent)))


class Heap47(unittest.TestCase):
    def work(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        return Path(tmp.name)

    def test_driver_only_recipe(self):
        code = RECIPE.read_text()
        subprocess.run(['bash', '-n', RECIPE], check=True)
        self.assertIn('sdk_src=$root/' + str(ARCHIVE.relative_to(ROOT)), code)
        self.assertIn('ps5steam-pc5-radv:/from:ro', code)
        self.assertIn('"$sdk_src:/sdk.tar.gz:ro"', code)
        self.assertIn('"$heap:/heap:ro"', code)
        self.assertIn('lib=$sdk/target/lib/libps5platform.a', code)
        self.assertIn('sdk=/w/PS5_Vulkan/.deps/native/ps5-payload-sdk', code)
        self.assertIn('llvm-ar rcs "$lib" mspace.o', code)
        self.assertIn('pw_dl_heap_sample', code)
        for line in code.splitlines():
            if 'docker run' in line:
                self.assertIn('--pull=never --network none', line)
        for part in code.split("bash -ec '")[1:]:
            subprocess.run(['bash', '-n'], input=part.split("'")[0], text=True, check=True)

    @unittest.skipUnless(ARCHIVE.is_file(), 'needs cached PS5_PayloadSDK sources')
    def allocator(self):
        folder = self.work()
        recipe = RECIPE.read_text()
        self.assertIn(hashlib.sha256(ARCHIVE.read_bytes()).hexdigest() + '  $sdk_src', recipe)
        with tarfile.open(ARCHIVE) as sdk:
            for name in ('malloc.c', 'mspace.c'):
                data = sdk.extractfile(SDK + '/platform/src/dlmalloc/' + name).read()
                self.assertIn(hashlib.sha256(data).hexdigest() + '  ' + name, recipe)
                (folder / name).write_bytes(data)
            sdk.extractall(folder, (m for m in sdk if m.name.startswith(SDK + '/include/freebsd/')), filter='data')
        apply(folder, 'heap-0001-mspace.patch')
        # Check the real TU with the console headers before enabling the
        # expensive reference implementation only in the host test.
        subprocess.run(['clang', '-target', 'x86_64-sie-ps5', '-nostdlibinc', '-isystem', SDK + '/include/freebsd',
                        '-fPIC', '-fno-stack-protector', '-std=c11', '-O2', '-w', '-c', 'mspace.c'],
                       cwd=folder, check=True)
        self.assertIn(b'pw_dl_heap_sample', (folder / 'mspace.o').read_bytes())
        return folder

    def test_private_platform_link(self):
        lib = ARCHIVE.parents[1] / 'radv/lib/libps5platform.a'
        search = os.pathsep.join(['/opt/homebrew/opt/llvm@18/bin', os.environ.get('PATH', '')])
        if not lib.is_file() or not all(shutil.which(x, path=search) for x in ('llvm-ar', 'llvm-nm', 'ld.lld')):
            self.skipTest('needs cached platform archive and LLVM tools')
        folder = self.allocator()
        shutil.copyfile(lib, folder / 'private.a')
        # Replay the archive operations on a scratch copy. Never invoke
        # the container launcher, network, console linker or packager.
        env = dict(OFFLINE, PATH=search)
        subprocess.run(['bash', '-ec', '''
            llvm-ar p private.a mspace.o > original.o
            llvm-nm -g --defined-only -j original.o | sort > before
            llvm-nm -g --defined-only -j mspace.o | grep -vx pw_dl_heap_sample | sort > after
            test -s before
            cmp before after
            llvm-ar rcs private.a mspace.o
            test "$(llvm-ar t private.a | grep -cx mspace.o)" = 1
            ld.lld -r -u pw_dl_heap_sample -u __wrap_malloc -u ps5_heap_stats private.a -o allocator.rel
        '''], env=env, cwd=folder, check=True)
        exports = subprocess.check_output(['llvm-nm', '-g', '--defined-only', '-j', 'allocator.rel'],
                                          env=env, cwd=folder, text=True).splitlines()
        self.assertTrue({'pw_dl_heap_sample', '__wrap_malloc', 'ps5_heap_stats', 'ps5p_heap_map',
                         'ps5p_heap_unmap', 'mspace_malloc', 'mspace_free'}.issubset(exports))

    def test_allocator_matches_mallinfo_and_releases_only_free_segments(self):
        folder = self.allocator()
        cfg = folder / 'mspace.c'
        cfg.write_text(cfg.read_text().replace('#define NO_MALLINFO 1', '#define NO_MALLINFO 0'))
        subprocess.run(['clang', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-but-set-variable',
                        '-O2', '-pthread', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                        '-I.', ROOT / 'tests/runtime47_mspace.c', '-o', 'heap'], cwd=folder, check=True)
        subprocess.run([folder / 'heap'], timeout=20, check=True)

    def mesa(self):
        work = self.work()
        replay(work, ROOT / '.local/resonant/src/mesa', '8f9fca0c4874805db31bb8ef5daa1b04a0ea2c69',
               ['src/amd', 'src/util', 'src/vulkan'], private_series('radv'))
        return work / 'src'

    def test_shader_and_pipeline_lifetimes(self):
        src = self.mesa()
        vk = src / 'amd/vulkan'
        pipeline = (vk / 'radv_pipeline.c').read_text()
        shader = (vk / 'radv_shader.c').read_text()
        cache = (vk / 'radv_pipeline_cache.c').read_text()
        build = function(shader, 'VkResult\nradv_shader_create_uncached(')
        finish = function(cache, 'static void\nradv_shader_destroy(')
        self.assertLess(build.index('if (!radv_shader_upload'), build.index('pw_dl_add(DL_SHADERS'))
        self.assertLess(build.index('pw_dl_add(DL_SHADERS'), build.index('*out_shader = shader;'))
        self.assertIn('.destroy = radv_shader_destroy', cache)
        for name, kind in [('graphics', 'GRAPHICS'), ('graphics', 'GRAPHICS_LIB'),
                           ('compute', 'COMPUTE'), ('rt', 'RAY_TRACING')]:
            code = (vk / ('radv_pipeline_' + name + '.c')).read_text()
            size = 'ma.size' if name == 'rt' else 'sizeof(*pipeline)'
            self.assertIn(f'RADV_PIPELINE_{kind}, {size});', code)
            self.assertIn('radv_pipeline_destroy(device,', code)
        # Shared shader: a pipeline destruction must not count as final unref.
        ctest(f'#define __PROSPERO__ 1\n#include "{src}/util/pw_dl_live.h"\n' + r'''
#include <stddef.h>
#include <assert.h>
#include <pthread.h>
uint64_t pw_dl_live[DL_FIELDS];
struct radv_shader {uint32_t code_size;size_t dl_bytes,dl_debug;};
struct radv_shader_binary_legacy {int type,ir_size,disasm_size,stats_size,debug_info_size;};
enum {RADV_BINARY_TYPE_RTLD=1};
static void create(struct radv_shader *shader,const struct radv_shader_binary_legacy *binary){
''' + build[build.index('   shader->dl_bytes ='):build.index('   *out_shader = shader;')] + r'''
}
static void destroy(struct radv_shader *shader){
''' + finish[finish.index('   if (shader->dl_bytes)'):finish.index('   free(shader->code);')] + r'''
}
struct radv_pipeline {size_t dl_bytes;};
static void begin(struct radv_pipeline *pipeline,size_t bytes){
''' + pipeline[pipeline.index('   pipeline->dl_bytes ='):pipeline.index('\n}', pipeline.index('   pipeline->dl_bytes ='))] + r'''
}
static void end(struct radv_pipeline *pipeline){
''' + pipeline[pipeline.index('   pw_dl_add(DL_PIPE_BYTES, -'):pipeline.index('   vk_free2(&device->vk.alloc, allocator, pipeline);')] + r'''
}
static void *load(void *unused){
    (void)unused;
    for(int i=0;i<5000;i++){
        struct radv_pipeline p,q;
        struct radv_shader s={.code_size=8192};
        begin(&p,400);begin(&q,440);create(&s,&(struct radv_shader_binary_legacy){0});
        end(&q);end(&p);destroy(&s);
    }
    return NULL;
}
int main(void){
    struct radv_pipeline p,q;
    struct radv_shader s={.code_size=32768};
    destroy(&(struct radv_shader){0});
    begin(&p,144);begin(&q,224);
    create(&s,&(struct radv_shader_binary_legacy){0,1,2,3,4});
    assert(pw_dl_get(DL_PIPES)==2&&pw_dl_get(DL_PIPE_BYTES)==368);
    end(&q);
    assert(pw_dl_get(DL_PIPES)==1&&pw_dl_get(DL_PIPE_BYTES)==144);
    assert(pw_dl_get(DL_SHADERS)==1&&pw_dl_get(DL_CODE)==32768);
    assert(pw_dl_get(DL_SHADER_BYTES)==32768+sizeof(s)&&pw_dl_get(DL_DEBUG)==10);
    destroy(&s);end(&p);
    pthread_t ts[4];
    for(int i=0;i<4;i++)assert(!pthread_create(&ts[i],NULL,load,NULL));
    for(int i=0;i<4;i++)assert(!pthread_join(ts[i],NULL));
    for(int i=0;i<DL_FIELDS;i++)assert(!pw_dl_get(i));
}
''')

    def test_compiler_arenas(self):
        src = self.mesa()
        header = f'#define __PROSPERO__ 1\n#include "{src}/util/pw_dl_live.h"\nuint64_t pw_dl_live[DL_FIELDS];\n'
        r = (src / 'util/ralloc.c').read_text()
        ctest(header + r'''
#include <assert.h>
#include <stddef.h>
#include <stdalign.h>
#include <stdlib.h>
#include <string.h>
#define unlikely(x) (x)
#define likely(x) (x)
#define align64(n,a) (((n)+(a)-1)&~((a)-1))
void *ralloc_size(const void*,size_t);
''' + r[r.index('#define CANARY'):r.index('void *\nreralloc_size(')] +
              function(r, 'void\nralloc_free(') + function(r, 'static void\nunlink_block(') +
              function(r, 'static void\nunsafe_free(') + r'''
int main(void){
    void *p=ralloc_context(NULL),*q=ralloc_size(p,4000);
    assert(!pw_dl_get(DL_RALLOC));
    q=resize(q,4096);assert(pw_dl_get(DL_RALLOC)==4096);
    assert(rzalloc_size(q,32768));q=resize(q,12000);
    assert(pw_dl_get(DL_RALLOC)==44768);
    q=resize(q,1);assert(q&&pw_dl_get(DL_RALLOC)==32768);
    ralloc_free(p);assert(!pw_dl_get(DL_RALLOC));
}
''')
        aco = (src / 'amd/compiler/aco_util.h').read_text()
        body = header + r'''
#include <cstdlib>
#include <utility>
#include <cassert>
#define MAX2(x,y) ((x)>(y)?(x):(y))
#define align(n,a) (((n)+(a)-1)&~((a)-1))
''' + function(aco, 'class monotonic_buffer_resource final') + r''';
int main(){
    {
        monotonic_buffer_resource a;
        assert(pw_dl_get(DL_ACO)==4096);
        a.allocate(3000,8);a.allocate(5000,8);
        assert(pw_dl_get(DL_ACO)==12288);
        a.release_reallocate();assert(pw_dl_get(DL_ACO)==8192);
        monotonic_buffer_resource b(std::move(a));
        b.allocate(32000,8);b.release();assert(pw_dl_get(DL_ACO)==12288);
    }
    assert(!pw_dl_get(DL_ACO));
}
'''
        subprocess.run(['clang++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-x', 'c++', '-', '-o', src / 'aco'], text=True, input=body, check=True)
        subprocess.run([src / 'aco'], check=True, timeout=10)

    def test_command_stream_reset_and_failed_growth(self):
        src = self.mesa()
        ws = src / 'amd/vulkan/winsys/ps5'
        h = (ws / 'radv_ps5_winsys.h').read_text()
        c = (ws / 'radv_ps5_cs.c').read_text()
        ctest(f'#define __PROSPERO__ 1\n#include "{src}/util/pw_dl_live.h"\n' + r'''
#include <stdlib.h>
#include <stdbool.h>
#include <assert.h>
uint64_t pw_dl_live[DL_FIELDS];
struct ac_cmdbuf {uint32_t *buf,max_dw,cdw,reserved_dw;};
enum amd_ip_type {GFX};
typedef enum {VK_SUCCESS,VK_ERROR_OUT_OF_HOST_MEMORY} VkResult;
#define radeon_winsys radv_ps5_winsys
#define radv_ps5_winsys(rws) (rws)
#define MIN2(a,b) ((a)<(b)?(a):(b))
#define MAX2(a,b) ((a)>(b)?(a):(b))
''' + function(h, 'struct radv_ps5_cs_chunk {') + r''';
struct util_dynarray {struct radv_ps5_cs_chunk v[16];unsigned n;};
#define util_dynarray_init(a,ctx) ((a)->n=0)
#define util_dynarray_grow(a,T,nr) (&(a)->v[(a)->n++])
#define util_dynarray_foreach(a,T,p) for(T *p=(a)->v;p<(a)->v+(a)->n;p++)
#define util_dynarray_clear(a) ((a)->n=0)
#define util_dynarray_pop(a,T) ((a)->v[--(a)->n])
#define util_dynarray_fini(a) assert(!(a)->n)
static int fail;
#define malloc(n) (fail?NULL:malloc(n))
''' + h[h.index('struct radv_ps5_cs {'):h.index("/* RADV's queues per IP type")] +
              c[c.index('#define RADV_PS5_CS_INITIAL_DW'):c.index('static enum radeon_bo_domain')] +
              function(c, 'static void\nradv_ps5_cs_grow(') +
              function(c, 'static void\nradv_ps5_cs_reset(') + r'''
int main(void){
    fail=1;
    assert(!radv_ps5_cs_create(NULL,GFX,0)&&!pw_dl_get(DL_CS));
    fail=0;
    struct ac_cmdbuf *cs=radv_ps5_cs_create(NULL,GFX,0);
    assert(cs&&pw_dl_get(DL_CS)==81920);
    radv_ps5_cs_grow(cs,1);radv_ps5_cs_grow(cs,1);
    assert(pw_dl_get(DL_CS)==7*81920);
    fail=1;radv_ps5_cs_grow(cs,1);
    assert(pw_dl_get(DL_CS)==7*81920&&radv_ps5_cs(cs)->status==VK_ERROR_OUT_OF_HOST_MEMORY);
    radv_ps5_cs_reset(cs);radv_ps5_cs_reset(cs);
    assert(pw_dl_get(DL_CS)==4*81920);
    radv_ps5_cs_destroy(cs);
    assert(!pw_dl_get(DL_CS));
}
''')
