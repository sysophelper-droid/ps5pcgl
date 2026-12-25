/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Adapted from Leonardo Lobato, leolobato/playden-ps5 885008491202515f8c22ab4e5b3f8e2f7a8fa2ae. */
/* Playden's 32-bit Steam CEG host: steam-ceg.exe for the folder that holds Valve's Steam client files.
 *
 * Used in place of 64-bit steam.exe for games whose executables carry Steam CEG DRM (STEAM_DRM_IPC). Valve's
 * bin\SteamService.dll is 32-bit (PE32) and runs the dynamic CEG collector module that Valve's DRMS server requires
 * before returning the completed per-account executable. Running 32-bit steamclient.dll and bin\SteamService.dll
 * in-process lets Playden complete CEG binaries directly on the console, then answer the game's STEAM_DRM_IPC
 * startup handshake from the same Wine server ([helper]).
 *
 * Files, all in the game's bottle:
 *   C:\ps5pcgl\online-session.txt       read once, then deleted unless it says keep=1 (runtime/online_session.h); with
 *                                       chain=1 left to the program the launcher starts, as host.c does
 *   C:\ps5pcgl\online-session.next.txt  that program's session; its host takes it and deletes it
 *   C:\ps5pcgl\online-session.next.alive  "alive=<Unix seconds>" while the file above is held (core/shc.h)
 *   C:\ps5pcgl\steam-host.ready         written when the game may start: "ok", or "failed <reason>"
 *
 * No C runtime: kernel32 and advapi32 only (kernel32_x86.def, advapi32_x86.def). */

#include <stddef.h>
#include <stdint.h>

#include "shc.h"
#include "client_build.h"

#define kClientDll L"steamclient.dll"
#define kServiceDll L"bin\\SteamService.dll"

/* ---- Win32 ------------------------------------------------------------------------------------- */

typedef int BOOL;
typedef unsigned long DWORD;
typedef void* HANDLE;
typedef uint16_t WCHAR;
#define WINAPI __stdcall
#define IMPORT __declspec(dllimport)

typedef struct {
  void* debug_info;
  long lock_count;
  long recursion_count;
  HANDLE owning_thread;
  HANDLE lock_semaphore;
  uintptr_t spin_count;
} CRITICAL_SECTION;

IMPORT BOOL WINAPI CloseHandle(HANDLE);
IMPORT BOOL WINAPI FlushFileBuffers(HANDLE);
IMPORT HANDLE WINAPI CreateEventW(void*, BOOL, BOOL, const WCHAR*);
IMPORT HANDLE WINAPI CreateFileW(const WCHAR*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
IMPORT HANDLE WINAPI CreateSemaphoreW(void*, long, long, const WCHAR*);
IMPORT HANDLE WINAPI CreateThread(void*, size_t, DWORD (WINAPI*)(void*), void*, DWORD, DWORD*);
IMPORT BOOL WINAPI DeleteFileW(const WCHAR*);
IMPORT void WINAPI ExitProcess(unsigned);
IMPORT DWORD WINAPI GetCurrentProcessId(void);
IMPORT DWORD WINAPI GetLastError(void);
IMPORT DWORD WINAPI GetModuleFileNameW(HANDLE, WCHAR*, DWORD);
IMPORT HANDLE WINAPI GetModuleHandleW(const WCHAR*);
IMPORT void* WINAPI GetProcAddress(HANDLE, const char*);
IMPORT void WINAPI GetSystemTimeAsFileTime(uint64_t*);
IMPORT uint64_t WINAPI GetTickCount64(void);
IMPORT HANDLE WINAPI LoadLibraryW(const WCHAR*);
IMPORT BOOL WINAPI MoveFileExW(const WCHAR*, const WCHAR*, DWORD);
IMPORT HANDLE WINAPI OpenEventW(DWORD, BOOL, const WCHAR*);
IMPORT BOOL WINAPI ReadFile(HANDLE, void*, DWORD, DWORD*, void*);
IMPORT BOOL WINAPI ReleaseSemaphore(HANDLE, long, long*);
IMPORT BOOL WINAPI SetCurrentDirectoryW(const WCHAR*);
IMPORT BOOL WINAPI SetDllDirectoryW(const WCHAR*);
IMPORT BOOL WINAPI SetEnvironmentVariableW(const WCHAR*, const WCHAR*);
IMPORT BOOL WINAPI SetEvent(HANDLE);
IMPORT void WINAPI SetLastError(DWORD);
IMPORT DWORD WINAPI SleepEx(DWORD, BOOL);
IMPORT DWORD WINAPI WaitForSingleObject(HANDLE, DWORD);
IMPORT BOOL WINAPI WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);

