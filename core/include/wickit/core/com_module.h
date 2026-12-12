// COM plumbing shared by every DLL (CLAUDE.md §13, "ComBase"):
// global object count for DllCanUnloadNow and a multi-CLSID class factory.
#pragma once

#include <windows.h>
#include <unknwn.h>

#include <span>

namespace wickit::com
{

// Number of live objects and server locks in this DLL.
void moduleAddRef() noexcept;
void moduleRelease() noexcept;
[[nodiscard]] long moduleCount() noexcept;

// Member of every COM object of the DLL: keeps the module loaded while the object lives.
class ModuleReference
{
  public:
    ModuleReference() noexcept
    {
        moduleAddRef();
    }
    ModuleReference(const ModuleReference&) noexcept
    {
        moduleAddRef();
    }
    ModuleReference& operator=(const ModuleReference&) noexcept = default;
    ~ModuleReference()
    {
        moduleRelease();
    }
};

using CreateInstanceFn = HRESULT (*)(REFIID riid, void** object);

struct ClassEntry
{
    const CLSID* clsid;
    CreateInstanceFn create;
};

// Implementation of DllGetClassObject over a table of classes.
HRESULT getClassObject(std::span<const ClassEntry> classes, REFCLSID clsid, REFIID riid, void** object) noexcept;

// Implementation of DllCanUnloadNow.
HRESULT canUnloadNow() noexcept;

} // namespace wickit::com
