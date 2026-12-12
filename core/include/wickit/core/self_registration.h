// DllRegisterServer / DllUnregisterServer of the modules (regsvr32, installer).
// The install folder is the DLL folder, or its parent when the DLL sits in "modules";
// install.json is read and updated there. The extensions are those already recorded in
// install.json for the module, or the formats.toml defaults minus the extensions another
// installed decoder already handles (wic_inventory.h). Writes the real machine (HKLM):
// administrator rights required.
#pragma once

#include <windows.h>

#include <filesystem>
#include <string_view>

namespace wickit::registration
{

// Full path of a loaded module (nullptr: the executable).
std::filesystem::path modulePath(HMODULE module);
std::filesystem::path installDirOf(HMODULE dll);

HRESULT registerModule(std::string_view module, HMODULE dll) noexcept;
HRESULT unregisterModule(std::string_view module, HMODULE dll) noexcept;

// Tells the Shell that file associations changed (after a system registration).
void notifyShell() noexcept;

} // namespace wickit::registration
