import ctypes as C
from pathlib import Path
import subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parent.parent
class Editor(C.Structure):_fields_=[('draft',C.c_char*129),('limited',C.c_int),('cursor',C.c_uint),('shift',C.c_uint8)]
class TextEditor(C.Structure):_fields_=[('draft',C.c_char*512),('limit',C.c_uint),('page',C.c_uint8),('limited',C.c_uint8),('error',C.c_int),('cursor',C.c_uint),('shift',C.c_uint8)]
SEARCH_SPACE,SEARCH_CLEAR=50,52
class SearchTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.tmp=tempfile.TemporaryDirectory();p=Path(cls.tmp.name)/'search.dylib';subprocess.run(['/usr/bin/clang','-std=c11','-O1','-Wall','-Wextra','-Werror','-shared','-fPIC',str(ROOT/'src/library_search.c'),str(ROOT/'src/i18n.c'),str(ROOT/'src/i18n_plural.c'),'-o',str(p)],check=True);cls.lib=C.CDLL(str(p));cls.lib.search_name_matches.argtypes=[C.c_char_p,C.c_char_p];cls.lib.search_editor_begin.argtypes=[C.POINTER(Editor),C.c_char_p];cls.lib.search_editor_key.argtypes=[C.POINTER(Editor),C.c_uint];cls.lib.search_query_valid.argtypes=[C.c_char_p]
 @classmethod
 def tearDownClass(cls):cls.tmp.cleanup()
 def matches(self,name,q):return self.lib.search_name_matches(name.encode(),q.encode())
 def test_case_and_substring(self):self.assertTrue(self.matches('Beyond: Two Souls','TWO SOULS'));self.assertFalse(self.matches('Beyond: Two Souls','souls two'))
 def test_polish_case_and_accentless_queries(self):
  for q in ['zazolc gesla jazn','ZAŻÓŁĆ','gĘśLą','jaźń']:self.assertTrue(self.matches('Zażółć gęślą jaźń',q),q)
 def test_query_is_literal_not_regex_or_glob(self):self.assertFalse(self.matches('Game 123','*'));self.assertTrue(self.matches('Game: 123','123'));self.assertTrue(self.matches("Tom's Game","tom's"))
 def test_empty_query_accepts_missing_name(self):self.assertTrue(self.matches('',''));self.assertFalse(self.matches('','x'))
 def test_valid_UTF8_limits(self):
  for q in ['a'*64,'ł'*64,''] :self.assertTrue(self.lib.search_query_valid(q.encode()))
  for q in [b'a'*65,b'x'*129,b'\xc0\xaf',b'\xed\xa0\x80',b'a\n',b'\xf4\x90\x80\x80']:self.assertFalse(self.lib.search_query_valid(q))
 def test_editor_removes_whole_polish_character(self):
  e=Editor();self.lib.search_editor_begin(C.byref(e),'ał'.encode());self.lib.search_editor_key(C.byref(e),51);self.assertEqual(e.draft,b'a');self.lib.search_editor_key(C.byref(e),51);self.lib.search_editor_key(C.byref(e),51);self.assertEqual(e.draft,b'')
 def test_editor_limits_and_can_recover_by_delete(self):
  e=Editor();self.lib.search_editor_begin(C.byref(e),('ł'*64).encode());self.assertEqual(self.lib.search_editor_key(C.byref(e),19),1);self.assertTrue(e.limited);self.lib.search_editor_key(C.byref(e),51);self.assertEqual(self.lib.search_editor_key(C.byref(e),10),0);self.assertEqual(len(e.draft.decode()),64)
 def test_caret_edits_on_utf8_boundaries(self):
  L=self.lib;e=Editor();L.search_editor_begin(C.byref(e),'zażółć'.encode());self.assertEqual(e.cursor,len('zażółć'.encode()))
  L.search_editor_edit(C.byref(e),1);L.search_editor_edit(C.byref(e),1);self.assertEqual(e.cursor,len('zażó'.encode()))   # two characters left
  L.search_editor_edit(C.byref(e),5);self.assertEqual(e.draft.decode(),'zażłć');self.assertEqual(e.cursor,len('zaż'.encode()))  # erase before
  L.search_editor_edit(C.byref(e),6);self.assertEqual(e.draft.decode(),'zażć')                                                # erase forward
  self.assertEqual(L.search_editor_insert(C.byref(e),'ę'.encode()),0);self.assertEqual(e.draft.decode(),'zażęć')
  L.search_editor_edit(C.byref(e),3);self.assertEqual(e.cursor,0);L.search_editor_edit(C.byref(e),1);self.assertEqual(e.cursor,0)
  L.search_editor_edit(C.byref(e),5);self.assertEqual(e.draft.decode(),'zażęć')                                                # nothing before
  L.search_editor_edit(C.byref(e),4);self.assertEqual(e.cursor,len('zażęć'.encode()));L.search_editor_edit(C.byref(e),2);self.assertEqual(e.cursor,len('zażęć'.encode()))
  L.search_editor_edit(C.byref(e),6);self.assertEqual(e.draft.decode(),'zażęć')                                                # nothing after
  L.search_editor_key(C.byref(e),SEARCH_CLEAR);self.assertEqual((e.draft,e.cursor),(b'',0));self.assertEqual(L.search_editor_edit(C.byref(e),99),-1)
 def test_caret_inside_a_character_is_moved_back(self):
  e=Editor();self.lib.search_editor_begin(C.byref(e),'ał'.encode());e.cursor=2;self.lib.search_editor_insert(C.byref(e),b'x');self.assertEqual(e.draft.decode(),'axł')
  e.cursor=200;self.lib.search_editor_insert(C.byref(e),b'y');self.assertEqual(e.draft.decode(),'axły')
 def test_insert_rejects_controls_and_several_characters(self):
  e=Editor();self.lib.search_editor_begin(C.byref(e),b'')
  for v in [b'',b'\n',b'\x7f',b'ab',b'\xc5',b'\xc2\x85']:self.assertEqual(self.lib.search_editor_insert(C.byref(e),v),-1,v)
  self.assertEqual(e.draft,b'')
 def test_insert_in_the_middle_respects_the_limit(self):
  e=Editor();self.lib.search_editor_begin(C.byref(e),('ł'*63).encode());e.cursor=2;self.assertEqual(self.lib.search_editor_insert(C.byref(e),b'a'),0)
  self.assertEqual(self.lib.search_editor_insert(C.byref(e),b'b'),1);self.assertTrue(e.limited);self.assertEqual(e.draft.decode(),'ła'+'ł'*62)
 def test_one_shot_shift_swaps_case_of_the_next_key(self):
  L=self.lib;e=Editor();L.search_editor_begin(C.byref(e),b'');L.search_editor_shift(C.byref(e));self.assertEqual(e.shift,1)
  L.search_editor_key(C.byref(e),SEARCH_SPACE);self.assertEqual(e.shift,1)            # space keeps it
  L.search_editor_key(C.byref(e),19);self.assertEqual(e.draft.decode(),' Ł');self.assertEqual(e.shift,0)
  L.search_editor_key(C.byref(e),0);self.assertEqual(e.draft.decode(),' Łq')
 def test_case_swap_table(self):
  self.lib.text_case_swap.restype=C.c_char_p
  for a,b in [('a','A'),('z','Z'),('Q','q'),('ą','Ą'),('Ż','ż'),('ó','Ó'),('1','1'),('#','#'),('Spacja','Spacja')]:self.assertEqual(self.lib.text_case_swap(a.encode()).decode(),b)
 def test_text_editor_caret_limit_and_page_shift(self):
  L=self.lib;t=TextEditor();L.text_editor_begin(C.byref(t),b'abc',5);self.assertEqual(t.cursor,3)
  L.text_editor_edit(C.byref(t),1);self.assertEqual(L.text_editor_insert(C.byref(t),'ś'.encode()),0);self.assertEqual(t.draft.decode(),'abśc')
  self.assertEqual(L.text_editor_insert(C.byref(t),b'x'),1);self.assertTrue(t.limited)
  L.text_editor_page(C.byref(t));L.text_editor_shift(C.byref(t));L.text_editor_edit(C.byref(t),3);L.text_editor_edit(C.byref(t),6);L.text_editor_edit(C.byref(t),6)
  self.assertEqual(L.text_editor_key(C.byref(t),10),0);self.assertEqual(t.draft.decode(),'qśc');self.assertEqual(t.shift,0)   # page ABC + Shift = q
  L.text_editor_set(C.byref(t),'żółw'.encode());self.assertEqual(t.draft.decode(),'żó');self.assertEqual(t.cursor,len('żó'.encode()))
 def test_trim_only_outer_spaces(self):
  q=C.create_string_buffer(129);q.value=b'  two  souls  ';self.lib.search_query_trim(q);self.assertEqual(q.value,b'two  souls')
