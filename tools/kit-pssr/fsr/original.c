/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "original.h"

#include <stdarg.h>
#include <stdio.h>
#include <windows.h>

extern IMAGE_DOS_HEADER __ImageBase;

void fsr_log(const char *format, ...) {
  char text[600];
  va_list args;
  const int head = snprintf(text, sizeof(text), "playden-fsr: ");
  va_start(args, format);
  int length = head + vsnprintf(text + head, sizeof(text) - (size_t)head - 1, format, args);
  va_end(args);
  if (length > (int)sizeof(text) - 2) length = (int)sizeof(text) - 2;
  text[length++] = '\n';
  text[length] = 0;
  static int(__cdecl * output)(const char *);
  if (!output)
    output = (int(__cdecl *)(const char *))(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "__wine_dbg_output");
  if (output)
    output(text);
  else
    OutputDebugStringA(text);
}

/* Wine keeps one module per file, and this library is loaded under the game's file (a built-in library with the
 * file's name goes first). A copy under another name is another file, and no built-in has its name. */
static bool is_builtin(const wchar_t *path) {
  char head[0x60] = {0};
  DWORD got = 0;
  HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
  if (file == INVALID_HANDLE_VALUE) return true;
  const BOOL ok = ReadFile(file, head, sizeof(head), &got, NULL);
  CloseHandle(file);
  return !ok || got < sizeof(head) || !memcmp(head + 0x40, "Wine builtin DLL", 16) ||
         !memcmp(head + 0x40, "Wine placeholder DLL", 20);
}

static bool copy_if_changed(const wchar_t *from, const wchar_t *to) {
  WIN32_FILE_ATTRIBUTE_DATA a, b;
  if (!GetFileAttributesExW(from, GetFileExInfoStandard, &a)) return false;
  if (GetFileAttributesExW(to, GetFileExInfoStandard, &b) && a.nFileSizeLow == b.nFileSizeLow &&
      a.nFileSizeHigh == b.nFileSizeHigh && !CompareFileTime(&a.ftLastWriteTime, &b.ftLastWriteTime))
    return true;
  /* CopyFile keeps the time of the last write. */
  return CopyFileW(from, to, FALSE) != 0;
}

static FfxLibrary library;
static bool library_found;
static INIT_ONCE library_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK load_original(PINIT_ONCE once, void *context, void **out) {
  (void)once, (void)context, (void)out;
  static wchar_t path[1024], folder[1024], copy[1200], pattern[1200], from[1400];
  const DWORD length = GetModuleFileNameW((HMODULE)&__ImageBase, path, ARRAYSIZE(path));
  if (!length || length >= ARRAYSIZE(path)) return TRUE;
  if (is_builtin(path)) {
    fsr_log("the game has no library of its own at %ls", path);
    return TRUE;
  }
  wchar_t *name = wcsrchr(path, L'\\');
  if (!name) return TRUE;

  /* One folder per game folder, kept: the copies are made once. */
  uint64_t hash = 0xcbf29ce484222325ull;
  for (const wchar_t *at = path; at < name; at++) hash = (hash ^ (uint64_t)towlower(*at)) * 0x100000001b3ull;
  const DWORD temp = GetTempPathW(ARRAYSIZE(folder) - 64, folder);
  if (!temp || temp > ARRAYSIZE(folder) - 64) return TRUE;
  wcscat(folder, L"playden-fsr");
  CreateDirectoryW(folder, NULL);
  swprintf(folder + wcslen(folder), 32, L"\\%016llx", (unsigned long long)hash);
  CreateDirectoryW(folder, NULL);

  /* AMD's loader library looks for the effects' own libraries beside itself. */
  *name = 0;
  swprintf(pattern, ARRAYSIZE(pattern), L"%ls\\amd_fidelityfx_*.dll", path);
  WIN32_FIND_DATAW found;
  HANDLE find = FindFirstFileW(pattern, &found);
  if (find != INVALID_HANDLE_VALUE) {
    do {
      if (!_wcsicmp(found.cFileName, name + 1)) continue;
      swprintf(from, ARRAYSIZE(from), L"%ls\\%ls", path, found.cFileName);
      swprintf(copy, ARRAYSIZE(copy), L"%ls\\%ls", folder, found.cFileName);
      copy_if_changed(from, copy);
    } while (FindNextFileW(find, &found));
    FindClose(find);
  }
  *name = L'\\';
  swprintf(copy, ARRAYSIZE(copy), L"%ls\\orig-%ls", folder, name + 1);
  if (!copy_if_changed(path, copy)) {
    fsr_log("cannot copy %ls: error %lu", path, GetLastError());
    return TRUE;
  }
  HMODULE module = LoadLibraryExW(copy, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!module) {
    fsr_log("cannot load the game's own %ls: error %lu", copy, GetLastError());
    return TRUE;
  }
  library.create = (ffxCreateContextFn)(void *)GetProcAddress(module, "ffxCreateContext");
  library.destroy = (ffxDestroyContextFn)(void *)GetProcAddress(module, "ffxDestroyContext");
  library.configure = (ffxConfigureFn)(void *)GetProcAddress(module, "ffxConfigure");
  library.query = (ffxQueryFn)(void *)GetProcAddress(module, "ffxQuery");
  library.dispatch = (ffxDispatchFn)(void *)GetProcAddress(module, "ffxDispatch");
  library_found =
      library.create && library.destroy && library.configure && library.query && library.dispatch;
  fsr_log("the game's own library: %ls%s", path, library_found ? "" : " (not the FidelityFX API)");
  return TRUE;
}

const FfxLibrary *ffx_original(void) {
  InitOnceExecuteOnce(&library_once, load_original, NULL, NULL);
  return library_found ? &library : NULL;
}
