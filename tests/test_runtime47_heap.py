# SPDX-License-Identifier: GPL-3.0-or-later
"""Private .47 driver. Replay the SDK and Mesa changes only in scratch space."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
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
        self.assertIn('llvm-nm -u -j original.o | sort -u > imports', code)
        self.assertIn('llvm-nm -u -j mspace.o | sort -u | cmp imports - || exit 2', code)
        patch = (HEAP / 'heap-0001-mspace.patch').read_text()
        for line in ('+#define USE_SPIN_LOCKS 1', '+#define MMAP_CLEARS 1', '+static MLOCK_T dl_lock;'):
            self.assertIn(line, patch)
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

    def test_runtime_allocator_imports(self):
        # The host native archive below is 611893f. It uses pthreads.
        # Compare with the 95c08f2 runtime import set here. build47.sh
        # independently compares both actual objects in the runtime SDK.
        search = os.pathsep.join(['/opt/homebrew/opt/llvm@18/bin', os.environ.get('PATH', '')])
        nm = shutil.which('llvm-nm', path=search)
        if not nm:
            self.skipTest('needs llvm-nm')
        folder = self.allocator()
        stock = {'__error', 'abort', 'memcpy', 'memset', 'ps5p_heap_map', 'ps5p_heap_unmap',
                 'sched_yield', 'time'}
        imports = subprocess.check_output([nm, '-u', '-j', folder / 'mspace.o'], text=True).splitlines()
        self.assertEqual(set(imports), stock)

    def test_winsys_object_imports(self):
        # The local Mesa cache has the driver tree but omits src/c11.
        # Use the native Mesa export's two portability headers for both
        # sides. The linked PRX check runs separately in release.Inputs.
        search = os.pathsep.join(['/opt/homebrew/opt/llvm@18/bin', os.environ.get('PATH', '')])
        nm, linker = (shutil.which(x, path=search) for x in ('llvm-nm', 'ld.lld'))
        native = next(ARCHIVE.parent.glob('PS5_Mesa-1ba9874f4786*.tar.gz'), None)
        platform = ARCHIVE.parents[1] / 'radv'
        if not (nm and linker and native and (platform / 'lib/libps5platform.a').is_file()):
            self.skipTest('needs native Mesa export and LLVM tools')
        python = next((p for p in (sys.executable, '/usr/bin/python3', shutil.which('python3'))
                       if p and Path(p).is_file() and not subprocess.run(
                           [p, '-c', 'import yaml'], stderr=subprocess.DEVNULL).returncode), None)
        if not python:
            self.skipTest('Mesa format generator needs PyYAML')

        folder = self.allocator()
        series = private_series('radv')
        self.assertTrue(series[-1].name.startswith('radv-0026-'))
        replay(folder, ROOT / '.local/resonant/src/mesa', '8f9fca0c4874805db31bb8ef5daa1b04a0ea2c69',
               ['include', 'src/amd', 'src/util', 'src/vulkan'], series[:-1])
        src = folder / 'src'
        (src / 'c11').mkdir()
        with tarfile.open(native) as mesa:
            for name in ('threads.h', 'time.h'):
                member = native.name.removesuffix('.tar.gz') + '/src/c11/' + name
                (src / 'c11' / name).write_bytes(mesa.extractfile(member).read())

        def generate(directory, output, script, *args):
            with (src / output).open('wb') as out:
                subprocess.run([python, script, *args], cwd=src / directory, stdout=out, check=True, env=OFFLINE)

        generate('util/format', 'util/format/u_format_gen.h', 'u_format_table.py', 'u_format.yaml', '--enums')
        registers = 'gfx6 gfx7 gfx8 gfx81 gfx9 gfx940 gfx10 gfx103 gfx11 gfx115 gfx12 pkt3 ' \
                    'gfx10-rsrc gfx11-rsrc gfx12-rsrc registers-manually-defined'
        generate('amd/registers', 'amdgfxregs.h', 'makeregheader.py',
                 *(reg + '.json' for reg in registers.split()), '--sort', 'address', '--guard', 'AMDGFXREGS_H')
        for gen in ('gfx11', 'gfx12'):
            generate('amd/packets', 'amd_cp_packets_' + gen + '.h', 'parse_cp_pm4_table_data_json.py',
                     'cp_pm4_table_data_gfx11.json', 'pm4_it_opcodes_gfx11.h',
                     'cp_pm4_table_data_gfx12.json', 'pm4_it_opcodes_gfx12.h', gen, 'packets_h')

        def imports():
            flags = ['clang', '-target', 'x86_64-sie-ps5', '-nostdlibinc', '-isystem', SDK + '/include/freebsd',
                     '-Iinclude', '-Isrc', '-Isrc/vulkan/runtime', '-Isrc/amd/common', '-Isrc/amd',
                     '-Isrc/amd/vulkan', '-I', platform / 'include', '-D__PROSPERO__', '-DRADV_PS5', '-DNDEBUG',
                     '-DHAVE_PTHREAD=1', '-DHAVE_TIMESPEC_GET=1', '-DHAVE_STRUCT_TIMESPEC=1',
                     '-DHAVE_FUNC_ATTRIBUTE_PACKED=1', '-fno-stack-protector', '-fPIC', '-O2', '-std=gnu11']
            objects = []
            for name in ('cs', 'bo', 'platform'):
                obj = name + '.o'
                subprocess.run([*flags, '-c', 'src/amd/vulkan/winsys/ps5/radv_ps5_' + name + '.c', '-o', obj],
                               cwd=folder, check=True)
                objects.append(obj)
            subprocess.run([linker, '-r', *objects, 'mspace.o', platform / 'lib/libps5platform.a',
                            '-o', 'winsys.rel'], cwd=folder, check=True)
            return set(subprocess.check_output([nm, '-u', '-j', 'winsys.rel'], cwd=folder, text=True).splitlines())

        before = imports()
        apply(folder, series[-1].name)
        # getenv was already used by the stock queue initialisation.
        self.assertIn('getenv("PW_SYSCALL_STATS")', (src / 'amd/vulkan/winsys/ps5/radv_ps5_winsys.c').read_text())
        self.assertFalse(imports() - before - {'getenv'})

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
        graphics = (vk / 'radv_pipeline_graphics.c').read_text()
        self.assertIn('pw_dl_add(DL_GPL_MODULES, dl_stage_bytes(gfx_pipeline_lib));', graphics)
        self.assertLess(graphics.index('pw_dl_add(DL_GPL_MODULES, -dl_stage_bytes(pipeline));'),
                        graphics.index('ralloc_free(pipeline->mem_ctx);'))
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
struct vk_shader_module {size_t size;};
struct stage {struct vk_shader_module *module;};
struct radv_graphics_lib_pipeline {unsigned stage_count;struct stage *stages;};
#define vk_shader_module_from_handle(h) (h)
''' + function(graphics, 'static int64_t\ndl_stage_bytes(') + r'''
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
    struct vk_shader_module m={4096};
    struct stage stages[]={{&m},{NULL},{&m}};
    struct radv_graphics_lib_pipeline lib={3,stages};
    assert(dl_stage_bytes(&lib)==2*(4096+sizeof(m)));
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
        vk = src / 'amd/vulkan'
        cmd = (vk / 'radv_cmd_buffer.c').read_text()
        begin = function(cmd, 'radv_BeginCommandBuffer(')
        self.assertLess(begin.index('vk_command_buffer_begin('), begin.index('radv_ps5_cs_begin('))
        self.assertLess(begin.index('radv_ps5_cs_begin('), begin.index('radv_init_default_state('))
        self.assertIn('return VK_ERROR_OUT_OF_HOST_MEMORY;', begin)
        self.assertIn('true, &cmd_buffer->cs);', cmd)
        self.assertIn('radv_ps5_cs_create_pooled(ws, ip_type, is_secondary)', (vk / 'radv_cs.c').read_text())
        self.assertIn('radv_reset_cmd_stream(device, cs);', function(cmd, 'static void\nradv_reset_cmd_buffer('))
        winsys = (ws / 'radv_ps5_winsys.c').read_text()
        self.assertIn('pw_dl_cs_trim(1);', winsys)
        self.assertIn('getenv("PW_DEATHLOOP_CS")', winsys)
        self.assertIn('ws->pool_cs = !pool_cs || !strcmp(pool_cs, "1");', winsys)
        pool = (src / 'vulkan/runtime/vk_command_pool.c').read_text()
        self.assertIn('vk_command_pool_trim(pool, 0);', function(pool, 'vk_common_ResetCommandPool('))
        real = (h[h.index('struct radv_ps5_cs {'):h.index("/* RADV's queues per IP type")] +
                c[c.index('#define RADV_PS5_CS_INITIAL_DW'):c.index('static enum radeon_bo_domain')] +
                c[c.index('static uint32_t\ndl_cs_class('):c.index('static void\nradv_ps5_cs_emit_nops(')] +
                c[c.index('static uint64_t\ndl_cs_recent('):c.index('static bool\nradv_ps5_cs_chain(')] +
                c[c.index('static uint32_t\nradv_ps5_cs_words('):c.index('static void\nradv_ps5_cs_execute_ib(')] +
                function(pool, 'void\nvk_command_pool_trim('))
        harness = (ROOT / 'tests/runtime47_cs.c').read_text()
        ctest(f'#define __PROSPERO__ 1\n#include "{src}/util/pw_dl_live.h"\n' +
              harness.replace('/* chunk */', function(h, 'struct radv_ps5_cs_chunk {') + ';')
              .replace('/* implementation */', real))
