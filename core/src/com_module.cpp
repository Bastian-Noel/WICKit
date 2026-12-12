#include "wickit/core/com_module.h"

#include <atomic>

#include <wil/result.h>
#include <wrl/implements.h>

namespace wickit::com
{

namespace
{

std::atomic<long> g_moduleCount{0};

class ClassFactory final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IClassFactory>
{
  public:
    explicit ClassFactory(CreateInstanceFn create) noexcept : m_create(create)
    {
    }

    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** object) noexcept override
    {
        RETURN_HR_IF_NULL(E_POINTER, object);
        *object = nullptr;
        RETURN_HR_IF(CLASS_E_NOAGGREGATION, outer != nullptr);
        return m_create(riid, object);
    }

    IFACEMETHODIMP LockServer(BOOL lock) noexcept override
    {
        if (lock)
        {
            moduleAddRef();
        }
        else
        {
            moduleRelease();
        }
        return S_OK;
    }

  private:
    CreateInstanceFn m_create;
    ModuleReference m_module;
};

} // namespace

void moduleAddRef() noexcept
{
    g_moduleCount.fetch_add(1, std::memory_order_relaxed);
}

void moduleRelease() noexcept
{
    g_moduleCount.fetch_sub(1, std::memory_order_acq_rel);
}

long moduleCount() noexcept
{
    return g_moduleCount.load(std::memory_order_acquire);
}

HRESULT getClassObject(std::span<const ClassEntry> classes, REFCLSID clsid, REFIID riid, void** object) noexcept
try
{
    RETURN_HR_IF_NULL(E_POINTER, object);
    *object = nullptr;
    for (const auto& entry : classes)
    {
        if (IsEqualCLSID(*entry.clsid, clsid))
        {
            auto factory = Microsoft::WRL::Make<ClassFactory>(entry.create);
            RETURN_IF_NULL_ALLOC(factory);
            return factory.CopyTo(riid, object);
        }
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}
CATCH_RETURN()

HRESULT canUnloadNow() noexcept
{
    return moduleCount() == 0 ? S_OK : S_FALSE;
}

} // namespace wickit::com
