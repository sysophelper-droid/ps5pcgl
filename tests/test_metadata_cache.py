import ctypes
import errno
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
import zlib
ROOT=Path(__file__).resolve().parent.parent
class App(ctypes.Structure):
    _fields_=[('appid',ctypes.c_uint32),('app_type',ctypes.c_int),('has_playtime',ctypes.c_int),('playtime_minutes',ctypes.c_uint32),('name',ctypes.c_char*257),('source_type',ctypes.c_char*49),('entitlement',ctypes.c_uint8)]
class Snapshot(ctypes.Structure):
    _fields_=[('apps',ctypes.POINTER(App)),('count',ctypes.c_uint32),('packages',ctypes.c_uint32),('counts',ctypes.c_uint32*6),('missing_names',ctypes.c_uint32),('show_playtime',ctypes.c_int),('playtime_ready',ctypes.c_int),('playtime_counts',ctypes.c_uint32*3),('synchronized_at',ctypes.c_uint64),('playtime_sync',ctypes.c_uint64),('updated_at',ctypes.c_uint64),('family_unavailable',ctypes.c_int),('family_allowed_count',ctypes.c_uint32),('family_allowed',ctypes.POINTER(ctypes.c_uint32))]
class MetadataCacheTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();d=Path(cls.tmp.name)
        (d/'helper.c').write_text('#include "metadata_cache.h"\n#include <errno.h>\n#include <stdlib.h>\nstatic int stage;int metadata_cache_checkpoint(int n){if(n==stage){errno=ENOSPC;return -1;}return 0;}void fail_stage(int n){stage=n;}void release_snapshot(MetadataSnapshot *s){metadata_cache_release(s);}\n')
        subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-DMETADATA_CACHE_TEST','-dynamiclib','-I',str(ROOT/'src'),str(ROOT/'src/metadata_cache.c'),str(ROOT/'src/memory_budget.c'),str(ROOT/'src/settings_platform.c'),str(d/'helper.c'),'-o',str(d/'cache.dylib')],check=True)
        cls.lib=ctypes.CDLL(str(d/'cache.dylib'),use_errno=True)
        for name in ['metadata_cache_load','metadata_cache_save']:getattr(cls.lib,name).argtypes=[ctypes.c_char_p,ctypes.c_char_p,ctypes.c_char_p,ctypes.POINTER(Snapshot)]
        cls.lib.metadata_cache_clear.argtypes=[ctypes.c_char_p];cls.lib.metadata_cache_clear_provider.argtypes=[ctypes.c_char_p,ctypes.c_uint]
        for name in ['metadata_cache_load_provider','metadata_cache_save_provider']:getattr(cls.lib,name).argtypes=[ctypes.c_char_p,ctypes.c_uint,ctypes.c_char_p,ctypes.c_char_p,ctypes.POINTER(Snapshot)]
        cls.lib.release_snapshot.argtypes=[ctypes.POINTER(Snapshot)]
    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()
    def setUp(self):
        self.work=tempfile.TemporaryDirectory();self.d=Path(self.work.name);self.d.chmod(0o700);self.path=os.fsencode(self.d);self.owner=b'76561198000000001';self.binding=b'a'*64;self.lib.fail_stage(0)
    def tearDown(self):self.work.cleanup()
    def data(self,count=3,updated=1792705000):
        apps=(App*max(1,count))();s=Snapshot();s.apps=apps;s.count=count;s.packages=1 if count else 0;s.show_playtime=s.playtime_ready=1;s.synchronized_at=1792700000;s.playtime_sync=1792704000;s.updated_at=updated
        for i in range(count):
            a=apps[i];a.appid=i+1;a.app_type=i%6;a.name=('Zażółć gęślą jaźń' if i==0 else 'Gra '+str(i)).encode();a.source_type=b'game';a.has_playtime=i%3!=2;a.playtime_minutes=(0 if i%3==0 else 4294967295) if a.has_playtime else 0
            s.counts[a.app_type]+=1;s.playtime_counts[0]+=a.has_playtime;s.playtime_counts[1]+=a.has_playtime and not a.playtime_minutes
        s.playtime_counts[2]=count-s.playtime_counts[0];return s,apps
    def save(self,s):return self.lib.metadata_cache_save(self.path,self.owner,self.binding,ctypes.byref(s))
    def load(self,owner=None,binding=None):
        out=Snapshot();rc=self.lib.metadata_cache_load(self.path,owner or self.owner,binding or self.binding,ctypes.byref(out));return rc,out
    def test_item66_one_file_per_provider_with_its_owner_and_tagged_ids(self):
        epic_owner=b'0123456789abcdef0123456789abcdef';steam,_=self.data(3);self.assertEqual(self.save(steam),0)
        epic,apps=self.data(4)
        for i in range(4):apps[i].appid=(1<<28)|(i+1)
        self.assertEqual(self.lib.metadata_cache_save_provider(self.path,1,epic_owner,self.binding,ctypes.byref(epic)),0)
        self.assertTrue((self.d/'metadata-epic.bin').is_file());self.assertTrue((self.d/'metadata.bin').is_file())
        out=Snapshot();self.assertEqual(self.lib.metadata_cache_load_provider(self.path,1,epic_owner,self.binding,ctypes.byref(out)),0)
        try:self.assertEqual([out.apps[i].appid for i in range(out.count)],[(1<<28)|(i+1) for i in range(4)])
        finally:self.lib.release_snapshot(ctypes.byref(out))
        header=(self.d/'metadata-epic.bin').read_bytes()[:192];self.assertEqual(header[56:61],b'epic\0');self.assertEqual(header[160:192],epic_owner)
        # another Epic account, the Steam owner, a wrong-format owner, ids of another provider
        out=Snapshot();self.assertEqual(self.lib.metadata_cache_load_provider(self.path,1,b'f'*32,self.binding,ctypes.byref(out)),2)
        self.assertEqual(self.lib.metadata_cache_load_provider(self.path,1,self.owner,self.binding,ctypes.byref(out)),-1)
        self.assertEqual(self.lib.metadata_cache_save_provider(self.path,1,b'F'*32,self.binding,ctypes.byref(epic)),-1)
        self.assertEqual(self.lib.metadata_cache_save_provider(self.path,1,epic_owner,self.binding,ctypes.byref(steam)),-1)
        self.assertEqual(self.lib.metadata_cache_save_provider(self.path,4,epic_owner,self.binding,ctypes.byref(epic)),-1)
        # a Steam file copied over the Epic one is another account's data, never loaded
        (self.d/'metadata-epic.bin').write_bytes((self.d/'metadata.bin').read_bytes())
        self.assertEqual(self.lib.metadata_cache_load_provider(self.path,1,epic_owner,self.binding,ctypes.byref(out)),2)
        # logout of one provider leaves the other
        self.assertEqual(self.lib.metadata_cache_clear_provider(self.path,1),0);self.assertFalse((self.d/'metadata-epic.bin').exists())
        rc,out=self.load();self.assertEqual(rc,0);self.lib.release_snapshot(ctypes.byref(out))
        self.assertEqual(self.lib.metadata_cache_save_provider(self.path,1,epic_owner,self.binding,ctypes.byref(epic)),0)
        self.assertEqual(self.lib.metadata_cache_clear(self.path),0);self.assertTrue((self.d/'metadata-epic.bin').exists());self.assertFalse((self.d/'metadata.bin').exists())
        self.assertEqual(self.lib.metadata_cache_clear_provider(self.path,9),-1)
    def test_clear_all_removes_every_provider_file_and_keeps_titles(self):
        steam,_=self.data(3);self.assertEqual(self.save(steam),0)
        epic,apps=self.data(2)
        for i in range(2):apps[i].appid=(1<<28)|(i+1)
        self.assertEqual(self.lib.metadata_cache_save_provider(self.path,1,b'0123456789abcdef0123456789abcdef',self.binding,ctypes.byref(epic)),0)
        self.lib.metadata_titles_save.argtypes=[ctypes.c_char_p,ctypes.POINTER(App),ctypes.c_uint32]
        titles=(App*1)();titles[0].appid=20;titles[0].name=b'Gra';self.assertEqual(self.lib.metadata_titles_save(self.path,titles,1),0)
        (self.d/'metadata-epic.tmp').write_bytes(b'x');(self.d/'metadata-epic.tmp').chmod(0o600)
        self.lib.metadata_cache_clear_all.argtypes=[ctypes.c_char_p];self.assertEqual(self.lib.metadata_cache_clear_all(self.path),0)
        self.assertEqual(sorted(p.name for p in self.d.iterdir()),['metadata.lock','titles.bin'])
    def test_titles_of_installed_games_roundtrip_validation_and_removal(self):
        lib=self.lib;lib.metadata_titles_save.argtypes=[ctypes.c_char_p,ctypes.POINTER(App),ctypes.c_uint32]
        lib.metadata_titles_load.argtypes=[ctypes.c_char_p,ctypes.POINTER(ctypes.POINTER(App)),ctypes.POINTER(ctypes.c_uint32)];lib.memory_free.argtypes=[ctypes.c_void_p]
        out=ctypes.POINTER(App)();n=ctypes.c_uint32(7)
        self.assertEqual(lib.metadata_titles_load(self.path,ctypes.byref(out),ctypes.byref(n)),1);self.assertEqual(n.value,0)
        apps=(App*3)();ids=[20,(1<<28)|5,(1<<28)|9]
        for i,a in enumerate(apps):a.appid=ids[i];a.app_type=0;a.name=('Zażółć '+str(i)).encode();a.has_playtime=1;a.playtime_minutes=5;a.source_type=b'game'
        self.assertEqual(lib.metadata_titles_save(self.path,apps,3),0)
        self.assertEqual(lib.metadata_titles_load(self.path,ctypes.byref(out),ctypes.byref(n)),0)
        try:self.assertEqual([(out[i].appid,out[i].name.decode(),out[i].has_playtime,out[i].source_type) for i in range(n.value)],[(ids[i],'Zażółć '+str(i),0,b'') for i in range(3)])
        finally:lib.memory_free(out)
        self.assertEqual((self.d/'titles.bin').stat().st_mode&0o777,0o600)
        # invalid: unsorted, empty name, unknown provider, too many
        bad=(App*2)();bad[0].appid=30;bad[0].name=b'A';bad[1].appid=20;bad[1].name=b'B';self.assertEqual(lib.metadata_titles_save(self.path,bad,2),-1)
        bad[1].appid=40;bad[1].name=b'';self.assertEqual(lib.metadata_titles_save(self.path,bad,2),-1)
        bad[1].name=b'B';bad[1].appid=(9<<28)|1;self.assertEqual(lib.metadata_titles_save(self.path,bad,2),-1)
        self.assertEqual(lib.metadata_titles_save(self.path,apps,1025),-1)
        # corruption is refused, never half-read
        f=self.d/'titles.bin';data=bytearray(f.read_bytes());data[40]^=1;f.write_bytes(bytes(data))
        self.assertEqual(lib.metadata_titles_load(self.path,ctypes.byref(out),ctypes.byref(n)),-1);self.assertFalse(out)
        self.assertEqual(lib.metadata_titles_save(self.path,None,0),0);self.assertFalse(f.exists())
    def test_family_marker_roundtrip_is_account_bound_only_for_steam_games(self):
        snap,apps=self.data();apps[0].entitlement=3
        self.assertEqual(self.save(snap),0)
        self.assertEqual(self.load(owner=b'76561198000000002')[0],2)
        rc,out=self.load();self.assertEqual(rc,0)
        try:self.assertEqual([out.apps[i].entitlement for i in range(3)],[3,0,0])
        finally:self.lib.release_snapshot(ctypes.byref(out))
        apps[1].entitlement=3;self.assertEqual(self.save(snap),-1)
        apps[1].entitlement=0;apps[0].entitlement=99;self.assertEqual(self.save(snap),-1)
        apps[0].entitlement=3
        for a in apps:a.appid|=1<<28
        self.assertEqual(self.lib.metadata_cache_save_provider(self.path,1,b'1'*32,self.binding,ctypes.byref(snap)),-1)
    def test_item66_provider_limits_and_steam_appid_range(self):
        # Epic holds at most LIBRARY_EPIC_MAX (5 000) entries; a Steam AppID >= 2^28 has no game id (game_id.h)
        epic_owner=b'0123456789abcdef0123456789abcdef'
        for count,ok in [(5000,0),(5001,-1)]:
            with self.subTest(count=count):
                epic,apps=self.data(count)
                for i in range(count):apps[i].appid=(1<<28)|(i+1)
                self.assertEqual(self.lib.metadata_cache_save_provider(self.path,1,epic_owner,self.binding,ctypes.byref(epic)),ok)
        steam,apps=self.data(3);apps[2].appid=1<<28;self.assertEqual(self.save(steam),-1);self.assertFalse((self.d/'metadata.bin').exists())
        apps[2].appid=(1<<28)-1;self.assertEqual(self.save(steam),0)
    def test_roundtrip_complete_UTF8_zero_missing_full_minutes_and_private_modes(self):
        s,apps=self.data();self.assertEqual(self.save(s),0);rc,out=self.load();self.assertEqual(rc,0)
        try:
            self.assertEqual(out.updated_at,s.updated_at);self.assertEqual(out.count,3);self.assertEqual(list(out.counts),list(s.counts));self.assertEqual(list(out.playtime_counts),[2,1,1]);self.assertEqual(out.apps[0].name,apps[0].name);self.assertEqual(out.apps[1].playtime_minutes,4294967295);self.assertEqual(out.apps[2].has_playtime,0)
            self.assertEqual((self.d/'metadata.bin').stat().st_mode&0o777,0o600);self.assertEqual((self.d/'metadata.lock').stat().st_mode&0o777,0o600)
        finally:self.lib.release_snapshot(ctypes.byref(out))
    def test_other_account_service_or_pairing_cannot_load_old_records(self):
        s,apps=self.data();self.assertEqual(self.save(s),0)
        for owner,binding in [(b'76561198000000002',self.binding),(self.owner,b'b'*64)]:
            rc,out=self.load(owner,binding);self.assertEqual(rc,2);self.assertFalse(out.apps)
    def test_interrupted_or_no_space_staging_preserves_previous_file(self):
        old,apps=self.data(updated=1792705000);self.assertEqual(self.save(old),0);before=(self.d/'metadata.bin').read_bytes();new,rows=self.data(5,1792706000)
        for stage in [1,2,3,4]:
            with self.subTest(stage=stage):
                self.lib.fail_stage(stage);self.assertEqual(self.save(new),-1);self.assertEqual((self.d/'metadata.bin').read_bytes(),before);self.assertFalse((self.d/'metadata.tmp').exists());rc,out=self.load();self.assertEqual(rc,0);self.assertEqual(out.updated_at,old.updated_at);self.lib.release_snapshot(ctypes.byref(out))
    def test_crc_truncation_trailing_bytes_and_future_schema_fail_without_output_changes(self):
        s,apps=self.data();self.assertEqual(self.save(s),0);before=(self.d/'metadata.bin').read_bytes()
        variants=[before[:-1],before+b'x',before[:250]+bytes([before[250]^1])+before[251:],before[:8]+struct.pack('<I',2)+before[12:]]
        for data in variants:
            (self.d/'metadata.bin').write_bytes(data);out=Snapshot();out.count=123;raw=bytes(out);self.assertEqual(self.lib.metadata_cache_load(self.path,self.owner,self.binding,ctypes.byref(out)),-1);self.assertEqual(bytes(out),raw)
        self.assertEqual(self.save(s),-1);self.assertEqual(ctypes.get_errno(),errno.ENOTSUP)
    def test_structurally_invalid_values_are_not_persisted(self):
        for change in ['duplicate','type','utf8','count','known','null_minutes','timestamp','source']:
            with self.subTest(change=change):
                s,apps=self.data()
                if change=='duplicate':apps[1].appid=apps[0].appid
                if change=='type':apps[0].app_type=7
                if change=='utf8':apps[0].name=b'bad\xed\xa0\x80'
                if change=='count':s.counts[0]=9
                if change=='known':s.playtime_counts[0]=0
                if change=='null_minutes':apps[2].playtime_minutes=2
                if change=='timestamp':s.updated_at=253402300800
                if change=='source':apps[0].source_type=b'../invalid'
                self.assertEqual(self.save(s),-1);self.assertFalse((self.d/'metadata.bin').exists())
    def test_unsafe_directory_file_symlink_and_hardlink_are_refused(self):
        s,apps=self.data();self.d.chmod(0o755);self.assertEqual(self.save(s),-1);self.d.chmod(0o700)
        outside=self.d/'outside';outside.write_bytes(b'keep');outside.chmod(0o600);target=self.d/'metadata.bin';target.symlink_to(outside)
        self.assertEqual(self.save(s),-1);self.assertEqual(self.lib.metadata_cache_clear(self.path),-1);self.assertEqual(outside.read_bytes(),b'keep');target.unlink();target.hardlink_to(outside)
        self.assertEqual(self.save(s),-1);self.assertEqual(self.load()[0],-1);target.unlink();self.assertEqual(self.save(s),0);target.chmod(0o644);self.assertEqual(self.load()[0],-1)
    def test_clear_removes_both_committed_and_staging_private_data(self):
        s,apps=self.data();self.assertEqual(self.save(s),0);tmp=self.d/'metadata.tmp';tmp.write_bytes(b'incomplete');tmp.chmod(0o600)
        self.assertEqual(self.lib.metadata_cache_clear(self.path),0);self.assertFalse((self.d/'metadata.bin').exists());self.assertFalse(tmp.exists());self.assertEqual(self.load()[0],1)
    def test_empty_library_is_valid_and_size_is_bounded(self):
        s,apps=self.data(0);self.assertEqual(self.save(s),0);rc,out=self.load();self.assertEqual(rc,0);self.assertEqual(out.count,0);self.lib.release_snapshot(ctypes.byref(out));self.assertEqual((self.d/'metadata.bin').stat().st_size,192)
        data=bytearray((self.d/'metadata.bin').read_bytes());struct.pack_into('<I',data,16,20001);struct.pack_into('<I',data,156,zlib.crc32(data[:156]));(self.d/'metadata.bin').write_bytes(data);self.assertEqual(self.load()[0],-1)
    def test_maximum_catalog_roundtrip_remains_bounded(self):
        s,apps=self.data(20000);self.assertEqual(self.save(s),0);self.assertEqual((self.d/'metadata.bin').stat().st_size,192+20000*322);rc,out=self.load();self.assertEqual(rc,0);self.assertEqual(out.count,20000);self.assertEqual(out.apps[19999].appid,20000);self.lib.release_snapshot(ctypes.byref(out))
