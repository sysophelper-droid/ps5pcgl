/* SPDX-License-Identifier: GPL-3.0-or-later */
/* DLL handles deny writes and deletion from measurement through sign-in.
 * Revalidate the in-memory table against those same measured hashes. */
#include "client_pe.h"
IMPORT DWORD WINAPI GetFileSize(HANDLE, DWORD*);
IMPORT void* WINAPI VirtualAlloc(void*, size_t, DWORD, DWORD);
IMPORT BOOL WINAPI VirtualFree(void*, size_t, DWORD);
IMPORT BOOL WINAPI ReadProcessMemory(HANDLE, const void*, void*, size_t, size_t*);
typedef struct {void *start,*allocation; DWORD initial; size_t length; DWORD state,protect,type;} Page;
IMPORT size_t WINAPI VirtualQuery(const void*, Page*, size_t);

static ShcSlots g_slots, g_expected;
static Image g_image;
static ShcGate g_gate;
static void *g_objects[SHC_OBJECTS];
static int g_bound;
static int SlotsValid(void) {
  return ShcTableValid(&g_slots, g_session.client_sha256, g_session.service_sha256, HOST_CEG);
}
static int ReadSlots(void) {
  WCHAR path[600];
  DWORD n, extra;
  char tail;
  if (!Join(path, 600, g_dir, HOST_CEG ? L"\\.slots32" : L"\\.slots64")) return 0;
  HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
  if (f == INVALID_HANDLE) return 0;
  ShcSlots next;
  int ok = ReadFile(f, &next, sizeof next, &n, 0) && n == sizeof next &&
           ReadFile(f, &tail, 1, &extra, 0) && !extra;
  CloseHandle(f);
  if (!ok || !ShcTableValid(&next, g_session.client_sha256, g_session.service_sha256, HOST_CEG)) return 0;
  if (g_bound) return !pe_diff(&next, &g_slots, sizeof next);
  g_expected = next;
  return 1;
}

/* The handoff hashes are checked against open, write-denying handles.
 * Independently derive the only acceptable indices from those same files. */
static int ResolveFile(const WCHAR *path, unsigned kind) {
  HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
  if (f == INVALID_HANDLE) return 0;
  DWORD high = 0, n = GetFileSize(f, &high), got = 0;
  uint8_t *p = !high && n && n <= (64u<<20) ? VirtualAlloc(0, n, 0x3000, 4) : 0;
  int ok = p && ReadFile(f, p, n, &got, 0) && got == n;
  CloseHandle(f);
  if (ok) {
    ShcSlots actual = {0};
    Image im;
    ShcSha256 h; uint8_t digest[32]; char hex[65];
    ShcSha256Init(&h); ShcSha256Update(&h, p, n); ShcSha256Final(&h, digest); ShcHex(digest, hex);
    ok = ShcSameHash(hex, kind == 2 ? g_session.service_sha256 : g_session.client_sha256) &&
         ShcResolve(&im, p, n, kind, &actual);
    if (ok && kind != 2) {
      memcpy(actual.client, hex, sizeof hex);
      if (HOST_CEG) memcpy(actual.service, g_session.service_sha256, sizeof actual.service);
      ok = ShcBind(&g_slots, &actual, &g_expected) && SlotsValid();
      if (ok) { g_image = im; g_bound = 1; }
    }
  }
  if (p) VirtualFree(p, 0, 0x8000);
  return ok;
}
/* VirtualQuery checks every region of each bounded, file-backed span
 * before replacing the raw views. Reject holes, guards and foreign pages. */