IMPORT long WINAPI RegCloseKey(HANDLE);
IMPORT long WINAPI RegCreateKeyExW(HANDLE, const WCHAR*, DWORD, WCHAR*, DWORD, DWORD, void*, HANDLE*, DWORD*);
IMPORT long WINAPI RegOpenKeyExW(HANDLE, const WCHAR*, DWORD, DWORD, HANDLE*);
IMPORT long WINAPI RegQueryValueExW(HANDLE, const WCHAR*, DWORD*, DWORD*, void*, DWORD*);
IMPORT long WINAPI RegSetValueExW(HANDLE, const WCHAR*, DWORD, DWORD, const void*, DWORD);

#define GENERIC_READ 0x80000000ul
#define GENERIC_WRITE 0x40000000ul
#define FILE_SHARE_READ 1ul
#define FILE_SHARE_WRITE 2ul
#define FILE_SHARE_DELETE 4ul
#define FILE_APPEND_DATA 4ul
#define CREATE_ALWAYS 2ul
#define OPEN_EXISTING 3ul
#define INVALID_HANDLE ((HANDLE)(intptr_t)-1)
#define MOVEFILE_REPLACE_EXISTING 1ul
#define HKEY_CURRENT_USER ((HANDLE)(uintptr_t)0x80000001u)
#define HKEY_LOCAL_MACHINE ((HANDLE)(uintptr_t)0x80000002u)
#define KEY_READ 0x20019ul
#define KEY_SET_VALUE 2ul
#define KEY_WOW64_64KEY 0x0100ul
#define REG_SZ 1ul
#define REG_DWORD 4ul

void* memcpy(void* dst, const void* src, size_t n) {
  uint8_t* d = dst;
  const uint8_t* s = src;
  while (n--) *d++ = *s++;
  return dst;
}
void* memset(void* dst, int value, size_t n) {
  volatile uint8_t* d = dst; /* volatile: wiping a token must not be optimised away */
  while (n--) *d++ = (uint8_t)value;
  return dst;
}
int _fltused = 0;

/* ---- Text and logging -------------------------------------------------------------------------- */

static uint64_t g_started;
static WCHAR g_dir[520];
static ShcSession g_session;

static size_t Length(const char* s) {
  size_t n = 0;
  while (s[n]) ++n;
  return n;
}
static size_t WideLength(const WCHAR* s) {
  size_t n = 0;
  while (s[n]) ++n;
  return n;
}
static int Join(WCHAR* out, size_t cap, const WCHAR* a, const WCHAR* b) {
  const size_t an = WideLength(a), bn = WideLength(b);
  if (an + bn + 1 > cap) return 0;
  memcpy(out, a, an * sizeof(WCHAR));
  memcpy(out + an, b, (bn + 1) * sizeof(WCHAR));
  return 1;
}
static void Widen(WCHAR* out, size_t cap, const char* s) {
  size_t i = 0;
  for (; s[i] && i + 1 < cap; ++i) out[i] = (WCHAR)(uint8_t)s[i];
  out[i] = 0;
}
static int EqualText(const char* a, const char* b) {
  size_t i = 0;
  for (; a[i] && b[i]; ++i)
    if (a[i] != b[i]) return 0;
  return a[i] == b[i];
}
typedef struct {
  char text[512];
  size_t n;
} Line;
static void Put(Line* l, const char* s) {
  while (*s && l->n + 2 < sizeof l->text) l->text[l->n++] = *s++;
}
static void PutWide(Line* l, const WCHAR* s) {
  for (size_t i = 0; s[i] && l->n + 2 < sizeof l->text; ++i)
    l->text[l->n++] = (s[i] >= 32 && s[i] < 127) ? (char)s[i] : '?';
}
static void PutNumber(Line* l, uint64_t v) {
  char d[24];
  int n = 0;
  do d[n++] = (char)('0' + (unsigned)(v % 10)), v /= 10;
  while (v);
  while (n && l->n + 2 < sizeof l->text) l->text[l->n++] = d[--n];
}
/* No persistent per-title log, including paths, app IDs or achievements. */
static void Emit(Line* l) { l->n = 0; }
static void Log(const char* s) {
  Line l = {{0}, 0};
  Put(&l, s);
  Emit(&l);
}
static void LogValue(const char* s, uint64_t v) {
  Line l = {{0}, 0};
  Put(&l, s);
  PutNumber(&l, v);
  Emit(&l);
}

static void Step(const char* text) { (void)text; }

