// omnicodec: install, uninstall, doctor, list (CLAUDE.md §10.3).
//
//   omnicodec list
//   omnicodec install   [--modules a,b] [--ext +.x,-.y] [--dry-run] [common options]
//   omnicodec uninstall [--modules a,b] [common options]
//   omnicodec doctor    [common options]
//
// Common options:
//   --install-dir DIR   folder of install.json (default: the folder above tools\, or the exe folder)
//   --modules-dir DIR   folder of the module DLLs (default: <install dir>\modules, else the exe folder)
//   --test-root KEY     write under HKCU\KEY instead of HKLM (tests; nothing on the machine changes)
//
// Exit codes: 0 success, 1 usage error, 2 operation failed, 4 doctor found problems.

#include <windows.h>

#include <wincodec.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <wil/com.h>
#include <wil/result.h>

#include "omni/core/installer.h"
#include "omni/core/registration.h"
#include "omni/core/self_registration.h"
#include "omni/core/text.h"
#include "omni/core/wic_inventory.h"
#include "omni/formats_generated.h"

namespace fs = std::filesystem;
using namespace omni;

namespace
{

constexpr int kExitOk = 0;
constexpr int kExitUsage = 1;
constexpr int kExitFailed = 2;
constexpr int kExitProblems = 4;

void out(std::wstring_view text)
{
    const std::string utf8 = toUtf8(text);
    std::fwrite(utf8.data(), 1, utf8.size(), stdout);
    std::fputc('\n', stdout);
}

void err(std::wstring_view text)
{
    std::fflush(stdout);
    const std::string utf8 = toUtf8(text);
    std::fwrite(utf8.data(), 1, utf8.size(), stderr);
    std::fputc('\n', stderr);
}

void usage()
{
    err(L"usage: omnicodec list\n"
        L"       omnicodec install   [--modules a,b] [--ext +.x,-.y] [--dry-run] [options]\n"
        L"       omnicodec uninstall [--modules a,b] [options]\n"
        L"       omnicodec doctor    [options]\n"
        L"options: --install-dir DIR  --modules-dir DIR  --test-root KEY (relative to HKCU)");
}

std::wstring lower(std::wstring s)
{
    std::ranges::transform(s, s.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return s;
}

std::vector<std::wstring> splitList(std::wstring_view text)
{
    std::vector<std::wstring> items;
    size_t pos = 0;
    while (pos <= text.size())
    {
        const size_t next = std::min(text.find(L',', pos), text.size());
        std::wstring item(text.substr(pos, next - pos));
        if (!item.empty())
        {
            items.push_back(std::move(item));
        }
        pos = next + 1;
    }
    return items;
}

struct Options
{
    std::wstring command;
    std::vector<std::string> modules;
    std::vector<std::wstring> extAdd;
    std::vector<std::wstring> extRemove;
    std::optional<fs::path> installDir;
    std::optional<fs::path> modulesDir;
    std::optional<std::wstring> testRoot;
    bool dryRun = false;
};

bool parse(int argc, wchar_t** argv, Options& o)
{
    if (argc < 2)
    {
        return false;
    }
    o.command = argv[1];
    for (int i = 2; i < argc; ++i)
    {
        const std::wstring a = argv[i];
        const auto next = [&]() -> const wchar_t* { return i + 1 < argc ? argv[++i] : nullptr; };
        if (a == L"--dry-run")
        {
            o.dryRun = true;
        }
        else if (a == L"--modules" || a == L"--ext" || a == L"--install-dir" || a == L"--modules-dir" ||
                 a == L"--test-root")
        {
            const wchar_t* v = next();
            if (v == nullptr)
            {
                err(a + L": value expected");
                return false;
            }
            if (a == L"--modules")
            {
                for (const auto& m : splitList(v))
                {
                    o.modules.push_back(toUtf8(lower(m)));
                }
            }
            else if (a == L"--ext")
            {
                for (auto e : splitList(v))
                {
                    const bool remove = e[0] == L'-';
                    if (e[0] == L'+' || e[0] == L'-')
                    {
                        e.erase(0, 1);
                    }
                    e = lower(e);
                    if (e.empty() || e[0] != L'.')
                    {
                        e.insert(0, 1, L'.');
                    }
                    (remove ? o.extRemove : o.extAdd).push_back(e);
                }
            }
            else if (a == L"--install-dir")
            {
                o.installDir = fs::absolute(v);
            }
            else if (a == L"--modules-dir")
            {
                o.modulesDir = fs::absolute(v);
            }
            else
            {
                o.testRoot = v;
            }
        }
        else
        {
            err(L"unknown argument: " + a);
            return false;
        }
    }
    return true;
}

struct Context
{
    reg::Root root = reg::Root::system();
    fs::path installDir;
    fs::path stateFile;
    std::vector<fs::path> moduleDirs; // searched in order
};

Context makeContext(const Options& o)
{
    Context c;
    const fs::path exeDir = registration::modulePath(nullptr).parent_path();
    if (o.installDir)
    {
        c.installDir = *o.installDir;
    }
    else
    {
        c.installDir = _wcsicmp(exeDir.filename().c_str(), L"tools") == 0 ? exeDir.parent_path() : exeDir;
    }
    c.stateFile = c.installDir / L"install.json";
    if (o.modulesDir)
    {
        c.moduleDirs.push_back(*o.modulesDir);
    }
    else
    {
        c.moduleDirs.push_back(c.installDir / L"modules");
        c.moduleDirs.push_back(exeDir);
    }
    if (o.testRoot)
    {
        c.root = reg::Root::test(*o.testRoot);
    }
    return c;
}

std::optional<fs::path> findDll(const Context& c, const formats::Module& m)
{
    for (const auto& dir : c.moduleDirs)
    {
        std::error_code ec;
        const fs::path p = dir / m.dll;
        if (fs::is_regular_file(p, ec))
        {
            return fs::canonical(p, ec);
        }
    }
    return std::nullopt;
}

std::wstring failure(HRESULT hr)
{
    std::wstring text = toUtf16(hresultToString(hr));
    if (hr == E_ACCESSDENIED)
    {
        text += L" — run as administrator";
    }
    return text;
}

void printWarnings(const installer::Installer& inst)
{
    for (const auto& w : inst.warnings())
    {
        out(L"warning: " + w.text);
    }
}

int cmdList()
{
    for (const auto& m : formats::kModules)
    {
        out(std::format(L"{} ({}, {})", toUtf16(m.id), m.dll, m.isWic ? L"WIC" : L"Shell"));
        for (const auto& f : formats::kAll)
        {
            if (f.module != m.id)
            {
                continue;
            }
            std::wstring exts;
            for (const auto e : f.extensions)
            {
                exts += (exts.empty() ? L"" : L" ") + std::wstring(e);
            }
            out(std::format(L"  {:<10} {:<34} {} {}", toUtf16(f.id), f.name, f.enabledByDefault ? L"[x]" : L"[ ]", exts));
        }
    }
    return kExitOk;
}

int cmdInstall(const Options& o, const Context& c)
{
    installer::Installer inst(c.root, c.stateFile);
    if (const HRESULT hr = inst.open(); FAILED(hr))
    {
        err(L"cannot use " + c.stateFile.wstring() + L": " + failure(hr) +
            (hr == E_INVALIDARG ? L" (written for another root: " + inst.state().root + L")" : L""));
        return kExitFailed;
    }

    // Target modules: explicit list, else installed modules, else every WIC module found.
    std::vector<std::string> targets = o.modules;
    for (const auto& e : o.extAdd)
    {
        const formats::Format* f = registration::findExtension(e);
        if (f == nullptr)
        {
            err(L"unknown extension: " + e);
            return kExitUsage;
        }
        if (!f->implemented)
        {
            err(std::format(L"{}: the {} decoder is not written yet (docs/PROGRESS.md)", e, f->name));
            return kExitUsage;
        }
        if (std::ranges::find(targets, f->module) == targets.end() && o.modules.empty())
        {
            targets.emplace_back(f->module);
        }
    }
    for (const auto& e : o.extRemove)
    {
        if (registration::findExtension(e) == nullptr)
        {
            err(L"unknown extension: " + e);
            return kExitUsage;
        }
    }
    if (o.modules.empty())
    {
        for (const auto& m : inst.state().modules)
        {
            if (std::ranges::find(targets, m.id) == targets.end())
            {
                targets.push_back(m.id);
            }
        }
        if (inst.state().modules.empty() && o.extAdd.empty() && o.extRemove.empty())
        {
            for (const auto& m : formats::kModules)
            {
                if (m.isWic && findDll(c, m))
                {
                    targets.emplace_back(m.id);
                }
            }
        }
    }
    if (targets.empty())
    {
        err(L"nothing to install: no module DLL found in the modules folder");
        return kExitFailed;
    }

    out(L"root          : " + c.root.id());
    out(L"install.json  : " + c.stateFile.wstring());
    for (const auto& id : targets)
    {
        const formats::Module* m = registration::findModule(id);
        if (m == nullptr || !m->isWic)
        {
            err(L"unknown or non-WIC module: " + toUtf16(id));
            return kExitUsage;
        }
        const auto dll = findDll(c, *m);
        if (!dll)
        {
            err(std::format(L"{}: {} not found", toUtf16(id), m->dll));
            return kExitFailed;
        }

        const installer::ModuleState* current = inst.state().module(id);
        std::vector<std::wstring> exts;
        if (current)
        {
            exts = current->extensions;
        }
        else
        {
            // Never replace a decoder that is already there by default (CLAUDE.md §1): --ext +.x forces it.
            std::vector<std::pair<std::wstring, std::wstring>> skipped;
            exts = registration::defaultExtensionsForMachine(id, dll->wstring(), &skipped);
            for (const auto& [e, by] : skipped)
            {
                out(std::format(L"default: {} not selected, already decoded by \"{}\" (--ext +{} to force)", e, by, e));
            }
        }
        for (const auto& e : o.extAdd)
        {
            const formats::Format* f = registration::findExtension(e);
            if (f->module == id && std::ranges::find(exts, e) == exts.end())
            {
                exts.push_back(e);
            }
        }
        std::erase_if(exts, [&](const std::wstring& e) { return std::ranges::find(o.extRemove, e) != o.extRemove.end(); });

        if (exts.empty())
        {
            out(std::format(L"module {}: no extension selected, removing", toUtf16(id)));
            if (!o.dryRun)
            {
                if (const HRESULT hr = inst.remove(id); FAILED(hr))
                {
                    err(L"remove failed: " + failure(hr));
                    return kExitFailed;
                }
            }
            continue;
        }

        registration::ModulePlan plan;
        if (const HRESULT hr = registration::planModule(id, dll->wstring(), exts, plan); FAILED(hr))
        {
            if (hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND))
            {
                for (const auto& e : exts)
                {
                    const formats::Format* f = registration::findExtension(e);
                    if (f && !registration::formatAvailable(*f, dll->wstring()))
                    {
                        err(std::format(L"{}: no {} decoder plugin next to {} (CLAUDE.md §3.3)", e, f->name, m->dll));
                    }
                }
            }
            err(L"plan failed: " + failure(hr));
            return kExitFailed;
        }
        std::wstring list;
        for (const auto& e : plan.extensions)
        {
            list += (list.empty() ? L"" : L" ") + e.extension;
        }
        out(std::format(L"module {}: {} ({})", toUtf16(id), plan.dllPath, list));
        if (o.dryRun)
        {
            for (const auto& k : plan.ownedKeys)
            {
                out(L"  key   " + c.root.describe(k.hive, k.key));
                for (const auto& v : k.values)
                {
                    out(L"        " + c.root.describe(v.hive, v.key) + L" [" + (v.name.empty() ? L"(default)" : v.name) +
                        L"] = " + (v.value.type == REG_NONE ? L"(key)" : v.value.describe()));
                }
            }
            for (const auto& e : plan.extensions)
            {
                for (const auto& v : e.values)
                {
                    out(L"  value " + c.root.describe(v.hive, v.key) + L" [" + (v.name.empty() ? L"(default)" : v.name) +
                        L"] = " + v.value.describe());
                }
            }
            continue;
        }
        if (const HRESULT hr = inst.apply(plan); FAILED(hr))
        {
            printWarnings(inst);
            err(L"install failed: " + failure(hr) + L" (state kept in install.json: `omnicodec uninstall` undoes it)");
            return kExitFailed;
        }
    }
    printWarnings(inst);
    if (o.dryRun)
    {
        out(L"dry run: nothing written");
        return kExitOk;
    }
    if (c.root.isSystem())
    {
        registration::notifyShell();
    }
    out(L"installed");
    return kExitOk;
}

int cmdUninstall(const Options& o, const Context& c)
{
    installer::Installer inst(c.root, c.stateFile);
    if (const HRESULT hr = inst.open(); FAILED(hr))
    {
        err(L"cannot use " + c.stateFile.wstring() + L": " + failure(hr));
        return kExitFailed;
    }
    std::vector<std::string> targets = o.modules;
    if (targets.empty())
    {
        for (const auto& m : inst.state().modules)
        {
            targets.push_back(m.id);
        }
    }
    for (const auto& id : targets)
    {
        out(L"removing " + toUtf16(id));
        if (const HRESULT hr = inst.remove(id); FAILED(hr))
        {
            printWarnings(inst);
            err(L"uninstall failed: " + failure(hr));
            return kExitFailed;
        }
    }
    printWarnings(inst);
    if (inst.state().modules.empty() && inst.state().createdKeys.empty())
    {
        std::error_code ec;
        fs::remove(c.stateFile, ec);
    }
    if (c.root.isSystem())
    {
        registration::notifyShell();
    }
    out(L"uninstalled");
    return kExitOk;
}

// Decoders WIC knows for each extension (real machine only: WIC reads HKLM).

int cmdDoctor(const Context& c)
{
    installer::Installer inst(c.root, c.stateFile);
    if (const HRESULT hr = inst.open(); FAILED(hr))
    {
        err(L"cannot use " + c.stateFile.wstring() + L": " + failure(hr));
        return kExitFailed;
    }
    out(L"root          : " + c.root.id());
    out(L"install.json  : " + c.stateFile.wstring() + (inst.state().modules.empty() ? L" (nothing installed)" : L""));
    for (const auto& m : inst.state().modules)
    {
        std::wstring exts;
        for (const auto& e : m.extensions)
        {
            exts += (exts.empty() ? L"" : L" ") + e;
        }
        out(std::format(L"module {}     : {}", toUtf16(m.id), m.dll));
        out(L"  extensions  : " + exts);
    }

    std::vector<installer::Issue> issues;
    if (const HRESULT hr = inst.check(issues); FAILED(hr))
    {
        err(L"check failed: " + failure(hr));
        return kExitFailed;
    }

    if (c.root.isSystem() && !inst.state().modules.empty())
    {
        // Which decoders WIC sees for our extensions: ours must be there; others are conflicts.
        try
        {
            auto co = wil::CoInitializeEx(COINIT_MULTITHREADED);
            std::map<std::wstring, std::vector<registration::WicDecoderEntry>> byExt;
            THROW_IF_FAILED(registration::wicDecodersByExtension(byExt));
            for (const auto& m : inst.state().modules)
            {
                for (const auto& e : m.extensions)
                {
                    const formats::Format* f = registration::findExtension(e);
                    const auto it = byExt.find(e);
                    bool ours = false;
                    std::wstring others;
                    if (it != byExt.end())
                    {
                        for (const auto& d : it->second)
                        {
                            if (f != nullptr && IsEqualCLSID(d.clsid, f->clsid))
                            {
                                ours = true;
                            }
                            else
                            {
                                others += (others.empty() ? L"" : L", ") + d.name + (d.works ? L"" : L" (does not start)");
                            }
                        }
                    }
                    out(std::format(L"  {:<8} WIC: {}{}", e, ours ? L"OmniCodec" : L"OmniCodec NOT SEEN",
                                    others.empty() ? L"" : L"; also: " + others));
                    if (!ours)
                    {
                        issues.push_back(installer::Issue{e + L": WIC does not list the OmniCodec decoder"});
                    }
                }
            }
        }
        catch (...)
        {
            issues.push_back(installer::Issue{L"WIC enumeration failed: " + toUtf16(hresultToString(wil::ResultFromCaughtException()))});
        }
    }
    else if (!c.root.isSystem())
    {
        out(L"WIC check     : skipped (test root: WIC reads the real machine only)");
    }

    for (const auto& i : issues)
    {
        out(L"problem: " + i.text);
    }
    out(issues.empty() ? L"doctor: OK" : std::format(L"doctor: {} problem(s)", issues.size()));
    return issues.empty() ? kExitOk : kExitProblems;
}

} // namespace

int wmain(int argc, wchar_t** argv)
try
{
    Options o;
    if (!parse(argc, argv, o))
    {
        usage();
        return kExitUsage;
    }
    if (o.command == L"list")
    {
        return cmdList();
    }
    const Context c = makeContext(o);
    if (o.command == L"install")
    {
        return cmdInstall(o, c);
    }
    if (o.command == L"uninstall")
    {
        return cmdUninstall(o, c);
    }
    if (o.command == L"doctor")
    {
        return cmdDoctor(c);
    }
    usage();
    return kExitUsage;
}
catch (...)
{
    err(L"error: " + toUtf16(hresultToString(wil::ResultFromCaughtException())));
    return kExitFailed;
}
