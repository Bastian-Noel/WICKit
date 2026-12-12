// DLLs shipped next to a module (libheif, its plugins, later FFmpeg/PDFium), loaded by full path
// only (CLAUDE.md §4: the host process never searches our folder, and we never change its DLL
// search path).
//
// A module that links such a DLL with /DELAYLOAD declares the hook in one of its source files:
//
//     #include <delayimp.h>
//     extern "C" const PfnDliHook __pfnDliNotifyHook2 = wickit::delayLoadHook;
//
// and calls loadSideBySide() for that DLL before its first call into it, so that a missing DLL
// is a clean HRESULT and the delay-load helper never falls back to a search.
#pragma once

#include <windows.h>
#include <delayimp.h>

#include <string>

namespace wickit
{

// Folder of the module (DLL or EXE) that contains this code, with a trailing backslash.
[[nodiscard]] std::wstring thisModuleFolder();

// LoadLibraryExW(<module folder>\name), resolving its own dependencies in that folder and in
// System32 only. nullptr on failure (GetLastError() is kept).
[[nodiscard]] HMODULE loadSideBySide(const wchar_t* name) noexcept;

// Delay-load notification hook: resolves every delay-loaded DLL to the copy next to the module.
FARPROC WINAPI delayLoadHook(unsigned notify, PDelayLoadInfo info) noexcept;

} // namespace wickit