static int ClientResult(int code);
static void EndFailure(const char *reason);
static void Ready(const char* status) {
  static int done;
  DWORD written = 0;
  HANDLE file;
  if (done) return;
  done = 1;
  file = CreateFileW(L"C:\\ps5pcgl\\steam-host.ready.tmp", GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
  if (file != INVALID_HANDLE) {
    DWORD n = (DWORD)Length(status);
    int complete = WriteFile(file, status, n, &written, 0) && written == n &&
                    WriteFile(file, "\n", 1, &written, 0) && written == 1 && FlushFileBuffers(file);
    if (!CloseHandle(file) || !complete) return;
    if (MoveFileExW(L"C:\\ps5pcgl\\steam-host.ready.tmp", L"C:\\ps5pcgl\\steam-host.ready", MOVEFILE_REPLACE_EXISTING) && ShcTextEqual(status,"ok")) ClientResult(SHC_READY);
  }
  {
    Line l = {{0}, 0};
    Put(&l, "ready: ");
    Put(&l, status);
    Put(&l, " at ms=");
    PutNumber(&l, GetTickCount64() - g_started);
    Emit(&l);
  }
}

static void DropNextSession(void);

/* Only two-digit stage constants cross the title boundary. */
static void Fail(const char* reason) {
  EndFailure(reason);
  Line l = {{0}, 0};
  ShcWipeSession(&g_session);
  DropNextSession();
  Put(&l, "failed ");
  Put(&l, reason);
  l.text[l.n] = 0;
  Ready(l.text);
  ExitProcess(0);
}

/* ---- Session & SHA-256 verification ------------------------------------------------------------ */

/* The session Playden hands over, and the one a launcher's host leaves to the program the launcher starts: the same
 * steps as host.c (core/shc.h ShcSessionAfterRead). */
#define HOST_CEG 1
#include "slots.h"

#define kHandoffPath L"C:\\ps5pcgl\\online-session.txt"
#define kNextPath L"C:\\ps5pcgl\\online-session.next.txt"
#define kAlivePath L"C:\\ps5pcgl\\online-session.next.alive"
#define kAliveTemporaryPath L"C:\\ps5pcgl\\online-session.next.alive.tmp"

static int g_passing_on;
static uint64_t g_alive_due;

static int64_t UnixNow(void) {
  uint64_t ticks = 0; /* FILETIME: 100 ns since 1601 */
  GetSystemTimeAsFileTime(&ticks);
  return ShcFileTimeToUnix(ticks);
}

static int WriteAlive(void) {
  char text[40];
  DWORD written = 0;
  const size_t n = ShcAliveStamp(UnixNow(), text, sizeof text);
  HANDLE file;
  int ok;
  if (!n) return 0;
  file = CreateFileW(kAliveTemporaryPath, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
  if (file == INVALID_HANDLE) return 0;
  ok = WriteFile(file, text, (DWORD)n, &written, 0) && written == n;
  CloseHandle(file);
  ok = ok && MoveFileExW(kAliveTemporaryPath, kAlivePath, MOVEFILE_REPLACE_EXISTING);
  if (!ok) DeleteFileW(kAliveTemporaryPath);
  return ok;
}

static void DropNextSession(void) {
  g_passing_on = 0;
  DeleteFileW(kNextPath);
  DeleteFileW(kAlivePath);
  DeleteFileW(kAliveTemporaryPath);
}

static void KeepAlive(void) {
  const uint64_t now = GetTickCount64();
  if (!g_passing_on || now < g_alive_due) return;
  g_alive_due = now + SHC_NEXT_STAMP_SECONDS * 1000u;
  if (!WriteAlive()) LogValue("session: the next program's stamp was NOT written, error=", GetLastError());
}

static HANDLE OpenNextSession(void) {
  static char stamp[64];
  DWORD read = 0;
  int64_t gap = -1;
  int fresh = 0;
  HANDLE file = CreateFileW(kNextPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, 0, OPEN_EXISTING, 0, 0);
  HANDLE alive;
  if (file == INVALID_HANDLE) {
    DeleteFileW(kAlivePath);
    return INVALID_HANDLE;
  }
  alive = CreateFileW(kAlivePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, 0, OPEN_EXISTING, 0, 0);
  if (alive != INVALID_HANDLE) {
    if (!ReadFile(alive, stamp, sizeof stamp - 1, &read, 0)) read = 0;
    CloseHandle(alive);
    fresh = ShcAliveFresh(stamp, read, UnixNow(), &gap);
  }
  {
    Line l = {{0}, 0};
    Put(&l, fresh ? "session: taken from the launcher's host, its stamp is seconds old: "
                  : "session: a launcher's left one removed, not for this start; its stamp is seconds old: ");
    if (gap < 0) Put(&l, "none");
    else if (gap > 1000000) Put(&l, "many");
    else PutNumber(&l, (uint64_t)gap);
    Emit(&l);
  }
  if (!fresh) {
    CloseHandle(file);
    DropNextSession();
    return INVALID_HANDLE;
  }
  return file;
}

static int ReadSession(void) {
  static char text[12288];
  DWORD read = 0;
  int ok, after, taken_over = 0;
  HANDLE file = CreateFileW(kHandoffPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, 0, OPEN_EXISTING, 0, 0);
  if (file == INVALID_HANDLE) {
    file = OpenNextSession();
    taken_over = file != INVALID_HANDLE;
  }
  if (file == INVALID_HANDLE) return 0;
  if (!ReadFile(file, text, sizeof text - 1, &read, 0) || read == sizeof text - 1) read = 0;
  CloseHandle(file);
  ok = ShcParseSession(text, read, &g_session);
  after = ShcSessionAfterRead(&g_session, taken_over);
  ok = ShcSessionAccepted(&g_session, ok, taken_over, UnixNow());
  if (!ok) after = SHC_SESSION_DELETE;
  memset(text, 0, sizeof text);
  if (taken_over) {
    if (!DeleteFileW(kNextPath)) LogValue("session: the next program's file was NOT deleted, error=", GetLastError());
    else Log("session: taken from the launcher's host, file deleted");
    DropNextSession();
  } else if (after == SHC_SESSION_PASS_ON) {
    /* As host.c: the file leaves Playden's name before the stamp is written. */
    DeleteFileW(kAlivePath);
    if (MoveFileExW(kHandoffPath, kNextPath, MOVEFILE_REPLACE_EXISTING) && WriteAlive()) {
      g_passing_on = 1;
      g_alive_due = GetTickCount64() + SHC_NEXT_STAMP_SECONDS * 1000u;
      Log("session: read, held for the program the launcher starts");
    } else {
      LogValue("session: could not hold it for the program the launcher starts, error=", GetLastError());
      DeleteFileW(kHandoffPath);
      DropNextSession();
    }
  } else {
    if (after == SHC_SESSION_DELETE && !DeleteFileW(kHandoffPath)) ok = 0;
    DropNextSession();
  }
  return ok;
}

/* Verifies path against expected SHA-256 and returns the FILE_SHARE_READ-only handle in *keep_open so the file
 * cannot be opened for write while LoadLibraryW maps it. The original handles stay open through sign-in. */
static int FileMatchesSha256(const WCHAR* path, const char* expected, HANDLE* keep_open) {
  static uint8_t buffer[16384];
  ShcSha256 sha;
  uint8_t raw[32];
  char digest[65];
  DWORD read = 0;
  HANDLE file;
  *keep_open = INVALID_HANDLE;
  if (!expected[0]) {
    Log("verify: no expected SHA-256 in session");
    return 0;
  }
  file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
  if (file == INVALID_HANDLE) {
    LogValue("verify: cannot open DLL, error=", GetLastError());
    return 0;
  }
  ShcSha256Init(&sha);
  do {
    if (!ReadFile(file, buffer, sizeof buffer, &read, 0)) { CloseHandle(file); return 0; }
    if (read) ShcSha256Update(&sha, buffer, read);
  } while (read);
  ShcSha256Final(&sha, raw);
  ShcHex(raw, digest);
  if (!EqualText(digest, expected)) {
    CloseHandle(file);
    return 0;
  }
  *keep_open = file;
  return 1;
}

/* ---- Registry & environment -------------------------------------------------------------------- */

static void SetRegValue(HANDLE root, const WCHAR* key, const WCHAR* name, DWORD type, const void* data, DWORD size) {
  HANDLE h = 0;
  if (RegCreateKeyExW(root, key, 0, 0, 0, KEY_SET_VALUE, 0, &h, 0) != 0) return;
  RegSetValueExW(h, name, 0, type, data, size);
  RegCloseKey(h);
}
static void SetRegText(HANDLE root, const WCHAR* key, const WCHAR* name, const WCHAR* value) {
  SetRegValue(root, key, name, REG_SZ, value, (DWORD)((WideLength(value) + 1) * sizeof(WCHAR)));
}
static void SetRegDword(HANDLE root, const WCHAR* key, const WCHAR* name, DWORD value) {
  SetRegValue(root, key, name, REG_DWORD, &value, sizeof value);
}

static void EnsureMachineGuid(DWORD wow64_flag) {
  static const WCHAR kCrypto[] = L"SOFTWARE\\Microsoft\\Cryptography";
  static const WCHAR kFallbackGuid[] = L"4ff91f48-afc8-48c4-bcc6-a64f97d29ad9";
  HANDLE hk = 0;
  DWORD sz = 0, ty = 0;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kCrypto, 0, KEY_READ | wow64_flag, &hk) == 0) {
    const long qr = RegQueryValueExW(hk, L"MachineGuid", 0, &ty, 0, &sz);
    RegCloseKey(hk);
    if (qr == 0 && sz > sizeof(WCHAR)) return;
  }
  if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kCrypto, 0, 0, 0, KEY_SET_VALUE | wow64_flag, 0, &hk, 0) == 0) {
    RegSetValueExW(hk, L"MachineGuid", 0, REG_SZ, kFallbackGuid,
                   (DWORD)((WideLength(kFallbackGuid) + 1) * sizeof(WCHAR)));
    RegCloseKey(hk);
  }
}

