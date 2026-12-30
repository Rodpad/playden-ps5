/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "original.h"

#include <stdarg.h>
#include <stdint.h>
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

static PssrScales scales;
static INIT_ONCE scales_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK read_scales(PINIT_ONCE once, void *context, void **out) {
  (void)once, (void)context, (void)out;
  char text[96];
  const DWORD length = GetEnvironmentVariableA("PW_PSSR_SCALE", text, sizeof(text));
  if (!length) return TRUE;
  if (length >= sizeof(text) || !pssr_scales_parse(text, &scales))
    fsr_log("the player's scales are not understood: the game's own stay");
  else
    fsr_log("the player's scales: %s", text);
  return TRUE;
}

const PssrScales *player_scales(void) {
  InitOnceExecuteOnce(&scales_once, read_scales, NULL, NULL);
  return &scales;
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

bool original_path(wchar_t *path, unsigned length) {
  const DWORD got = GetModuleFileNameW((HMODULE)&__ImageBase, path, length);
  return got && got < length && !is_builtin(path);
}

void *original_load(const wchar_t *siblings) {
  static wchar_t path[1024], folder[1024], copy[1200], pattern[1200], from[1400];
  if (!original_path(path, ARRAYSIZE(path))) {
    fsr_log("the game has no library of its own at %ls", path);
    return NULL;
  }
  wchar_t *name = wcsrchr(path, L'\\');
  if (!name) return NULL;

  /* One folder per game folder, kept: the copies are made once. */
  uint64_t hash = 0xcbf29ce484222325ull;
  for (const wchar_t *at = path; at < name; at++) hash = (hash ^ (uint64_t)towlower(*at)) * 0x100000001b3ull;
  const DWORD temp = GetTempPathW(ARRAYSIZE(folder) - 64, folder);
  if (!temp || temp > ARRAYSIZE(folder) - 64) return NULL;
  wcscat(folder, L"playden-fsr");
  CreateDirectoryW(folder, NULL);
  swprintf(folder + wcslen(folder), 32, L"\\%016llx", (unsigned long long)hash);
  CreateDirectoryW(folder, NULL);

  *name = 0;
  swprintf(pattern, ARRAYSIZE(pattern), L"%ls\\%ls", path, siblings);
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
    return NULL;
  }
  HMODULE module = LoadLibraryExW(copy, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!module) {
    fsr_log("cannot load the game's own %ls: error %lu", copy, GetLastError());
    return NULL;
  }
  fsr_log("the game's own library: %ls", path);
  return module;
}
