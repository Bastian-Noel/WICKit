#include "wickit/core/self_registration.h"

#include <shlobj.h>

#include <wil/result.h>

#include "wickit/core/installer.h"
#include "wickit/core/registration.h"
#include "wickit/core/wic_inventory.h"

namespace wickit::registration
{

std::filesystem::path modulePath(HMODULE module)
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;)
    {
        const DWORD n = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
        THROW_LAST_ERROR_IF(n == 0);
        if (n < path.size())
        {
            path.resize(n);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::filesystem::path installDirOf(HMODULE dll)
{
    std::filesystem::path dir = modulePath(dll).parent_path();
    if (_wcsicmp(dir.filename().c_str(), L"modules") == 0)
    {
        dir = dir.parent_path();
    }
    return dir;
}

HRESULT registerModule(std::string_view module, HMODULE dll) noexcept
try
{
    const std::wstring dllPath = modulePath(dll).wstring();
    installer::Installer inst(reg::Root::system(), installDirOf(dll) / L"install.json");
    RETURN_IF_FAILED(inst.open());
    const installer::ModuleState* state = inst.state().module(module);
    const std::vector<std::wstring> extensions = state ? state->extensions : defaultExtensionsForMachine(module, dllPath);
    ModulePlan plan;
    RETURN_IF_FAILED(planModule(module, dllPath, extensions, plan));
    RETURN_IF_FAILED(inst.apply(plan));
    notifyShell();
    return S_OK;
}
CATCH_RETURN()

HRESULT unregisterModule(std::string_view module, HMODULE dll) noexcept
try
{
    installer::Installer inst(reg::Root::system(), installDirOf(dll) / L"install.json");
    RETURN_IF_FAILED(inst.open());
    RETURN_IF_FAILED(inst.remove(module));
    notifyShell();
    return S_OK;
}
CATCH_RETURN()

void notifyShell() noexcept
{
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

} // namespace wickit::registration