static void SetEnvironment(void) {
  static WCHAR slashes[520], num[24], acct[160];
  {
    Line d = {{0}, 0};
    PutNumber(&d, g_session.app_id);
    d.text[d.n] = 0;
    Widen(num, 24, d.text);
  }
  Widen(acct, 160, g_session.account);
  for (size_t i = 0; g_dir[i]; ++i) slashes[i] = g_dir[i] == '\\' ? '/' : g_dir[i];
  slashes[WideLength(g_dir)] = 0;
  SetEnvironmentVariableW(L"SteamPath", g_dir);
  SetEnvironmentVariableW(L"ValvePlatformMutex", slashes);
  SetEnvironmentVariableW(L"SteamAppId", num);
  SetEnvironmentVariableW(L"SteamGameId", num);
  SetEnvironmentVariableW(L"SteamUser", acct);
  SetEnvironmentVariableW(L"SteamAppUser", acct);
  SetEnvironmentVariableW(L"SteamClientLaunch", L"1");
  SetEnvironmentVariableW(L"SteamEnv", L"1");
  SetEnvironmentVariableW(L"STEAM_ENABLE_SHADER_CACHE_MANAGEMENT", L"0");
}

static void WriteRegistry(void) {
  static const WCHAR kSteam[] = L"Software\\Valve\\Steam";
  static const WCHAR kActive[] = L"Software\\Valve\\Steam\\ActiveProcess";
  static WCHAR path[600];
  if (Join(path, 600, g_dir, L"\\steamclient.dll")) SetRegText(HKEY_CURRENT_USER, kActive, L"SteamClientDll", path);
  if (Join(path, 600, g_dir, L"\\steamclient64.dll"))
    SetRegText(HKEY_CURRENT_USER, kActive, L"SteamClientDll64", path);
  SetRegDword(HKEY_CURRENT_USER, kActive, L"pid", GetCurrentProcessId());
  SetRegText(HKEY_CURRENT_USER, kActive, L"Universe", L"Public");
  SetRegText(HKEY_CURRENT_USER, kSteam, L"SteamPath", g_dir);
  if (Join(path, 600, g_dir, L"\\steam-ceg.exe")) SetRegText(HKEY_CURRENT_USER, kSteam, L"SteamExe", path);
  SetRegText(HKEY_LOCAL_MACHINE, kSteam, L"InstallPath", g_dir);
  SetRegDword(HKEY_LOCAL_MACHINE, kSteam, L"SteamPID", GetCurrentProcessId());
  SetRegText(HKEY_LOCAL_MACHINE, L"Software\\WOW6432Node\\Valve\\Steam", L"InstallPath", g_dir);
  EnsureMachineGuid(0);
  EnsureMachineGuid(KEY_WOW64_64KEY);
}

