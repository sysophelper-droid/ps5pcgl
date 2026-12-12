import ctypes
from pathlib import Path
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parent.parent
class Histogram(ctypes.Structure):
    _fields_=[('bins',ctypes.c_uint64*15),('count',ctypes.c_uint64),('maximum',ctypes.c_uint64)]
class PerformanceTests(unittest.TestCase):
    def test_histogram_upper_bound_quantile_empty_overflow_and_monotonic_clock(self):
        with tempfile.TemporaryDirectory() as d:
            file=Path(d)/'perf.dylib'
            subprocess.run(['/usr/bin/clang','-std=c11','-Wall','-Wextra','-Werror','-dynamiclib',str(ROOT/'src/performance.c'),'-o',str(file)],check=True)
            lib=ctypes.CDLL(str(file));lib.perf_observe.argtypes=[ctypes.POINTER(Histogram),ctypes.c_uint64]
            lib.perf_p95.argtypes=lib.perf_max.argtypes=[ctypes.POINTER(Histogram)];lib.perf_p95.restype=lib.perf_max.restype=ctypes.c_uint32;lib.perf_clock_us.restype=ctypes.c_uint64
            h=Histogram();self.assertEqual(lib.perf_p95(ctypes.byref(h)),0)
            for x in range(95):lib.perf_observe(ctypes.byref(h),100)
            for x in range(5):lib.perf_observe(ctypes.byref(h),50000)
            self.assertEqual(h.count,100);self.assertEqual(lib.perf_p95(ctypes.byref(h)),125);self.assertEqual(lib.perf_max(ctypes.byref(h)),50000)
            lib.perf_observe(ctypes.byref(h),2**63);self.assertEqual(lib.perf_max(ctypes.byref(h)),2147483647)
            before=lib.perf_clock_us();self.assertGreaterEqual(lib.perf_clock_us(),before)