static int LiveSection(void *dll, Section *s, int code) {
  uintptr_t a = (uintptr_t)dll + s->va, end = a + s->n;
  s->p = (Bytes)a;
  while (a < end) {
    Page page;
    if (VirtualQuery((void*)a, &page, sizeof page) != sizeof page ||
        page.allocation != dll || page.state != 0x1000 || (page.protect & 0x101) ||
        !(page.protect & (code ? 0xe0 : 0xee)) || (uintptr_t)page.start > a ||
        page.length > UINTPTR_MAX - (uintptr_t)page.start ||
        (uintptr_t)page.start + page.length <= a) return 0;
    a = (uintptr_t)page.start + page.length;
  }
  return 1;
}
static uint64_t Vptr(void *obj) {
  uintptr_t v = 0;
  size_t n = 0;
  /* Objects may be allocated on Valve's heap. Never follow an unchecked
   * object pointer. Copy just one word using the OS's checked read. */
  if (!obj || (uintptr_t)obj % sizeof v) Fail("06");
  if (!ReadProcessMemory((HANDLE)(intptr_t)-1, obj, &v, sizeof v, &n) || n != sizeof v) Fail("02");
  if (!v) Fail("06");
  return v;
}
static int EngineOK(void *dll, void *engine) {
  if (!g_bound || !dll || g_image.w != sizeof(void*) || g_image.size > UINTPTR_MAX-(uintptr_t)dll) return 0;
  g_image.base = (uintptr_t)dll;
  g_objects[SHC_ENGINE] = engine;
  if (!LiveSection(dll, &g_image.text, 1) || !LiveSection(dll, &g_image.ro, 0) ||
      !LiveSection(dll, &g_image.data, 0)) Fail("02");
  return ShcObject(&g_image, &g_slots, SHC_ENGINE, Vptr(engine), &g_gate);
}
static int InterfacesOK(int user, int pipe) {
  uint64_t v[SHC_OBJECTS];
  for (unsigned i=0; i<SHC_OBJECTS; ++i) v[i]=Vptr(g_objects[i]);
  return ShcBeforeLogin(&g_image, &g_slots, v, user, pipe, &g_gate);
}
/* Publish BEGIN before even the first DllMain. PASSED replaces it before
 * sign-in, so a timeout during network work cannot count as a loader crash. */
static int g_trial;
static int ClientResult(int code) {
  WCHAR path[600], tmp[600];
  if (!Join(path,600,g_dir,L"\\.client-result") || !Join(tmp,600,g_dir,L"\\.client-result.tmp")) return 0;
  HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
  if (f == INVALID_HANDLE) return 0;
  char result[65]; DWORD count = 0;
  result[0] = (char)(code + HOST_CEG);
  memcpy(result+1,g_slots.client,64);
  int ok = WriteFile(f,result,sizeof result,&count,0) && count == sizeof result && FlushFileBuffers(f);
  if (!CloseHandle(f) || !ok || !MoveFileExW(tmp,path,MOVEFILE_REPLACE_EXISTING|8u)) {
    DeleteFileW(tmp);
    return 0;
  }
  g_trial = code;
  return 1;
}
static void EndFailure(const char *reason) {
  if (g_trial != SHC_BEGIN && g_trial != SHC_PASSED) return;
  if (ShcTextEqual(reason,"07")) ClientResult(SHC_MISMATCH);
  else if (ShcTextEqual(reason,"04") || ShcTextEqual(reason,"05") || ShcTextEqual(reason,"13"))
    ClientResult(SHC_LOAD_FAILED);
  else if (g_trial == SHC_BEGIN) ClientResult(SHC_RETRY);
}
static void Incompatible(void) { Fail("07"); }
static void *Slot(void *obj, int slot) {
  uint64_t v=Vptr(obj);
  if (slot<0 || slot>=SHC_SLOT_LIMIT || v<g_image.base || v-g_image.base>=g_image.size) Incompatible();
  uint64_t f=method(&g_image,(uint32_t)(v-g_image.base),(unsigned)slot);
  if (!f) Incompatible();
  for (unsigned i=0; i<SHC_OBJECTS; i++) if (obj==g_objects[i]) {
    if (g_gate.vptr[i]!=v) Incompatible();
    for (unsigned k=0; k<kSlotCount; k++)
      if (ShcClass(k)==i && g_slots.index[k]==slot && g_gate.entry[k]==g_image.base+f)
        return (void*)(uintptr_t)g_gate.entry[k];
    Incompatible();
  }
  /* Public, explicitly versioned Steamworks interfaces. */
  return (void*)(uintptr_t)(g_image.base+f);
}
