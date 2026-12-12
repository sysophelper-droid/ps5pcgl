import ctypes as C
import datetime as D
from pathlib import Path
import random
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parent.parent
class GameDetailsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();p=Path(cls.tmp.name)/'details.dylib'
        subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-dynamiclib','-I',str(ROOT/'src'),str(ROOT/'src/game_details.c'),'-o',str(p)],check=True)
        cls.lib=C.CDLL(str(p));cls.lib.game_details_date.argtypes=[C.c_uint64,C.c_void_p]
    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()
    def date(self,seconds):
        buf=C.create_string_buffer(32);self.assertEqual(self.lib.game_details_date(seconds,buf),0);return buf.value.decode()
    def test_UTC_epoch_leap_centuries_and_upper_bound(self):
        for stamp in [0,951782400,4107542400,253402300799,1792699608]:
            expected=D.datetime.fromtimestamp(stamp,D.timezone.utc).strftime('%Y-%m-%d %H:%M UTC')
            self.assertEqual(self.date(stamp),expected)
    def test_dates_match_datetime_for_1000_deterministic_samples(self):
        rng=random.Random(26)
        for _ in range(1000):
            stamp=rng.randrange(253402300800);self.assertEqual(self.date(stamp),D.datetime.fromtimestamp(stamp,D.timezone.utc).strftime('%Y-%m-%d %H:%M UTC'))
    def test_invalid_timestamp_preserves_output(self):
        buf=C.create_string_buffer(b'unchanged',32)
        for stamp in [253402300800,2**64-1]:
            self.assertEqual(self.lib.game_details_date(stamp,buf),-1);self.assertEqual(buf.value,b'unchanged')
