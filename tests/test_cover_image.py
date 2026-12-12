import ctypes
from pathlib import Path
import struct
import subprocess
import tempfile
import sys
import unittest
import zlib
from fractions import Fraction
ROOT=Path(__file__).resolve().parent.parent
class DecodeInfo(ctypes.Structure):_fields_=[('reason',ctypes.c_int),('format',ctypes.c_int),('width',ctypes.c_int),('height',ctypes.c_int),('detail',ctypes.c_uint32)]
class Stats(ctypes.Structure):_fields_=[('current',ctypes.c_size_t),('peak',ctypes.c_size_t),('allocations',ctypes.c_uint64),('rejections',ctypes.c_uint64)]
BG=0x172638
def png(width,height,pixel,alpha=False,padding=0):
 """Minimal PNG writer (filter 0) so the tests know every source pixel exactly."""
 rows=b''.join(b'\0'+bytes(v for x in range(width) for v in pixel(x,y)) for y in range(height))
 chunk=lambda kind,data:struct.pack('>I',len(data))+kind+data+struct.pack('>I',zlib.crc32(kind+data)&0xffffffff)
 extra=chunk(b'tEXt',b'pad\0'+b'x'*padding) if padding else b''
 return b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',width,height,8,6 if alpha else 2,0,0,0))+extra+chunk(b'IDAT',zlib.compress(rows,9))+chunk(b'IEND',b'')
TABLE=[(12,240,100),(250,30,180),(90,160,5),(200,200,60),(0,90,250),(140,10,140),(60,255,210)]
def pattern(x,y):return TABLE[(3*x+5*y)%7]
def box(pixel,sw,sh,dw,dh,x,y):
 """Exact area average of output pixel (x, y) (the filter the decoder must implement)."""
 total=[Fraction(0)]*3;fx0,fx1=Fraction(x*sw,dw),Fraction((x+1)*sw,dw);fy0,fy1=Fraction(y*sh,dh),Fraction((y+1)*sh,dh)
 for j in range(int(fy0),min(sh,int(fy1)+1)):
  wy=min(fy1,j+1)-max(fy0,j)
  if wy<=0:continue
  for i in range(int(fx0),min(sw,int(fx1)+1)):
   wx=min(fx1,i+1)-max(fx0,i)
   if wx<=0:continue
   for k,v in enumerate(pixel(i,j)):total[k]+=v*wx*wy
 area=(fx1-fx0)*(fy1-fy0);return [round(t/area) for t in total]
