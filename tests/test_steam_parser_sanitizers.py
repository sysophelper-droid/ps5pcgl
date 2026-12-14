from pathlib import Path
import os
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parent.parent
class ParserSanitizerTests(unittest.TestCase):
 def test_30000_malformed_protocol_metadata_and_compression_inputs(self):
  with tempfile.TemporaryDirectory() as d:
   out=Path(d)/'parser';subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-I',str(ROOT/'src'),*[str(ROOT/p) for p in ['tests/steam_parser_fuzz.c','src/steam_wire.c','src/steam_vdf.c','src/steam_inflate.c','src/memory_budget.c']],'-o',str(out)],check=True)
   r=subprocess.run([out],capture_output=True,text=True,timeout=30,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'});self.assertEqual(r.returncode,0,r.stderr);self.assertNotIn('runtime error',r.stderr)
if __name__=='__main__':unittest.main()
