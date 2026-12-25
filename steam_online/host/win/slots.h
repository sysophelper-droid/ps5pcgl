/* SPDX-License-Identifier: GPL-3.0-or-later */
/* DLL handles deny writes and deletion from measurement through sign-in.
 * Revalidate the in-memory table against those same measured hashes. */
static ShcSlots g_slots;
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
  int ok = ReadFile(f, &g_slots, sizeof g_slots, &n, 0) && n == sizeof g_slots &&
           ReadFile(f, &tail, 1, &extra, 0) && !extra;
  CloseHandle(f);
  return ok && SlotsValid();
}