/* ---- STEAM_DRM_IPC responder ------------------------------------------------------------------- */

typedef struct {
  uint16_t len;
  uint16_t max;
  WCHAR* buf;
} NtUnicodeString;
typedef struct {
  uint32_t len;
  HANDLE root;
  NtUnicodeString* name;
  uint32_t attr;
  void* sd;
  void* sqos;
} NtObjectAttributes;
typedef struct {
  NtUnicodeString name;
  NtUnicodeString type_name;
} NtObjDirInfo;
typedef long (WINAPI* NtOpenDirFn)(HANDLE*, DWORD, NtObjectAttributes*);
typedef long (WINAPI* NtQueryDirFn)(HANDLE, void*, DWORD, uint8_t, uint8_t, DWORD*, DWORD*);

static int WideHasPrefix(const WCHAR* s, size_t n, const WCHAR* p) {
  for (size_t i = 0; p[i]; ++i)
    if (i >= n || s[i] != p[i]) return 0;
  return 1;
}

static HANDLE FindAckEventInDir(NtOpenDirFn open_dir, NtQueryDirFn query_dir, const WCHAR* dir_path) {
  static uint8_t buf[1024];
  static WCHAR ev_name[260];
  NtUnicodeString udir = {(uint16_t)(WideLength(dir_path) * 2), (uint16_t)((WideLength(dir_path) + 1) * 2),
                          (WCHAR*)dir_path};
  NtObjectAttributes oa = {sizeof oa, 0, &udir, 0, 0, 0};
  HANDLE dir = 0;
  DWORD ctx = 0, ret_len = 0;
  uint8_t restart = 1;
  if (open_dir(&dir, 1, &oa) != 0 || !dir) return 0;
  while (query_dir(dir, buf, sizeof buf, 1, restart, &ctx, &ret_len) == 0) {
    NtObjDirInfo* info = (NtObjDirInfo*)buf;
    const size_t chars = info->name.len / 2;
    restart = 0;
    if (info->name.buf && chars < 259 && WideHasPrefix(info->name.buf, chars, L"STEAM_START_ACK_EVENT")) {
      memcpy(ev_name, info->name.buf, chars * sizeof(WCHAR));
      ev_name[chars] = 0;
      CloseHandle(dir);
      return OpenEventW(2 /* EVENT_MODIFY_STATE */, 0, ev_name);
    }
  }
  CloseHandle(dir);
  return 0;
}

