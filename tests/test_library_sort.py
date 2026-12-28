import ctypes as C
from pathlib import Path
import random
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parent.parent
class App(C.Structure):
    _fields_=[('appid',C.c_uint32),('app_type',C.c_int),('has_playtime',C.c_int),('playtime_minutes',C.c_uint32),('name',C.c_char*257),('source_type',C.c_char*49),('entitlement',C.c_uint8)]
class LibrarySortTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();p=Path(cls.tmp.name)/'sort.dylib'
        subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-dynamiclib','-I',str(ROOT/'src'),str(ROOT/'src/library_search.c'),str(ROOT/'src/library_sort.c'),str(ROOT/'src/i18n.c'),str(ROOT/'src/i18n_plural.c'),'-o',str(p)],check=True)
        cls.lib=C.CDLL(str(p));cls.lib.library_sort_order.argtypes=[C.POINTER(App),C.c_uint32,C.c_int,C.POINTER(C.c_uint32),C.POINTER(C.c_uint32)]
    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()
    def order(self,values,mode):
        apps=(App*len(values))(*[App(i,0,t is not None,t or 0,n.encode(),b'') for i,n,t in values]);before=bytes(apps)
        out=(C.c_uint32*max(1,len(values)))();scratch=(C.c_uint32*max(1,len(values)))()
        self.assertEqual(self.lib.library_sort_order(apps,len(values),mode,out,scratch),0);self.assertEqual(bytes(apps),before)
        return [values[i] for i in out[:len(values)]]
    def test_names_both_directions_case_polish_ties_missing_last(self):
        v=[(8,'Łódź',4),(4,'lodz',5),(9,'',None),(2,'alpha',None),(3,'Alpha',0),(1,'Żaba',8)]
        self.assertEqual([x[0] for x in self.order(v,1)],[2,3,4,8,1,9])
        self.assertEqual([x[0] for x in self.order(v,2)],[1,4,8,2,3,9])
    def test_time_zero_uint32_max_ties_and_missing_always_last(self):
        v=[(9,'Nine',None),(8,'Eight',0xffffffff),(7,'Seven',0),(5,'Five',125),(3,'Three',0),(1,'One',None)]
        self.assertEqual([x[0] for x in self.order(v,3)],[3,7,5,8,1,9])
        self.assertEqual([x[0] for x in self.order(v,4)],[8,5,3,7,1,9])
    def test_full_limit_matches_independent_reference_and_repeated_sort(self):
        rng=random.Random(25);v=[(i+1,rng.choice(['alpha','Alpha','ŁÓDŹ','lodz','Żaba','zaba','Ω','漢字','']),rng.choice([None,0,1,125,0xffffffff])) for i in range(20000)];rng.shuffle(v)
        fold=lambda name:name.translate(str.maketrans('ĄąĆćĘęŁłŃńÓóŚśŹźŻż','aacceellnnoosszzzz')).lower()
        # Stable Python reference, including fixed AppID tie-breaks independent of direction.
        for mode in range(1,5):
            name=mode<3;descending=mode in [2,4]
            known=[x for x in v if x[1] if name] if name else [x for x in v if x[2] is not None]
            missing=[x for x in v if not x[1]] if name else [x for x in v if x[2] is None]
            known.sort(key=lambda x:x[0]);known.sort(key=lambda x:fold(x[1]) if name else x[2],reverse=descending)
            expected=known+sorted(missing,key=lambda x:x[0]);actual=self.order(v,mode)
            self.assertEqual(actual,expected);self.assertEqual(self.order(actual,mode),actual)
    def test_empty_single_and_invalid_arguments_preserve_output(self):
        self.assertEqual(self.order([],1),[]);self.assertEqual(self.order([(1,'Only',None)],4),[(1,'Only',None)])
        out=(C.c_uint32*1)(123);scratch=(C.c_uint32*1)(456);app=(App*1)()
        for count,mode in [(20001,1),(1,-1),(1,5)]:
            self.assertEqual(self.lib.library_sort_order(app,count,mode,out,scratch),-1);self.assertEqual(out[0],123)
