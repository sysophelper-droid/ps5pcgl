import ctypes as C
import datetime as D
from pathlib import Path
import random
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parent.parent
class PlaytimeDisplayTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();p=Path(cls.tmp.name)/'duration.dylib'
        subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-dynamiclib',str(ROOT/'src/playtime_display.c'),str(ROOT/'src/i18n.c'),str(ROOT/'src/i18n_plural.c'),'-o',str(p)],check=True)
        cls.lib=C.CDLL(str(p));cls.lib.playtime_display_format.argtypes=[C.c_int,C.c_uint32,C.c_void_p]
    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()
    def format(self,known,minutes):
        # The API must keep both neighboring guards intact, including UINT32_MAX.
        buf=(C.c_ubyte*48)(*([0xa5]*48));out=C.cast(C.byref(buf,8),C.c_void_p)
        self.assertEqual(self.lib.playtime_display_format(known,minutes,out),0)
        self.assertEqual(bytes(buf[:8]+buf[40:]),b'\xa5'*16)
        return C.string_at(out).decode()
    def test_explicit_minutes_hour_boundaries_and_total_hours(self):
        expected={0:'0 min',1:'1 min',9:'9 min',29:'29 min',59:'59 min',60:'1 h 00 min',61:'1 h 01 min',109:'1 h 49 min',125:'2 h 05 min',1439:'23 h 59 min',1440:'24 h 00 min',4294967295:'71582788 h 15 min'}
        for minutes,text in expected.items():self.assertEqual(self.format(1,minutes),text)
    def test_missing_is_distinct_from_zero_and_ignores_stale_minutes(self):
        for minutes in [0,1,125,4294967295]:self.assertEqual(self.format(0,minutes),'Brak danych')
        self.assertNotEqual(self.format(0,0),self.format(1,0))
    def test_random_values_match_independent_timedelta_reference(self):
        rng=random.Random(27)
        for _ in range(1000):
            minutes=rng.randrange(2**32);delta=D.timedelta(minutes=minutes)
            hours=delta.days*24+delta.seconds//3600;remaining=delta.seconds//60%60
            expected=f'{remaining} min' if not hours else f'{hours} h {remaining:02d} min'
            self.assertEqual(self.format(1,minutes),expected)
    def test_invalid_flag_and_null_output_fail_without_mutation(self):
        buf=C.create_string_buffer(b'unchanged',32)
        self.assertEqual(self.lib.playtime_display_format(2,0,buf),-1);self.assertEqual(buf.value,b'unchanged')
        self.assertEqual(self.lib.playtime_display_format(1,0,None),-1)