static HANDLE g_ipc_ready_ev;
static volatile int g_ipc_ready_ok;

static DWORD WINAPI DrmIpcThread(void* unused) {
  HANDLE ntdll = GetModuleHandleW(L"ntdll.dll");
  NtOpenDirFn open_dir = ntdll ? (NtOpenDirFn)GetProcAddress(ntdll, "NtOpenDirectoryObject") : 0;
  NtQueryDirFn query_dir = ntdll ? (NtQueryDirFn)GetProcAddress(ntdll, "NtQueryDirectoryObject") : 0;
  HANDLE consume = CreateSemaphoreW(0, 0, 512, L"STEAM_DIPC_CONSUME");
  /* Valve's CEG stub spells this semaphore "SREAM_DIPC_PRODUCE". */
  HANDLE produce = CreateSemaphoreW(0, 1, 512, L"SREAM_DIPC_PRODUCE");
  (void)unused;
  if (!open_dir || !query_dir || !consume || !produce) {
    if (consume) CloseHandle(consume);
    if (produce) CloseHandle(produce);
    Log("drm-ipc: failed to initialize");
    if (g_ipc_ready_ev) SetEvent(g_ipc_ready_ev);
    return 0;
  }
  g_ipc_ready_ok = 1;
  Log("drm-ipc: responder ready");
  if (g_ipc_ready_ev) SetEvent(g_ipc_ready_ev);
  for (;;) {
    HANDLE ev = 0;
    long prev = 0;
    if (WaitForSingleObject(consume, 0xffffffffu) != 0) break;
    ev = FindAckEventInDir(open_dir, query_dir, L"\\BaseNamedObjects\\Session\\1");
    if (!ev) ev = FindAckEventInDir(open_dir, query_dir, L"\\BaseNamedObjects");
    if (ev) {
      SetEvent(ev);
      CloseHandle(ev);
      Log("drm-ipc: acknowledged game handshake");
    } else {
      Log("drm-ipc: no ack event found");
    }
    ReleaseSemaphore(produce, 1, &prev);
  }
  CloseHandle(consume);
  CloseHandle(produce);
  return 0;
}

/* ---- Steam client callbacks & 32-bit vtable calls ---------------------------------------------- */

typedef struct {
  int user;
  int id;
  void* data;
  int size;
} CallbackMessage;

enum {
  kCbDrmDownloadFinished = 1020025, /* 0xf9079 */
};

static BOOL (__cdecl* g_get_cb)(int, CallbackMessage*, int*);
static void (__cdecl* g_free_cb)(int);
static int g_pipe;
static ShcCegWait g_ceg_wait;



static void Pump(void) {
  CallbackMessage m;
  int call = 0;
  KeepAlive();
  if (!g_get_cb || !g_free_cb) return;
  for (int i = 0; i < 256 && g_get_cb(g_pipe, &m, &call); ++i) {
    if (m.id == kCbDrmDownloadFinished) {
      const uint32_t er = (m.data && m.size >= 4) ? *(const uint32_t*)m.data : 2u;
      ShcCegWaitRecord(&g_ceg_wait, er);
      LogValue("ceg: download finished, EResult=", er);
    }
    g_free_cb(g_pipe);
  }
}

static int WaitLoggedOn(void* user, uint64_t deadline) {
  typedef uint8_t (__thiscall* LoggedOnFn)(void*);
  LoggedOnFn fn = (LoggedOnFn)Slot(user, g_slots.index[kUserLoggedOn]);
  while (GetTickCount64() < deadline) {
    Pump();
    if (fn(user)) return 1;
    SleepEx(50, 1);
  }
  return 0;
}

/* ---- Entry point ------------------------------------------------------------------------------- */

