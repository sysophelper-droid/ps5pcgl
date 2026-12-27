# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline privacy boundary checks, including on hosts with no loopback sockets."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import native_app
import leak_scan


class OnlinePrivacy(unittest.TestCase):
    def test_cloud_and_lan_exclude_sessions_but_preserve_ordinary_files(self):
        # Exercise the actual Cloud mapping and backup gates and both HTTP / FTP tree parsers.
        code = r'''
#include "steam_cloud.c"
#include "lan_fs.h"
#include <assert.h>
int main(void){
    static const char *names[]={"steam-online","online.account","online-session.txt","online-session.next.txt",
        ".online-session.txt.new","online-launch.txt","steam-host.ready.say","steam-host.ready.answer",
        "steam-host.ready.ask","loginusers.vdf","OnLine.Account.old","ONLINE-LAUNCH.tmp"};
    for(unsigned i=0;i<sizeof(names)/sizeof(*names);++i){
        char path[300];snprintf(path,sizeof(path),"Game/Sub/%s",names[i]);
        assert(!lan_fs_tree_path(1,path)&&!lan_fs_tree_path(0,path));
        assert(!lan_fs_visible_name(1,names[i],strlen(names[i])));
        assert(reserved_cloud_path(BASE_GAME,path)&&reserved_cloud_path(BASE_PREFIX,path));
        Item it={.rel=path};char out[512];
        assert(backup_target(NULL,"local",&it,out,sizeof(out))<0);
    }
    const char *files[]={"Game/steam_appid.txt","Game/steam_settings/config.ini","Game/ps5pcgl/local.vdf"};
    for(unsigned i=0;i<3;i++){
        assert(lan_fs_game_destination(files[i])&&lan_fs_tree_path(0,files[i]));
        assert(!reserved_cloud_path(BASE_PREFIX,files[i]));
        assert(reserved_cloud_path(BASE_GAME,files[i])==(i!=2));
    }
    assert(reserved_cloud_path(BASE_PREFIX,"drive_c/Program Files (x86)/Steam/steamapps/common/.pw-symlinks"));
    assert(reserved_cloud_path(BASE_PREFIX,"drive_c/Program Files (x86)/Steam/steamapps/common/Fixture/save.sav"));
    assert(reserved_cloud_path(BASE_PREFIX,"drive_c/ps5pcgl/online-session.txt"));
    assert(reserved_cloud_path(BASE_PREFIX,"drive_c/users/prospero/AppData/Local/Steam/anything"));
    assert(!reserved_cloud_path(BASE_PREFIX,"drive_c/users/prospero/Saved Games/test.sav"));
    assert(!lan_fs_tree_path(1,"Game/Steam-Online/client/config"));
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'private'
            subprocess.run(['clang', '-std=gnu11', '-O1', '-Werror', '-ffunction-sections', '-fdata-sections',
                            '-I', ROOT / 'src', '-I', ROOT / '.toolchain/mbedtls-3.6.7/include',
                            '-DMBEDTLS_CONFIG_FILE="tls_config.h"', '-x', 'c', '-', ROOT / 'src/lan_fs.c',
                            ROOT / 'src/storage_targets.c', ROOT / 'src/memory_budget.c',
                            '-Wl,-dead_strip' if sys.platform == 'darwin' else '-Wl,--gc-sections', '-o', exe],
                           input=code, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_global_signout_in_both_guides(self):
        for path, action in [('docs/STEAM_ONLINE.md', 'Wyloguj się zewsząd'),
                             ('docs/en/STEAM_ONLINE.md', 'Sign out everywhere')]:
            text = (ROOT / path).read_text()
            self.assertIn(action, text)
            self.assertIn('6639-EB3C-EC79-FF60', text)

    def test_leak_scan_and_log_sinks(self):
        for name in ['online.account', 'online-session.txt', 'online-session.next.txt', 'online-launch.txt',
                     'loginusers.vdf', 'steam-host.ready.say', 'steam-host.ready.ask', 'steam-host.ready.answer']:
            self.assertTrue(leak_scan.scan('fixture/' + name, []), name)
        files = [ROOT / 'src/steam_online_app.c', ROOT / 'src/steam_online_store.c', *list((ROOT / 'steam_online').glob('*.c'))]
        for file in files:
            self.assertNotRegex(file.read_text(), r'\b(diag_emit|puts|printf|fprintf|syslog)\s*\(', file)
        for file in ['game_preset.c', 'issue_report.c', 'lan_ftp.c', 'lan_web.c']:
            self.assertNotRegex((ROOT / 'src' / file).read_text(), r'\b(SoAccount|SoSocial|steam_panel|online\.account)\b')

    def test_package_pins_and_separate_presence(self):
        self.assertIn('steam_native.c', native_app.PRESENCE_SOURCES)
        self.assertFalse(any('online' in source for source in native_app.PRESENCE_SOURCES))
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            (tmp / 'steam-online').mkdir()
            (tmp / 'app').mkdir()
            for name in native_app.ONLINE_HOSTS:
                (tmp / name).write_bytes(b'invalid')
            with patch.object(native_app.ps5, 'BUILD', tmp), patch.object(native_app.ps5, 'run'):
                with self.assertRaisesRegex(RuntimeError, 'digest mismatch'):
                    native_app.stage_online(tmp / 'app')
            self.assertFalse(list((tmp / 'app').rglob('*.exe')))
        self.assertEqual(len(re.findall(r'"[0-9a-f]{64}"', (ROOT / 'steam_online/client.c').read_text().split('host_sha[]={')[1].split('};')[0])), 2)