def rgb(v):return (v>>16)&255,(v>>8)&255,v&255
class CoverImageTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.tmp=tempfile.TemporaryDirectory();cls.lib=Path(cls.tmp.name)/'image.dylib'
  subprocess.run(['/usr/bin/clang','-std=c11','-O1','-Wall','-Wextra','-Werror','-shared','-fPIC',str(ROOT/'src/cover_image.c'),str(ROOT/'src/performance.c'),str(ROOT/'src/memory_budget.c'),'-o',str(cls.lib)],check=True)
  cls.library=ctypes.CDLL(str(cls.lib));cls.decode=cls.library.cover_image_decode;cls.decode.argtypes=[ctypes.c_void_p,ctypes.c_size_t,ctypes.c_void_p]
  cls.library.cover_image_decode_info.argtypes=[ctypes.c_void_p,ctypes.c_size_t,ctypes.c_void_p,ctypes.POINTER(DecodeInfo)]
  cls.library.cover_image_decode_kind.argtypes=[ctypes.c_void_p,ctypes.c_size_t,ctypes.c_int,ctypes.c_void_p,ctypes.POINTER(DecodeInfo)]
  cls.library.cover_image_resample.argtypes=[ctypes.c_void_p,ctypes.c_uint,ctypes.c_uint,ctypes.c_void_p,ctypes.c_uint,ctypes.c_uint]
  cls.library.cover_kind_size.argtypes=[ctypes.c_int,ctypes.POINTER(ctypes.c_uint),ctypes.POINTER(ctypes.c_uint)]
 @classmethod
 def tearDownClass(cls):cls.tmp.cleanup()
 def run_image(self,body):
  guard=(ctypes.c_uint32*(180*270+2))();guard[0]=guard[-1]=0xabcdef01
  rc=self.decode(body,len(body),ctypes.byref(guard,4));self.assertEqual((guard[0],guard[-1]),(0xabcdef01,0xabcdef01));return rc,guard
 def test_png_and_jpeg_decode_color_and_full_bounded_output(self):
  for file,channel in [('red.png',16),('green.jpg',8)]:
   rc,out=self.run_image((ROOT/'tests/fixtures/covers'/file).read_bytes());self.assertEqual(rc,0)
   center=out[180*135+91];self.assertGreater((center>>channel)&255,180)
 def test_invalid_truncated_non_image_and_over_limit(self):
  for body in [b'',b'\x89PNG\r\n\x1a\n',b'\xff\xd8'+b'bad'*30,b'GIF89a'+b'x'*100,b'x'*(1024*1024+1)]:self.assertNotEqual(self.run_image(body)[0],0)
 def test_huge_dimensions_rejected_before_allocation(self):
  data=bytearray((ROOT/'tests/fixtures/covers/red.png').read_bytes());data[16:24]=struct.pack('>II',60000,60000);self.assertNotEqual(self.run_image(bytes(data))[0],0)
 def test_bad_images_do_not_poison_later_decodes(self):
  good=(ROOT/'tests/fixtures/covers/red.png').read_bytes()
  for i in range(100):self.run_image(good[:16+i%20]);self.assertEqual(self.run_image(good)[0],0)
 def test_baseline_and_progressive_JPEG_scans_survive_truncation_without_poisoning_decoder(self):
  for file in ['gradient-baseline.jpg','gradient-progressive.jpg']:
   data=(ROOT/'tests/fixtures/covers'/file).read_bytes();pixels=(ctypes.c_uint32*(180*270))();info=DecodeInfo()
   self.assertEqual(self.library.cover_image_decode_info(data,len(data),pixels,ctypes.byref(info)),0);self.assertEqual((info.reason,info.format,info.width,info.height),(0,1,300,450))
   for part in [data[:n] for n in range(32,len(data),max(1,len(data)//24))]:
    self.run_image(part);self.assertEqual(self.run_image(data)[0],0)
 def test_failure_information_distinguishes_format_header_dimensions_and_memory(self):
  out=(ctypes.c_uint32*(180*270))();info=DecodeInfo()
  for body,reason in [(b'not-a-jpeg-image',1),(b'\xff\xd8'+b'x'*30,2)]:
   self.assertNotEqual(self.library.cover_image_decode_info(body,len(body),out,ctypes.byref(info)),0);self.assertEqual(info.reason,reason)
  data=bytearray((ROOT/'tests/fixtures/covers/red.png').read_bytes());data[16:24]=struct.pack('>II',1500,1500);self.assertNotEqual(self.library.cover_image_decode_info(bytes(data),len(data),out,ctypes.byref(info)),0);self.assertEqual(info.reason,3)
  self.library.memory_alloc.argtypes=[ctypes.c_size_t];self.library.memory_alloc.restype=ctypes.c_void_p;self.library.memory_free.argtypes=[ctypes.c_void_p]
  self.library.memory_limit.restype=ctypes.c_size_t;reserved=self.library.memory_alloc(self.library.memory_limit()-256);self.assertTrue(reserved)
  try:
   data=(ROOT/'tests/fixtures/covers/gradient-progressive.jpg').read_bytes();self.assertNotEqual(self.library.cover_image_decode_info(data,len(data),out,ctypes.byref(info)),0);self.assertEqual(info.reason,5)
  finally:self.library.memory_free(reserved)
  self.assertEqual(self.run_image(data)[0],0)

 def kind(self,body,kind,width,height):
  guard=(ctypes.c_uint32*(width*height+2))();guard[0]=guard[-1]=0xabcdef01;info=DecodeInfo()
  rc=self.library.cover_image_decode_kind(body,len(body),kind,ctypes.byref(guard,4),ctypes.byref(info))
  self.assertEqual((guard[0],guard[-1]),(0xabcdef01,0xabcdef01));return rc,info,list(guard[1:-1])
 def managed(self):
  stats=Stats();self.library.memory_stats(ctypes.byref(stats));return stats.current
 def test_kind_sizes(self):
  for kind,size in enumerate([(180,270),(420,630),(300,450),(960,310)]):
   w,h=ctypes.c_uint(),ctypes.c_uint();self.assertEqual(self.library.cover_kind_size(kind,ctypes.byref(w),ctypes.byref(h)),0);self.assertEqual((w.value,h.value),size)
  for kind in (-1,4):self.assertEqual(self.library.cover_kind_size(kind,None,None),-1)
 def test_area_filter_is_the_exact_box_average_of_a_1200x1800_capsule(self):
  body=png(1200,1800,pattern);self.assertLess(len(body),2*1024*1024)
  for kind,(w,h) in [(1,(420,630)),(2,(300,450)),(0,(180,270))]:
   with self.subTest(kind=kind):
    rc,info,out=self.kind(body,kind,w,h)
    self.assertEqual(rc,0)
    worst=0;nearest=0
    for x,y in [(0,0),(w-1,h-1),(1,0),(7,3),(w//2,h//3),(w//3,h//2),(w-2,5),(11,h-7),(w//5,h//7),(w//2+1,h//2+1)]:
     want=box(pattern,1200,1800,w,h,x,y);got=rgb(out[y*w+x])
     worst=max(worst,*(abs(a-b) for a,b in zip(want,got)))
     near=pattern(x*1200//w,y*1800//h);nearest=max(nearest,*(abs(a-b) for a,b in zip(want,near)))
    self.assertLessEqual(worst,1);self.assertGreater(nearest,40)   # nearest neighbour would be far off
  self.assertEqual(self.managed(),0)
 def test_bilinear_enlargement_is_smooth_and_alpha_is_composited_on_the_background(self):
  body=png(60,90,lambda x,y:(x*4,x*4,x*4));rc,info,out=self.kind(body,1,420,630);self.assertEqual(rc,0)
  row=[out[315*420+x]&255 for x in range(420)];steps=[b-a for a,b in zip(row,row[1:])]
  self.assertTrue(all(0<=d<=2 for d in steps),steps);self.assertLessEqual(row[0],2);self.assertGreaterEqual(row[-1],234)
  body=png(120,180,lambda x,y:(255,0,0,128),alpha=True);rc,info,out=self.kind(body,1,420,630);self.assertEqual(rc,0)
  expect=lambda v,b:(v*128+b*127+127)//255
  self.assertEqual(rgb(out[315*420+210]),(expect(255,0x17),expect(0,0x26),expect(0,0x38)))
 def test_fit_letterbox_kinds_and_size_limits(self):
  rc,info,out=self.kind(png(600,600,lambda x,y:(255,255,255)),1,420,630);self.assertEqual(rc,0)
  self.assertEqual((out[0],out[104*420+200],out[105*420+200],out[524*420+200],out[525*420+200]),(BG,BG,0xffffff,0xffffff,BG))
  hero=(ROOT/'tests/fixtures/covers/hero-1920x620.jpg').read_bytes();capsule=(ROOT/'tests/fixtures/covers/capsule-1200x1800-baseline.jpg').read_bytes()
  rc,info,out=self.kind(hero,3,960,310);self.assertEqual((rc,info.width,info.height),(0,1920,620));self.assertNotEqual(out[0],BG);self.assertNotEqual(out[-1],BG)
  self.assertGreater(out[155*960+959]>>16&255,200);self.assertLess(out[155*960]>>16&255,20)
  for body,kind,size in [(hero,1,(420,630)),(hero,0,(180,270)),(capsule,3,(960,310))]:
   rc,info,out=self.kind(body,kind,*size);self.assertNotEqual(rc,0);self.assertEqual(info.reason,3)
  rc,info,out=self.kind(capsule,1,420,630);self.assertEqual((rc,info.width,info.height),(0,1200,1800))
  big=png(60,90,lambda x,y:(1,2,3),padding=1536*1024);self.assertGreater(len(big),1024*1024)
  self.assertEqual(self.kind(big,1,420,630)[0],0);self.assertNotEqual(self.run_image(big)[0],0)
  huge=png(60,90,lambda x,y:(1,2,3),padding=2*1024*1024);self.assertNotEqual(self.kind(huge,1,420,630)[0],0)
  self.assertNotEqual(self.kind(capsule,7,1,1)[0],0);self.assertEqual(self.managed(),0)
 def test_resample_master_to_carousel_and_bounds(self):
  src=(ctypes.c_uint32*(420*630))(*[(r<<16)|(g<<8)|b for y in range(630) for x in range(420) for r,g,b in [pattern(x,y)]])
  dst=(ctypes.c_uint32*(300*450))();self.assertEqual(self.library.cover_image_resample(src,420,630,dst,300,450),0)
  for x,y in [(0,0),(299,449),(150,225),(17,301)]:self.assertTrue(all(abs(a-b)<=1 for a,b in zip(rgb(dst[y*300+x]),box(pattern,420,630,300,450,x,y))))
  self.assertEqual(self.library.cover_image_resample(src,420,630,dst,0,450),-1);self.assertEqual(self.library.cover_image_resample(None,420,630,dst,300,450),-1)
  self.assertEqual(self.managed(),0)
 def test_decoder_peak_for_full_size_capsules_stays_inside_the_budget(self):
  peaks={}
  for name,kind in [('capsule-1200x1800-baseline.jpg',1),('capsule-1200x1800-progressive.jpg',1),('hero-1920x620.jpg',3),('png',1)]:
   script=("import ctypes,sys,zlib,struct;sys.path.insert(0,%r);from tests.test_cover_image import png,pattern;"
           "l=ctypes.CDLL(%r);b=png(1200,1800,pattern) if %r=='png' else open(%r,'rb').read();o=(ctypes.c_uint32*(960*630))();"
           "rc=l.cover_image_decode_kind(b,len(b),%d,o,None);p=(ctypes.c_uint32*4)();l.cover_image_stats(ctypes.byref(p,0),ctypes.byref(p,4),ctypes.byref(p,8),ctypes.byref(p,12));print(rc,p[0])")%(str(ROOT),str(self.lib),name,str(ROOT/'tests/fixtures/covers'/name),kind)
   r=subprocess.run([sys.executable,'-c',script],capture_output=True,text=True,check=True);rc,peak=map(int,r.stdout.split())
   self.assertEqual(rc,0,name);peaks[name]=peak;self.assertLess(peak,24*1024*1024,name)
  print('decoder peaks',peaks,file=sys.stderr)

 def test_chosen_cover_any_orientation_is_fitted_and_bounded(self):
  """Own cover (docs/GAME_COVERS.md "Własna okładka"): a landscape Steam header or wide capsule chosen by the player is
  fitted whole and letterboxed into the portrait frame; Steam's capsule rule (portrait 1:1-1:3) is unchanged for the
  normal jobs; up to 4 MiB of input; sides beyond 4:1 or 1920 px refused."""
  l=self.library;l.cover_image_decode_any.argtypes=[ctypes.c_void_p,ctypes.c_size_t,ctypes.c_int,ctypes.c_void_p,ctypes.POINTER(DecodeInfo)]
  l.cover_image_decode_kind.argtypes=[ctypes.c_void_p,ctypes.c_size_t,ctypes.c_int,ctypes.c_void_p,ctypes.POINTER(DecodeInfo)]
  header=png(460,215,lambda x,y:(200,40,40))
  out=(ctypes.c_uint32*(420*630))();info=DecodeInfo()
  self.assertNotEqual(l.cover_image_decode_kind(header,len(header),1,out,ctypes.byref(info)),0);self.assertEqual(info.reason,3)
  self.assertEqual(l.cover_image_decode_any(header,len(header),1,out,ctypes.byref(info)),0)
  band=round(215*420/460);top=(630-band)//2
  self.assertEqual(out[0],BG);self.assertEqual(out[(top-2)*420+200],BG);self.assertEqual(rgb(out[315*420+200]),(200,40,40))
  thumb=(ctypes.c_uint32*(180*270))()
  self.assertEqual(l.cover_image_decode_any(header,len(header),0,thumb,ctypes.byref(info)),0);self.assertEqual(rgb(thumb[135*180+90]),(200,40,40))
  # a portrait SteamGridDB grid (PNG with padding over 2 MiB) is accepted only by the chosen-cover path
  big=png(600,900,lambda x,y:(10,200,90),padding=3*1024*1024)
  self.assertGreater(len(big),2*1024*1024)
  self.assertNotEqual(l.cover_image_decode_kind(big,len(big),1,out,ctypes.byref(info)),0)
  self.assertEqual(l.cover_image_decode_any(big,len(big),1,out,ctypes.byref(info)),0);self.assertEqual(rgb(out[315*420+210]),(10,200,90))
  for w,h in [(1000,200),(100,500),(2000,1000)]:
   bad=png(w,h,lambda x,y:(1,2,3))
   self.assertNotEqual(l.cover_image_decode_any(bad,len(bad),1,out,ctypes.byref(info)),0,(w,h));self.assertIn(info.reason,(2,3))   # > 1920: refused by the header limit
  huge=png(600,900,lambda x,y:(1,2,3),padding=4*1024*1024)
  self.assertNotEqual(l.cover_image_decode_any(huge,len(huge),1,out,ctypes.byref(info)),0)

if __name__=='__main__':unittest.main()