void WINAPI Entry(void) {
  static WCHAR client_path[600], service_path[600];
  HANDLE svc, client, client_hold = INVALID_HANDLE, service_hold = INVALID_HANDLE;
  void *engine, *user;
  int user_handle, err = 0, logged_on = 0;
  DWORD n, cut = 0;
  const uint64_t started = GetTickCount64();
  /* Single overall budget coordinated with kSteamCegHostWaitSeconds (120 s), leaving headroom for Wine startup. */
  const uint64_t overall = started + 105000u;
  g_started = started;

  DeleteFileW(L"C:\\ps5pcgl\\steam-host.ready");
  n = GetModuleFileNameW(0, g_dir, 512);
  for (DWORD i = 0; i < n; ++i)
    if (g_dir[i] == '\\' || g_dir[i] == '/') cut = i;
  g_dir[cut] = 0;
  {
    Line l = {{0}, 0};
    Put(&l, "start: ps5pcgl-steam-ceg-host pid=");
    PutNumber(&l, GetCurrentProcessId());
    Put(&l, " folder=");
    PutWide(&l, g_dir);
    Emit(&l);
  }

  if (!ReadSession()) Fail("01");

  if (!Join(client_path, 600, g_dir, L"\\" kClientDll) || !Join(service_path, 600, g_dir, L"\\" kServiceDll))
    Fail("02");
  if (!ReadSlots()) Fail("03");
  if (!ShcClientAccepted(g_session.client_sha256, g_session.service_sha256, 1) ||
      !FileMatchesSha256(client_path, g_session.client_sha256, &client_hold) ||
      !FileMatchesSha256(service_path, g_session.service_sha256, &service_hold)) {
    if (client_hold != INVALID_HANDLE) CloseHandle(client_hold);
    if (service_hold != INVALID_HANDLE) CloseHandle(service_hold);
    Fail("03");
  }

  if (!ResolveFile(client_path, 1) || !ResolveFile(service_path, 2)) Fail("03");
  SetEnvironment();
  WriteRegistry();
  SetCurrentDirectoryW(g_dir);
  SetDllDirectoryW(g_dir);

  /* Start Valve's 32-bit SteamService.dll in-process so RequestCustomBinaries can run its collector. */
  if (!ClientResult(SHC_BEGIN)) Fail("02");
  svc = LoadLibraryW(service_path);
  if (!svc) {
    CloseHandle(client_hold);
    LogValue("service: cannot load SteamService.dll, error=", GetLastError());
    Fail("13");
  }
  {
    typedef void* (__cdecl* StartFn)(const char*);
    StartFn start = (StartFn)GetProcAddress(svc, "SteamService_StartThread");
    if (start) {
      Line nm = {{0}, 0};
      Put(&nm, "SteamClientService_");
      PutNumber(&nm, GetCurrentProcessId());
      nm.text[nm.n] = 0;
      void* ok = start(nm.text);
      LogValue("service: StartThread=", (uintptr_t)ok);
    } else {
      Log("service: no SteamService_StartThread export");
    }
  }

  client = LoadLibraryW(client_path);
  if (!client) {
    LogValue("client: cannot load steamclient.dll, error=", GetLastError());
    Fail("04");
  }
  {
    typedef void* (__cdecl* CreateIfaceFn)(const char*, int*);
    typedef int (__thiscall* CreateGlobalFn)(void*, int*);
    typedef void* (__thiscall* GetIfaceFn)(void*, int, int);
    CreateIfaceFn create = (CreateIfaceFn)GetProcAddress(client, "CreateInterface");
    g_get_cb = (BOOL (__cdecl*)(int, CallbackMessage*, int*))GetProcAddress(client, "Steam_BGetCallback");
    g_free_cb = (void (__cdecl*)(int))GetProcAddress(client, "Steam_FreeLastCallback");
    engine = create ? create("CLIENTENGINE_INTERFACE_VERSION005", &err) : 0;
    if (!engine) Fail("05");
    if (!EngineOK(client, engine)) Incompatible();
    if (!g_get_cb || !g_free_cb) {
      ShcWipeSession(&g_session);
      Fail("05");
    }
    user_handle = ((CreateGlobalFn)Slot(engine, g_slots.index[kEngineCreateGlobalUser]))(engine, &g_pipe);
    if (!user_handle || !g_pipe) Fail("06");
    typedef void* (__thiscall* GetUtilsFn)(void*, int);
    g_objects[SHC_USER] = user = ((GetIfaceFn)Slot(engine, g_slots.index[kEngineGetUser]))(engine, user_handle, g_pipe);
    g_objects[SHC_FRIENDS] = ((GetIfaceFn)Slot(engine, g_slots.index[kEngineGetFriends]))(engine, user_handle, g_pipe);
    g_objects[SHC_UTILS] = ((GetUtilsFn)Slot(engine, g_slots.index[kEngineGetUtils]))(engine, g_pipe);
    g_objects[SHC_SHARED] = ((GetIfaceFn)Slot(engine, g_slots.index[kEngineGetSharedConnection]))(engine, user_handle, g_pipe);
    if (!InterfacesOK(user_handle, g_pipe)) Incompatible();
    if (!ClientResult(SHC_PASSED)) Fail("02");
  }
  LogValue("client: global user pipe=", (unsigned)g_pipe);
  Step("Steam: client loaded");


  {
    typedef void (__thiscall* SetTokenFn)(void*, const char*, const char*);
    typedef void (__thiscall* LogOnFn)(void*, uint64_t);
    typedef void (__thiscall* LogOffFn)(void*);
    HANDLE check = INVALID_HANDLE;
    if (!SlotsValid() || !ReadSlots()) Fail("03");
    if (!FileMatchesSha256(client_path, g_session.client_sha256, &check)) Fail("03");
    CloseHandle(check);
    if (!FileMatchesSha256(service_path, g_session.service_sha256, &check)) Fail("03");
    CloseHandle(check);
    if (!InterfacesOK(user_handle, g_pipe)) Incompatible();
    ((SetTokenFn)Slot(user, g_slots.index[kUserSetLoginToken]))(user, g_session.token, g_session.account);
    Step("Steam: signing in");
    ((LogOnFn)Slot(user, g_slots.index[kUserLogOn]))(user, g_session.steam_id);
    logged_on = WaitLoggedOn(user, started + 30000u < overall ? started + 30000u : overall);
    memset(g_session.token, 0, sizeof g_session.token);
    if (!logged_on) {
      ((LogOffFn)Slot(user, g_slots.index[kUserLogOff]))(user);
      Fail("08");
    }
  }
  LogValue("logon: signed in at ms=", GetTickCount64() - g_started);
  Step("Steam: signed in");
  WriteRegistry();

  if (g_session.app_id) {
    /* Complete any stripped CEG binaries via Valve's DRMS before the game starts. */
    {
      typedef int (__thiscall* ReqFn)(void*, uint32_t, uint8_t, uint8_t, uint32_t*);
      ReqFn request = (ReqFn)Slot(user, g_slots.index[kUserRequestCustomBinaries]);
      const uint64_t now = GetTickCount64();
      const uint64_t retry_dl = now + 10000u < overall ? now + 10000u : overall;
      uint32_t jobs = 0;
      int er = 0;
      for (;;) {
        jobs = 0;
        er = request(user, g_session.app_id, 0, 1, &jobs);
        if (er != 9 /* k_EResultFileNotFound while app info settles */ || GetTickCount64() >= retry_dl) break;
        for (int i = 0; i < 10; ++i) {
          Pump();
          SleepEx(50, 1);
        }
      }
      {
        Line l = {{0}, 0};
        Put(&l, "ceg: RequestCustomBinaries er=");
        PutNumber(&l, (uint32_t)er);
        Put(&l, " jobs=");
        PutNumber(&l, jobs);
        Put(&l, " at ms=");
        PutNumber(&l, GetTickCount64() - g_started);
        Emit(&l);
      }
      ShcCegWaitInit(&g_ceg_wait, er == 1 ? jobs : 0);
      if (er == 1 && jobs > 0) {
        Step("Steam: preparing game files");
        while (GetTickCount64() < overall && !ShcCegWaitDone(&g_ceg_wait)) {
          Pump();
          SleepEx(50, 1);
        }
      }
      {
        const char* ceg_err = ShcCegWaitOutcome(er, &g_ceg_wait);
        if (ceg_err) {
          LogValue("ceg: failed first_error=", g_ceg_wait.first_error);
          Fail("11");
        }
      }
    }
  }

  {
    DWORD tid = 0;
    HANDLE th;
    g_ipc_ready_ev = CreateEventW(0, 1, 0, 0);
    th = g_ipc_ready_ev ? CreateThread(0, 0, DrmIpcThread, 0, 0, &tid) : 0;
    if (!th || WaitForSingleObject(g_ipc_ready_ev, 5000u) != 0 || !g_ipc_ready_ok) {
      if (th) CloseHandle(th);
      if (g_ipc_ready_ev) CloseHandle(g_ipc_ready_ev);
      Fail("12");
    }
    CloseHandle(th);
    CloseHandle(g_ipc_ready_ev);
    g_ipc_ready_ev = 0;
  }
  Ready("ok");
  Step("Steam: ready");
  for (;;) {
    Pump();
    SleepEx(50, 1);
  }
}
