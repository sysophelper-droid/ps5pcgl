#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual 1307 functions with a small host VM and signal harness."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

HERE=Path(__file__).resolve().parent
PATCH=next((HERE.parent/'runtime').glob('1307-*.patch'))

def section(src, start, end):
    i=src.index(start)
    return src[i:src.index(end,i)]

def check(wine):
    with tempfile.TemporaryDirectory() as work:
        root=Path(work)
        unix=Path('dlls/ntdll/unix')
        (root/unix).mkdir(parents=True)
        for name in ('signal_x86_64.c','virtual.c','unix_private.h','pw_debug_regs.h','pw_wine_vm.h'):
            shutil.copyfile(wine/unix/name,root/unix/name)
        def run(*cmd):
            subprocess.run(cmd,cwd=root,check=True)
        run('git','init','-q')
        run('git','apply','--check','--verbose',PATCH)
        run('git','apply',PATCH)
        signal=(root/unix/'signal_x86_64.c').read_text()
        vm=(root/unix/'virtual.c').read_text()
        assert vm.count('getenv( "PW_DEBUG_REGS" )')==1
        assert 'if (!pw_debug_regs_enabled || !amd64_data) return;' in signal
        assert 'if (sw_exec_bp_any())' in section(signal,'case TRAP_x86_BPTFLT:', '/* fall through */\n    default:\n        rec.ExceptionCode = EXCEPTION_BREAKPOINT;')
        assert 'signal_bp_forget(' in section(vm,'static void delete_view(', 'static void register_view(')
        assert 'watch_page_invalidate_range(' in section(vm,'static NTSTATUS decommit_pages(', '    set_page_vprot_bits( base, size, 0, VPROT_COMMITTED );')
        assert 'free_xol_slot( data )' in vm
        lock=section(vm,'void virtual_bp_enter(', 'BOOL virtual_bp_patch(')
        assert 'server_enter_uninterrupted_section' not in lock and 'mutex_lock( &virtual_mutex )' in lock
        assert 'hw_exec_step_generation = generation' in section(signal,'case TRAP_x86_BPTFLT:', '/* fall through */\n    default:\n        rec.ExceptionCode = EXCEPTION_BREAKPOINT;')
        wow=section(signal,'NTSTATUS get_thread_wow64_context(', '    if (!(wow_frame = get_cpu_area')
        after=wow.split('if (ret || !self) return ret;')[1].split('if (!(needed_flags')[0]
        # Include the post-server branch verbatim, so a stale context write is observable.
        pieces=[
            section(vm,'void virtual_bp_enter(', 'void *virtual_watch_get_alias('),
            section(signal,'static inline unsigned int hw_bp_dr7_mode(', '/* The instruction at fault_rip'),
            section(signal,'static void hw_bp_promote_exec_page(', 'static int hw_x86_modrm_len_ext('),
            section(signal,'static void hw_bp_sync(', 'static BYTE hw_exec_match_mask('),
            section(vm,'struct watch_page\n','static int watch_page_prot_mask('),
            section(vm,'static void watch_page_invalidate_range( const void *base, size_t size, BOOL decommit )\n{','static char *watch_alias_pool_base;'),
            section(vm,'void *virtual_watch_get_alias(', 'static int get_host_page_unix_prot('),
            section(vm,'static char *xol_pool_base;', 'static unsigned int xol_loop_next;'),
            section(vm,'void *virtual_alloc_xol_slot(', 'void *virtual_alloc_xol_loop_slot('),
            section(vm,'static unsigned int subpage_step_slot(', '/*******'),
            'static void wow(struct regs *amd64_data, struct context *context, unsigned int needed_flags){'+after+'}',
        ]
        (root/'extracted.h').write_text('\n'.join(pieces))
        run('cc','-std=gnu11','-D__PROSPERO__','-I.', '-I'+str(unix),'-fsanitize=address,undefined',
            HERE/'wine_test.c','-o','wine_test')
        run('./wine_test')

if __name__=='__main__':
    check(Path(sys.argv[1]).resolve())
