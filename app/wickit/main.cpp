// wickit: the CLI behind the WICKit app (CLAUDE.md §10.3). JSON contract: docs/CLI_JSON.md.
//
//   wickit list      [--json]
//   wickit status    [--json] [--samples DIR]
//   wickit doctor    [--json]
//   wickit install   [--modules a,b] [--ext +.x,-.y] [--dry-run] [--json]
//   wickit uninstall [--modules a,b | --all] [--restart-explorer] [--json]
//   wickit runtime install --from PACKAGE [--runtime-dir DIR] [--app EXE [--shortcut-dir DIR]] [--json]
//                       --app: Installer mode (docs/INSTALLER.md §10.1), the app is copied as <runtime>\WICKit.exe
//                       with a Start menu shortcut (--shortcut-dir for tests; default: all users' Start menu)
//   wickit clear-cache [--restart-explorer] [--cache-dir DIR] [--json]
//   wickit fetch --list [--json]
//   wickit fetch <sdk> [--file F | --downloads DIR] [--timeout S] [--no-open] [--json] [--progress]
//
// Common options:
//   --install-dir DIR   folder of install.json. Default: the installed runtime (Settings > Apps
//                       entry), else the folder above tools\ (or the exe folder)
//   --modules-dir DIR   folder of the module DLLs (default: <install dir>\modules, then the modules folder
//                       of this exe's package, then the exe folder)
//   --test-root KEY     write under HKCU\KEY instead of HKLM (tests; nothing on the machine changes)
//   --json              one JSON document on stdout, human text on stderr
//   --progress          with --json: {"progress": x, "step": "..."} lines on stderr
//
// Exit codes: 0 success, 1 failure (JSON "ok": false), 2 bad arguments.
// Commands that write HKLM or Program Files fail with "elevation_required" when not elevated; the
// CLI never shows a UAC prompt itself, except `uninstall --all --elevate`, the command line of the
// Settings > Apps entry (Settings starts it without elevation).

#include <windows.h>

#include <restartmanager.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <propsys.h>
#include <propvarutil.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <nlohmann/json.hpp>
#include <wil/com.h>
#include <wil/resource.h>
#include <wil/result.h>

#include "convert.h"
#include "fetch.h"
#include "files.h"
#include "wickit/core/external_tools.h"
#include "wickit/core/icons.h"
#include "wickit/core/installer.h"
#include "wickit/core/menu.h"
#include "wickit/core/openwith.h"
#include "wickit/core/orientation.h"
#include "wickit/core/registration.h"
#include "wickit/core/self_registration.h"
#include "wickit/core/text.h"
#include "wickit/core/wic_inventory.h"
#include "wickit/formats_generated.h"
#include "thumbcache.h"

namespace fs = std::filesystem;
using json = nlohmann::ordered_json;
using namespace wickit;

#ifndef WICKIT_VERSION
#define WICKIT_VERSION "0.0.0"
#endif

namespace
{

constexpr int kExitOk = 0;
constexpr int kExitFailed = 1;
constexpr int kExitUsage = 2;
constexpr int kSchema = 1;

// Settings > Apps entry (docs/WINDOWS_REFERENCE.md, "Entrée Paramètres › Applications").
constexpr std::wstring_view kAppsEntryKey = L"Microsoft\\Windows\\CurrentVersion\\Uninstall\\WICKit";
constexpr std::wstring_view kPublisher = L"WICKit";

bool g_json = false;
bool g_progress = false;

void writeLine(FILE* f, std::wstring_view text)
{
    const std::string utf8 = toUtf8(text);
    std::fwrite(utf8.data(), 1, utf8.size(), f);
    std::fputc('\n', f);
}

// Human output: stdout, or stderr when stdout carries the JSON document.
void out(std::wstring_view text)
{
    writeLine(g_json ? stderr : stdout, text);
}

void err(std::wstring_view text)
{
    std::fflush(stdout);
    writeLine(stderr, text);
}

void progress(double value, std::wstring_view stepFr)
{
    if (g_json && g_progress)
    {
        const json j{{"progress", std::clamp(value, 0.0, 1.0)}, {"step", toUtf8(stepFr)}};
        std::fputs(j.dump().c_str(), stderr);
        std::fputc('\n', stderr);
        std::fflush(stderr);
    }
}

void printJson(const json& j)
{
    const std::string text = j.dump(2, ' ', false, json::error_handler_t::replace);
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

json jstr(std::wstring_view s)
{
    return toUtf8(s);
}

json jstrOrNull(std::wstring_view s)
{
    return s.empty() ? json(nullptr) : json(toUtf8(s));
}

void usage()
{
    err(L"usage: wickit list      [--json]\n"
        L"       wickit status    [--json] [--samples DIR]\n"
        L"       wickit doctor    [--json]\n"
        L"       wickit install   [--modules a,b] [--ext +.x,-.y] [--icons [--replace-icons[=all|none|.psd,.ai]] [--icons-exclude[=none|.pcx,.tga]]] [--context-menu] [--open-with] [--dry-run] [--json]\n"
        L"       wickit uninstall [--modules a,b | --all | --icons | --context-menu | --open-with] [--restart-explorer] [--json]\n"
        L"       wickit runtime install --from PACKAGE [--runtime-dir DIR] [--json]\n"
        L"       wickit convert FILE... --to png|jpeg [--out DIR] [--quality 1-100] [--json]\n"
        L"       wickit rotate FILE... --left|--right|--180|--flip-h|--flip-v [--dry-run] [--json]\n"
        L"       wickit props FILE... [--json]\n"
        L"       wickit clear-cache [--restart-explorer] [--cache-dir DIR] [--json]\n"
        L"       wickit fetch --list | <sdk> [--file F] [--downloads DIR] [--timeout S] [--no-open]\n"
        L"options: --install-dir DIR  --modules-dir DIR  --test-root KEY (relative to HKCU)  --progress");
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

// ---------------------------------------------------------------------------------------------
// Result of a command: printed as JSON (--json) or as text.

struct Result
{
    bool ok = true;
    std::string error;    // contract code, empty when ok
    std::wstring message; // French (shown by the app)
    std::set<std::wstring> changed;
    json extra = json::object();
};

int finish(const Result& r)
{
    if (g_json)
    {
        json j{{"schema", kSchema},
               {"ok", r.ok},
               {"error", r.ok ? json(nullptr) : json(r.error)},
               {"message", toUtf8(r.message)},
               {"changed", json::array()}};
        for (const auto& e : r.changed)
        {
            j["changed"].push_back(toUtf8(e));
        }
        for (const auto& [k, v] : r.extra.items())
        {
            j[k] = v;
        }
        printJson(j);
    }
    else if (!r.ok)
    {
        err(L"error (" + toUtf16(r.error) + L"): " + r.message);
    }
    else if (!r.message.empty())
    {
        out(r.message);
    }
    return r.ok ? kExitOk : kExitFailed;
}

Result failed(std::string code, std::wstring messageFr)
{
    Result r;
    r.ok = false;
    r.error = std::move(code);
    r.message = std::move(messageFr);
    return r;
}

// Contract code and French text for a failed HRESULT.
Result fromHresult(HRESULT hr, std::wstring_view what)
{
    const std::wstring detail = toUtf16(hresultToString(hr));
    if (hr == E_ACCESSDENIED)
    {
        return failed("access_denied", std::wstring(what) + L" : accès refusé (" + detail + L")");
    }
    if (hr == HRESULT_FROM_WIN32(ERROR_INVALID_DATA))
    {
        return failed("install_json_invalid", std::wstring(what) + L" : install.json illisible (" + detail + L")");
    }
    if (hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND))
    {
        return failed("plugin_missing", std::wstring(what) + L" : greffon de décodage absent (" + detail + L")");
    }
    return failed("failed", std::wstring(what) + L" : échec (" + detail + L")");
}

int badArguments(std::wstring messageFr, std::string code = "bad_arguments")
{
    if (g_json)
    {
        Result r = failed(std::move(code), std::move(messageFr));
        finish(r);
    }
    else
    {
        err(messageFr);
        usage();
    }
    return kExitUsage;
}

// ---------------------------------------------------------------------------------------------
// Arguments

struct Options
{
    std::wstring command; // "runtime install" for the two-word command
    std::vector<std::wstring> positional;
    std::vector<std::string> modules;
    std::vector<std::wstring> extAdd;
    std::vector<std::wstring> extRemove;
    std::optional<fs::path> installDir;
    std::optional<fs::path> modulesDir;
    std::optional<fs::path> from;
    std::optional<fs::path> runtimeDir;
    std::optional<fs::path> app;         // runtime install --app: Installer mode
    std::optional<fs::path> shortcutDir; // runtime install --shortcut-dir (tests)
    std::optional<fs::path> samplesDir;
    std::optional<fs::path> cacheDir;
    std::optional<std::wstring> testRoot;
    std::optional<fs::path> fetchFile;    // fetch --file
    std::optional<fs::path> downloadsDir; // fetch --downloads (tests; default FOLDERID_Downloads)
    unsigned timeoutSeconds = 1800;       // fetch --timeout
    bool dryRun = false;
    bool all = false;
    bool restartExplorer = false;
    bool elevate = false;
    bool noOpen = false;  // fetch --no-open: do not open the download page
    bool list = false;    // fetch --list
    bool orphans = false; // uninstall --orphans
    bool icons = false;   // install --icons / uninstall --icons: the icon pack (docs/WINDOWS_INTEGRATION.md §6.4)
    bool contextMenu = false; // install / uninstall --context-menu: Explorer verbs "Convert to PNG / JPEG"
    bool openWith = false;    // install / uninstall --open-with: WICKit in the Explorer "Open with" list (Installer mode)
    std::optional<wickit::orientation::Op> rotateOp;       // rotate --left|--right|--180|--flip-h|--flip-v
    std::optional<wickit::cli::ConvertTarget> convertTo;   // convert --to png|jpeg
    std::optional<fs::path> convertOut;                  // convert --out DIR
    int quality = 90;                                    // convert --quality 1..100
    std::optional<fs::path> decoderDll;                  // convert --decoder-dll / --decoder-clsid (tests)
    std::optional<GUID> decoderClsid;
    std::optional<installer::IconReplaceRequest> replaceIcons; // install --icons --replace-icons[=all|none|.psd,.ai]
    std::optional<std::vector<std::wstring>> iconsExclude;     // install --icons --icons-exclude[=none|.pcx,.tga]
};

// Empty string on success, else the French reason.
std::wstring parse(int argc, wchar_t** argv, Options& o)
{
    if (argc < 2)
    {
        return L"commande attendue";
    }
    o.command = argv[1];
    int i = 2;
    if (o.command == L"runtime")
    {
        if (argc < 3 || std::wstring(argv[2]) != L"install")
        {
            return L"`runtime` attend la sous-commande `install`";
        }
        o.command = L"runtime install";
        i = 3;
    }
    for (; i < argc; ++i)
    {
        const std::wstring a = argv[i];
        const auto next = [&]() -> const wchar_t* { return i + 1 < argc ? argv[++i] : nullptr; };
        if (a == L"--dry-run")
        {
            o.dryRun = true;
        }
        else if (a == L"--json")
        {
            g_json = true;
        }
        else if (a == L"--progress")
        {
            g_progress = true;
        }
        else if (a == L"--all")
        {
            o.all = true;
        }
        else if (a == L"--restart-explorer")
        {
            o.restartExplorer = true;
        }
        else if (a == L"--elevate")
        {
            o.elevate = true;
        }
        else if (a == L"--no-open")
        {
            o.noOpen = true;
        }
        else if (a == L"--list")
        {
            o.list = true;
        }
        else if (a == L"--orphans")
        {
            o.orphans = true;
        }
        else if (a == L"--icons")
        {
            o.icons = true;
        }
        else if (a == L"--context-menu")
        {
            o.contextMenu = true;
        }
        else if (a == L"--open-with")
        {
            o.openWith = true;
        }
        else if (a == L"--left" || a == L"--right" || a == L"--180" || a == L"--flip-h" || a == L"--flip-v")
        {
            using wickit::orientation::Op;
            const Op op = a == L"--left"    ? Op::Left
                          : a == L"--right" ? Op::Right
                          : a == L"--180"   ? Op::Rotate180
                          : a == L"--flip-h" ? Op::FlipHorizontal
                                             : Op::FlipVertical;
            if (o.rotateOp)
            {
                return L"une seule opération à la fois (--left, --right, --180, --flip-h, --flip-v)";
            }
            o.rotateOp = op;
        }
        else if (a == L"--replace-icons" || a.starts_with(L"--replace-icons="))
        {
            // No value or "all": every extension; "none": stop replacing; else a list of extensions.
            installer::IconReplaceRequest req;
            const std::wstring value = a.size() > 16 ? lower(a.substr(16)) : L"all";
            if (value == L"all")
            {
                req.all = true;
            }
            else if (value != L"none")
            {
                for (auto e : splitList(value))
                {
                    if (e.empty() || e[0] != L'.')
                    {
                        e.insert(0, 1, L'.');
                    }
                    if (registration::findExtension(e) == nullptr)
                    {
                        return L"--replace-icons : extension inconnue " + e;
                    }
                    req.extensions.push_back(e);
                }
            }
            o.replaceIcons = std::move(req);
        }
        else if (a == L"--icons-exclude" || a.starts_with(L"--icons-exclude="))
        {
            // Extensions left out of the icon pack; "none" (or no value) clears the list.
            std::vector<std::wstring> list;
            const std::wstring value = a.size() > 16 ? lower(a.substr(16)) : L"none";
            if (value != L"none")
            {
                for (auto e : splitList(value))
                {
                    if (e.empty() || e[0] != L'.')
                    {
                        e.insert(0, 1, L'.');
                    }
                    if (registration::findExtension(e) == nullptr)
                    {
                        return L"--icons-exclude : extension inconnue " + e;
                    }
                    if (std::ranges::find(list, e) == list.end())
                    {
                        list.push_back(e);
                    }
                }
            }
            std::ranges::sort(list);
            o.iconsExclude = std::move(list);
        }
        else if (a == L"--to" || a == L"--out" || a == L"--quality" || a == L"--decoder-dll" || a == L"--decoder-clsid")
        {
            const wchar_t* v = next();
            if (v == nullptr || *v == L'\0')
            {
                return a + L" : valeur attendue";
            }
            const std::wstring value = lower(v);
            if (a == L"--to")
            {
                if (value == L"png")
                {
                    o.convertTo = wickit::cli::ConvertTarget::Png;
                }
                else if (value == L"jpeg" || value == L"jpg")
                {
                    o.convertTo = wickit::cli::ConvertTarget::Jpeg;
                }
                else
                {
                    return L"--to : `png` ou `jpeg` attendu";
                }
            }
            else if (a == L"--out")
            {
                o.convertOut = fs::absolute(v);
            }
            else if (a == L"--quality")
            {
                wchar_t* end = nullptr;
                const long q = std::wcstol(v, &end, 10);
                if (end == v || *end != L'\0' || q < 1 || q > 100)
                {
                    return L"--quality : entier de 1 à 100 attendu";
                }
                o.quality = static_cast<int>(q);
            }
            else if (a == L"--decoder-dll")
            {
                o.decoderDll = fs::absolute(v);
            }
            else
            {
                GUID g{};
                if (FAILED(CLSIDFromString(v, &g)))
                {
                    return L"--decoder-clsid : GUID attendu ({xxxxxxxx-...})";
                }
                o.decoderClsid = g;
            }
        }
        else if (a == L"--file" || a == L"--downloads" || a == L"--timeout")
        {
            const wchar_t* v = next();
            if (v == nullptr || *v == L'\0')
            {
                return a + L" : valeur attendue";
            }
            if (a == L"--file")
            {
                o.fetchFile = fs::absolute(v);
            }
            else if (a == L"--downloads")
            {
                o.downloadsDir = fs::absolute(v);
            }
            else
            {
                wchar_t* end = nullptr;
                const unsigned long seconds = std::wcstoul(v, &end, 10);
                if (end == v || *end != L'\0' || seconds == 0 || seconds > 24 * 3600)
                {
                    return L"--timeout : nombre de secondes attendu (1 à 86400)";
                }
                o.timeoutSeconds = static_cast<unsigned>(seconds);
            }
        }

        else if (a == L"--modules" || a == L"--ext" || a == L"--install-dir" || a == L"--modules-dir" ||
                 a == L"--test-root" || a == L"--from" || a == L"--runtime-dir" || a == L"--samples" ||
                 a == L"--cache-dir" || a == L"--app" || a == L"--shortcut-dir")
        {
            const wchar_t* v = next();
            if (v == nullptr || *v == L'\0')
            {
                return a + L" : valeur attendue";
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
            else if (a == L"--from")
            {
                o.from = fs::absolute(v);
            }
            else if (a == L"--app")
            {
                o.app = fs::absolute(v);
            }
            else if (a == L"--shortcut-dir")
            {
                o.shortcutDir = fs::absolute(v);
            }
            else if (a == L"--runtime-dir")
            {
                o.runtimeDir = fs::absolute(v);
            }
            else if (a == L"--samples")
            {
                o.samplesDir = fs::absolute(v);
            }
            else if (a == L"--cache-dir")
            {
                o.cacheDir = fs::absolute(v);
            }
            else
            {
                o.testRoot = v;
            }
        }
        else if (!a.starts_with(L"--"))
        {
            o.positional.push_back(a);
        }
        else
        {
            return L"argument inconnu : " + a;
        }
    }
    if (!o.positional.empty() && o.command != L"fetch" && o.command != L"cleanup-after" && o.command != L"convert" &&
        o.command != L"rotate" && o.command != L"props")
    {
        return L"argument inattendu : " + o.positional.front();
    }
    return {};
}

// ---------------------------------------------------------------------------------------------
// Context: registry root, install.json, module folders.

struct Context
{
    reg::Root root = reg::Root::system();
    fs::path exeDir;
    fs::path installDir;
    fs::path stateFile;
    std::vector<fs::path> moduleDirs; // searched in order
};

std::optional<std::wstring> readString(const reg::Root& root, reg::Hive hive, std::wstring_view key, std::wstring_view name)
{
    std::optional<reg::Value> v;
    if (FAILED(reg::readValue(root, hive, key, name, v)) || !v || (v->type != REG_SZ && v->type != REG_EXPAND_SZ))
    {
        return std::nullopt;
    }
    std::wstring s(reinterpret_cast<const wchar_t*>(v->data.data()), v->data.size() / sizeof(wchar_t));
    s.resize(wcsnlen(s.c_str(), s.size()));
    return s;
}

// Folder of the runtime recorded in the Settings > Apps entry of `root`, if it still exists.
std::optional<fs::path> registeredRuntime(const reg::Root& root)
{
    const auto location = readString(root, reg::Hive::Software, kAppsEntryKey, L"InstallLocation");
    std::error_code ec;
    if (location && !location->empty() && fs::is_directory(*location, ec))
    {
        return fs::path(*location);
    }
    return std::nullopt;
}

fs::path exeBasedInstallDir(const fs::path& exeDir)
{
    return _wcsicmp(exeDir.filename().c_str(), L"tools") == 0 ? exeDir.parent_path() : exeDir;
}

Context makeContext(const Options& o)
{
    Context c;
    if (o.testRoot)
    {
        c.root = reg::Root::test(*o.testRoot);
    }
    c.exeDir = registration::modulePath(nullptr).parent_path();
    if (o.installDir)
    {
        c.installDir = *o.installDir;
    }
    else if (const auto rt = registeredRuntime(c.root))
    {
        c.installDir = *rt;
    }
    else
    {
        c.installDir = exeBasedInstallDir(c.exeDir);
    }
    c.stateFile = c.installDir / L"install.json";
    if (o.modulesDir)
    {
        c.moduleDirs.push_back(*o.modulesDir);
    }
    else
    {
        c.moduleDirs.push_back(c.installDir / L"modules");
        // The package this exe belongs to (tools\..\modules), then the exe folder (build tree).
        if (const fs::path own = exeBasedInstallDir(c.exeDir) / L"modules"; own != c.moduleDirs.front())
        {
            c.moduleDirs.push_back(own);
        }
        c.moduleDirs.push_back(c.exeDir);
    }
    return c;
}

std::optional<fs::path> findDll(const std::vector<fs::path>& dirs, const formats::Module& m)
{
    for (const auto& dir : dirs)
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

// Why a format cannot be used with the module DLL at dllPath (formats.toml requires_any /
// requires_external), or empty when it can.
std::wstring unavailableReason(const formats::Format& f, const fs::path& dllPath)
{
    for (const auto component : f.requiresExternal)
    {
        if (!external::available(component, dllPath.parent_path().wstring()))
        {
            return external::describeMissing(component, dllPath.parent_path().wstring());
        }
    }
    if (!registration::formatAvailable(f, dllPath.wstring()))
    {
        std::wstring names;
        for (const auto name : f.requiresAny)
        {
            names += (names.empty() ? L"" : L" or ") + std::wstring(name);
        }
        return L"missing next to the module DLL: " + names;
    }
    return {};
}

Result openState(installer::Installer& inst, const Context& c)
{
    const HRESULT hr = inst.open();
    if (hr == E_INVALIDARG)
    {
        return failed("install_json_other_root", L"install.json (" + c.stateFile.wstring() +
                                                     L") a été écrit pour une autre racine du registre : " +
                                                     inst.state().root);
    }
    if (FAILED(hr))
    {
        return fromHresult(hr, L"install.json (" + c.stateFile.wstring() + L")");
    }
    return {};
}

// Writes HKLM or Program Files: requires an elevated token on the real machine.
bool needsElevation(const Context& c)
{
    return c.root.isSystem() && !cli::isElevated();
}

Result elevationRequired()
{
    return failed("elevation_required", L"Droits d'administrateur requis : relancez wickit en tant qu'administrateur.");
}

std::set<std::wstring> installedExtensions(const installer::InstallState& s)
{
    std::set<std::wstring> out;
    for (const auto& m : s.modules)
    {
        out.insert(m.extensions.begin(), m.extensions.end());
    }
    return out;
}

// Extensions added or removed between two states.
std::set<std::wstring> diff(const std::set<std::wstring>& a, const std::set<std::wstring>& b)
{
    std::set<std::wstring> out;
    std::ranges::set_symmetric_difference(a, b, std::inserter(out, out.end()));
    return out;
}

void printWarnings(const installer::Installer& inst, Result& r)
{
    for (const auto& w : inst.warnings())
    {
        out(L"warning: " + w.text);
        if (!r.extra.contains("warnings"))
        {
            r.extra["warnings"] = json::array();
        }
        r.extra["warnings"].push_back(json{{"code", w.code}, {"message", toUtf8(w.messageFr)}, {"ext", jstrOrNull(w.extension)}});
    }
}

json fileReportJson(const cli::FileReport& f)
{
    const auto arr = [](const std::vector<std::wstring>& v) {
        json a = json::array();
        for (const auto& s : v)
        {
            a.push_back(toUtf8(s));
        }
        return a;
    };
    return json{{"copied", arr(f.copied)},
                {"unchanged", f.unchanged.size()},
                {"removed", arr(f.removed)},
                {"replaced_in_use", arr(f.replacedInUse)},
                {"pending_reboot", arr(f.pendingReboot)},
                {"left", arr(f.left)}};
}

// ---------------------------------------------------------------------------------------------
// list

int cmdList()
{
    json modules = json::array();
    for (const auto& m : formats::kModules)
    {
        out(std::format(L"{} ({}, {})", toUtf16(m.id), m.dll, m.isWic ? L"WIC" : L"Shell"));
        json jm{{"id", std::string(m.id)}, {"dll", jstr(m.dll)}, {"wic", m.isWic}, {"formats", json::array()}};
        for (const auto& f : formats::kAll)
        {
            if (f.module != m.id)
            {
                continue;
            }
            std::wstring exts;
            json je = json::array();
            for (const auto e : f.extensions)
            {
                exts += (exts.empty() ? L"" : L" ") + std::wstring(e);
                je.push_back(toUtf8(e));
            }
            out(std::format(L"  {:<10} {:<34} {} {}", toUtf16(f.id), f.name, f.enabledByDefault ? L"[x]" : L"[ ]", exts));
            jm["formats"].push_back(json{{"id", std::string(f.id)},
                                         {"name", jstr(f.name)},
                                         {"implemented", f.implemented},
                                         {"default", f.enabledByDefault},
                                         {"extensions", je}});
        }
        modules.push_back(std::move(jm));
    }
    if (g_json)
    {
        printJson(json{{"schema", kSchema}, {"version", WICKIT_VERSION}, {"modules", modules}});
    }
    return kExitOk;
}

// ---------------------------------------------------------------------------------------------
// install

// Brings `inst` to the selection; `targets` already validated. Fills r.changed.
Result installModules(const Options& o, const Context& c, installer::Installer& inst, const std::vector<std::string>& targets)
{
    Result r;
    const std::set<std::wstring> before = installedExtensions(inst.state());
    std::vector<std::wstring> skippedNotes;
    for (const auto& id : targets)
    {
        const formats::Module* m = registration::findModule(id);
        const auto dll = findDll(c.moduleDirs, *m);
        if (!dll)
        {
            return failed("module_not_found", std::format(L"module {} : {} introuvable", toUtf16(id), m->dll));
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
                skippedNotes.push_back(std::format(L"{} déjà décodé par « {} »", e, by));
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
                    printWarnings(inst, r);
                    return fromHresult(hr, L"retrait du module " + toUtf16(id));
                }
            }
            continue;
        }

        registration::ModulePlan plan;
        if (const HRESULT hr = registration::planModule(id, dll->wstring(), exts, plan); FAILED(hr))
        {
            std::wstring detail;
            if (hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND))
            {
                for (const auto& e : exts)
                {
                    const formats::Format* f = registration::findExtension(e);
                    if (f && !registration::formatAvailable(*f, dll->wstring()))
                    {
                        const std::wstring reason = unavailableReason(*f, *dll);
                        err(std::format(L"{}: {} unavailable: {}", e, f->name, reason));
                        detail += std::format(L" {} : {} indisponible ({}).", e, f->name, reason);
                    }
                }
            }
            Result fr = fromHresult(hr, L"plan du module " + toUtf16(id));
            fr.message += detail;
            return fr;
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
            for (const auto& v : plan.ownedValues)
            {
                out(L"  owned " + c.root.describe(v.hive, v.key) + L" [" + v.name + L"] = " + v.value.describe());
            }
            for (const auto& e : plan.extensions)
            {
                for (const auto& v : e.values)
                {
                    out(L"  value " + c.root.describe(v.hive, v.key) + L" [" + (v.name.empty() ? L"(default)" : v.name) +
                        L"] = " + v.value.describe());
                }
            }
            for (const auto& e : plan.extensions)
            {
                if (!before.contains(e.extension))
                {
                    r.changed.insert(e.extension);
                }
            }
            continue;
        }
        if (const HRESULT hr = inst.apply(plan); FAILED(hr))
        {
            printWarnings(inst, r);
            Result fr = fromHresult(hr, L"installation du module " + toUtf16(id));
            fr.message += L" (état gardé dans install.json : `wickit uninstall` l'annule)";
            return fr;
        }
    }
    printWarnings(inst, r);
    if (!o.dryRun)
    {
        r.changed = diff(before, installedExtensions(inst.state()));
    }
    if (!skippedNotes.empty())
    {
        json a = json::array();
        for (const auto& s : skippedNotes)
        {
            a.push_back(toUtf8(s));
        }
        r.extra["not_selected"] = a;
    }
    return r;
}

// ---------------------------------------------------------------------------------------------
// icon pack (docs/WINDOWS_INTEGRATION.md §6.4)

const wchar_t* verdictCode(icons::Verdict v)
{
    switch (v)
    {
    case icons::Verdict::PerUser:
        return L"per_user";
    case icons::Verdict::NoIconKey:
        return L"no_icon_key";
    case icons::Verdict::HasIcon:
        return L"has_icon";
    case icons::Verdict::Associated:
        return L"associated";
    case icons::Verdict::NoLogo:
        return L"no_logo";
    case icons::Verdict::MissingFile:
        return L"missing_file";
    default:
        return L"provide";
    }
}

std::wstring verdictFr(icons::Verdict v)
{
    switch (v)
    {
    case icons::Verdict::PerUser:
        return L"icône définie pour l'utilisateur seulement : non remplaçable pour tout l'ordinateur";
    case icons::Verdict::NoIconKey:
        return L"le programme ne fournit pas de valeur DefaultIcon modifiable (icône liée à son paquet ou à l'exécutable)";
    case icons::Verdict::HasIcon:
        return L"Windows affiche déjà une icône";
    case icons::Verdict::Associated:
        return L"associé à un programme (son icône n'est pas remplacée)";
    case icons::Verdict::NoLogo:
        return L"pas de logo pour ce format";
    case icons::Verdict::MissingFile:
        return L"fichier .ico absent du dossier icons";
    default:
        return L"";
    }
}

// Brings the icon pack in line with the extensions of the installed modules (registered when `enable`, or
// already registered: a module change then adds or removes icons). Writes the result under r.extra["icons"].
// With dryRun nothing is written. Returns false (and fills r) on failure.
bool syncIcons(const Context& c, installer::Installer& inst, bool enable, bool dryRun, Result& r,
               const installer::IconReplaceRequest* requested = nullptr,
               const std::vector<std::wstring>* exclude = nullptr)
{
    if (!enable && !inst.state().icons)
    {
        return true;
    }
    const fs::path dir = c.installDir / L"icons";
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
    {
        r = failed("icons_not_found", L"Dossier d'icônes introuvable : " + dir.wstring());
        return false;
    }
    // Without --replace-icons / --icons-exclude the previous choices stay (a module change must not drop them).
    installer::IconReplaceRequest replace =
        requested != nullptr ? *requested : (inst.state().icons ? inst.state().icons->replace : installer::IconReplaceRequest{});
    if (exclude != nullptr)
    {
        replace.exclude = *exclude;
    }
    else if (requested != nullptr && inst.state().icons)
    {
        replace.exclude = inst.state().icons->replace.exclude;
    }
    const auto excluded = [&](const std::wstring& e) { return std::ranges::find(replace.exclude, e) != replace.exclude.end(); };
    std::vector<std::wstring> exts;
    for (const auto& m : inst.state().modules)
    {
        for (const auto& e : m.extensions)
        {
            const formats::Format* f = registration::findExtension(e);
            if (f != nullptr && !icons::logoFor(*f, e).empty() && !excluded(e))
            {
                exts.push_back(e);
            }
        }
    }
    std::ranges::sort(exts);
    const std::vector<std::wstring> keep = inst.state().icons ? inst.state().icons->extensions : std::vector<std::wstring>{};
    const std::vector<std::wstring> replacedKeep =
        inst.state().icons ? inst.state().icons->replaced : std::vector<std::wstring>{};
    icons::IconPlan plan;
    if (const HRESULT hr = icons::planIcons(c.root, dir, exts, keep, plan, replace, replacedKeep); FAILED(hr))
    {
        r = fromHresult(hr, L"plan des icônes");
        return false;
    }
    json registered = json::array();
    for (const auto& e : plan.plan.extensions)
    {
        registered.push_back(toUtf8(e.extension));
        out(std::format(L"icon  {} -> {}", e.extension, icons::logoFor(*registration::findExtension(e.extension), e.extension)));
    }
    json replaced = json::array();
    for (const auto& e : plan.replaced)
    {
        out(std::format(L"icon  {} replaced (ProgID {}, was {})", e.extension, e.progId, e.previousIcon));
        replaced.push_back(json{{"ext", toUtf8(e.extension)}, {"progId", toUtf8(e.progId)}, {"previous", toUtf8(e.previousIcon)}});
    }
    json skipped = json::array();
    for (const auto& s : plan.skipped)
    {
        out(std::format(L"icon  {} not provided: {}", s.extension, verdictCode(s.verdict)));
        skipped.push_back(json{{"ext", toUtf8(s.extension)}, {"reason", toUtf8(verdictCode(s.verdict))},
                               {"message", toUtf8(s.extension + L" : " + verdictFr(s.verdict))}});
    }
    if (!dryRun)
    {
        if (const HRESULT hr = inst.applyIcons(plan.plan, plan.replacements, replace); FAILED(hr))
        {
            printWarnings(inst, r);
            r = fromHresult(hr, L"enregistrement des icônes");
            r.message += L" (état gardé dans install.json : `wickit uninstall --icons` l'annule)";
            return false;
        }
        printWarnings(inst, r);
    }
    json notInstalled = json::array(); // asked to replace, but no installed module has the extension
    for (const auto& e : replace.extensions)
    {
        if (!std::ranges::binary_search(exts, e))
        {
            notInstalled.push_back(toUtf8(e));
        }
    }
    r.extra["icons"] =
        json{{"registered", registered}, {"skipped", skipped}, {"replaced", replaced}, {"notInstalled", notInstalled}};
    return true;
}

// Brings the Explorer context menu in line with the extensions of the installed modules (registered when `enable`, or
// already registered). Writes the result under r.extra["context_menu"]. Returns false (and fills r) on failure.
bool syncMenu(const Context& c, installer::Installer& inst, bool enable, bool dryRun, Result& r)
{
    if (!enable && !inst.state().menu)
    {
        return true;
    }
    const fs::path exe = c.installDir / L"tools" / L"wickitconvert.exe";
    std::error_code ec;
    if (!fs::is_regular_file(exe, ec))
    {
        r = failed("converter_not_found", L"wickitconvert.exe introuvable : " + exe.wstring());
        return false;
    }
    std::set<std::wstring> exts;
    for (const auto& m : inst.state().modules)
    {
        exts.insert(m.extensions.begin(), m.extensions.end());
    }
    const std::vector<std::wstring> list(exts.begin(), exts.end());
    registration::ModulePlan plan;
    const bool fr = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_FRENCH;
    if (const HRESULT hr = menu::planMenu(exe, list, fr, plan); FAILED(hr))
    {
        r = fromHresult(hr, L"plan du menu contextuel");
        return false;
    }
    if (!dryRun)
    {
        if (const HRESULT hr = inst.applyMenu(plan); FAILED(hr))
        {
            r = fromHresult(hr, L"enregistrement du menu contextuel");
            r.message += L" (état gardé dans install.json : `wickit uninstall --context-menu` l'annule)";
            return false;
        }
    }
    json ext = json::array();
    for (const auto& e : list)
    {
        ext.push_back(toUtf8(e));
        out(L"menu  " + e + L" -> Convert to PNG / JPEG");
    }
    r.extra["context_menu"] = json{{"extensions", ext}, {"exe", jstr(exe.wstring())}};
    return true;
}

// Brings the "Open with" entry (docs/WINDOWS_INTEGRATION.md §6.7) in line with the image extensions of the installed
// modules. `enable`: register it (default in Installer mode, `install --open-with` forces it); otherwise only an entry
// already registered is recomputed. Never registered in Portable mode (the path of the exe is not stable).
// `explicitAsk`: the user asked for it, so a missing WICKit.exe or Portable mode is an error, not a silent skip.
// Writes the result under r.extra["open_with"]. Returns false (and fills r) on failure.
bool syncOpenWith(const Context& c, installer::Installer& inst, bool enable, bool explicitAsk, bool dryRun, Result& r)
{
    const auto& st = inst.state();
    if (!enable && !st.openWith)
    {
        return true;
    }
    const bool installerMode = st.runtime && st.runtime->mode == L"installer";
    if (!installerMode)
    {
        if (explicitAsk)
        {
            r = failed("open_with_portable",
                       L"« Ouvrir avec » n'est disponible qu'en mode Installer (l'application doit être copiée dans Program Files).");
            return false;
        }
        if (st.openWith && !dryRun)
        {
            if (const HRESULT hr = inst.removeOpenWith(); FAILED(hr))
            {
                r = fromHresult(hr, L"retrait de « Ouvrir avec »");
                return false;
            }
        }
        return true;
    }
    const fs::path exe = fs::path(st.runtime->path) / L"WICKit.exe";
    std::error_code ec;
    if (!fs::is_regular_file(exe, ec))
    {
        if (explicitAsk)
        {
            r = failed("app_not_found", L"WICKit.exe introuvable : " + exe.wstring());
            return false;
        }
        return true;
    }
    std::set<std::wstring> exts;
    for (const auto& m : st.modules)
    {
        for (const auto& e : m.extensions)
        {
            if (openwith::isImageExtension(e))
            {
                exts.insert(e);
            }
        }
    }
    const std::vector<std::wstring> list(exts.begin(), exts.end());
    registration::ModulePlan plan;
    if (const HRESULT hr = openwith::planOpenWith(exe, list, plan); FAILED(hr))
    {
        r = fromHresult(hr, L"plan de « Ouvrir avec »");
        return false;
    }
    if (!dryRun)
    {
        if (const HRESULT hr = inst.applyOpenWith(plan); FAILED(hr))
        {
            printWarnings(inst, r);
            r = fromHresult(hr, L"enregistrement de « Ouvrir avec »");
            r.message += L" (état gardé dans install.json : `wickit uninstall --open-with` l'annule)";
            return false;
        }
        printWarnings(inst, r);
    }
    json ext = json::array();
    for (const auto& e : plan.extensions)
    {
        ext.push_back(toUtf8(e.extension));
        out(L"open   " + e.extension + L" -> " + std::wstring(openwith::kProgId));
    }
    r.extra["open_with"] = json{{"extensions", ext}, {"exe", jstr(exe.wstring())}};
    return true;
}

int cmdInstall(const Options& o, const Context& c)
{
    // Arguments first (exit 2), then elevation, then the state.
    for (const auto& e : o.extAdd)
    {
        const formats::Format* f = registration::findExtension(e);
        if (f == nullptr)
        {
            err(L"unknown extension: " + e);
            return badArguments(L"extension inconnue : " + e, "unknown_extension");
        }
        if (!f->implemented)
        {
            out(std::format(L"{}: the {} decoder is not written yet (docs/PROGRESS.md)", e, f->name));
            return badArguments(std::format(L"{} : le décodeur {} n'est pas encore écrit", e, f->name), "not_implemented");
        }
    }
    for (const auto& e : o.extRemove)
    {
        if (registration::findExtension(e) == nullptr)
        {
            err(L"unknown extension: " + e);
            return badArguments(L"extension inconnue : " + e, "unknown_extension");
        }
    }
    for (const auto& id : o.modules)
    {
        const formats::Module* m = registration::findModule(id);
        if (m == nullptr || !m->isWic)
        {
            return badArguments(L"module inconnu ou non WIC : " + toUtf16(id), "unknown_module");
        }
    }
    if (!o.dryRun && needsElevation(c))
    {
        return finish(elevationRequired());
    }

    installer::Installer inst(c.root, c.stateFile);
    if (Result r = openState(inst, c); !r.ok)
    {
        return finish(r);
    }

    if ((o.replaceIcons || o.iconsExclude) && !o.icons && !inst.state().icons)
    {
        return badArguments(L"--replace-icons et --icons-exclude s'utilisent avec --icons (le pack d'icônes n'est pas installé)",
                            "icons_required");
    }

    // Target modules: explicit list, else installed modules (+ those of --ext), else every WIC module found.
    std::vector<std::string> targets = o.modules;
    if (o.modules.empty())
    {
        for (const auto& e : o.extAdd)
        {
            const formats::Format* f = registration::findExtension(e);
            if (std::ranges::find(targets, f->module) == targets.end())
            {
                targets.emplace_back(f->module);
            }
        }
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
                if (m.isWic && findDll(c.moduleDirs, m))
                {
                    targets.emplace_back(m.id);
                }
            }
        }
    }
    if (targets.empty())
    {
        return finish(failed("nothing_to_install", L"Rien à installer : aucune DLL de module trouvée."));
    }

    out(L"root          : " + c.root.id());
    out(L"install.json  : " + c.stateFile.wstring());
    Result r = installModules(o, c, inst, targets);
    if (!r.ok)
    {
        return finish(r);
    }
    if (!syncIcons(c, inst, o.icons, o.dryRun, r, o.replaceIcons ? &*o.replaceIcons : nullptr,
                   o.iconsExclude ? &*o.iconsExclude : nullptr))
    {
        return finish(r);
    }
    if (!syncMenu(c, inst, o.contextMenu, o.dryRun, r))
    {
        return finish(r);
    }
    {
        // Default in Installer mode, unless the user turned it off; --open-with turns it on again.
        const bool installerMode = inst.state().runtime && inst.state().runtime->mode == L"installer";
        if (o.openWith && !o.dryRun)
        {
            if (const HRESULT hr = inst.setOpenWithOff(false); FAILED(hr))
            {
                return finish(fromHresult(hr, L"état de « Ouvrir avec »"));
            }
        }
        const bool enable = o.openWith || (installerMode && !inst.state().openWithOff);
        if (!syncOpenWith(c, inst, enable, o.openWith, o.dryRun, r))
        {
            return finish(r);
        }
    }
    if (o.dryRun)
    {
        out(L"dry run: nothing written");
        r.message = L"Simulation : rien n'a été écrit.";
        r.extra["dry_run"] = true;
        return finish(r);
    }
    if (c.root.isSystem())
    {
        registration::notifyShell();
    }
    out(L"installed");
    r.message = r.changed.empty() ? L"Installation à jour, rien à changer."
                                  : std::format(L"Installé : {} extension(s) modifiée(s).", r.changed.size());
    return finish(r);
}

// ---------------------------------------------------------------------------------------------
// uninstall

// Restarts Explorer through the Restart Manager (same mechanism as clear-cache): Explorer then
// releases our DLLs. Returns the French note.
std::wstring restartExplorerForFiles(const std::vector<std::wstring>& files)
{
    // The Restart Manager needs the files still in use: those scheduled at reboot.
    DWORD session = 0;
    WCHAR key[CCH_RM_SESSION_KEY + 1]{};
    if (files.empty() || RmStartSession(&session, 0, key) != ERROR_SUCCESS)
    {
        return {};
    }
    auto end = wil::scope_exit([&] { RmEndSession(session); });
    std::vector<LPCWSTR> raw;
    for (const auto& f : files)
    {
        raw.push_back(f.c_str());
    }
    if (RmRegisterResources(session, static_cast<UINT>(raw.size()), raw.data(), 0, nullptr, 0, nullptr) != ERROR_SUCCESS ||
        RmShutdown(session, 0, nullptr) != ERROR_SUCCESS)
    {
        return L" Le redémarrage de l'Explorateur a échoué.";
    }
    for (const auto& f : files)
    {
        DeleteFileW(f.c_str());
    }
    RmRestart(session, 0, nullptr);
    return L" L'Explorateur a été redémarré.";
}

// Relaunches this command elevated (runas) and waits: only for `uninstall --all --elevate`, the
// command line of the Settings > Apps entry.
int relaunchElevated(int argc, wchar_t** argv)
{
    std::wstring params;
    for (int i = 1; i < argc; ++i)
    {
        const std::wstring a = argv[i];
        if (a == L"--elevate")
        {
            continue;
        }
        params += (params.empty() ? L"" : L" ") + (a.find(L' ') != std::wstring::npos ? L"\"" + a + L"\"" : a);
    }
    const std::wstring exe = registration::modulePath(nullptr).wstring();
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei) || sei.hProcess == nullptr)
    {
        return finish(elevationRequired());
    }
    wil::unique_handle process(sei.hProcess);
    WaitForSingleObject(process.get(), INFINITE);
    DWORD code = kExitFailed;
    GetExitCodeProcess(process.get(), &code);
    return static_cast<int>(code);
}

bool isInside(const fs::path& path, const fs::path& dir)
{
    std::error_code ec;
    const fs::path p = fs::weakly_canonical(path, ec);
    const fs::path d = fs::weakly_canonical(dir, ec);
    const auto [end, _] = std::ranges::mismatch(d, p);
    return end == d.end();
}

// Files of the runtime still in use when `uninstall --all` ends are this very exe (the Settings >
// Apps entry runs tools\wickit.exe) and the DLLs next to it. A copy of the exe in %TEMP%
// (`wickit cleanup-after <pid> <path>...`, internal) waits for this process to exit, then
// deletes exactly those paths (folders only when empty), in order. Returns false if it could not start.
bool startCleanupAfterExit(const Context& c, const std::vector<std::wstring>& paths)
{
    try
    {
        wchar_t tempBuf[MAX_PATH + 1]{};
        THROW_LAST_ERROR_IF(GetTempPathW(MAX_PATH + 1, tempBuf) == 0);
        const fs::path temp = fs::path(tempBuf) / std::format(L"WICKit-cleanup-{}", GetCurrentProcessId());
        fs::create_directories(temp);
        const fs::path self = registration::modulePath(nullptr);
        fs::copy_file(self, temp / self.filename(), fs::copy_options::overwrite_existing);
        for (const auto& e : fs::directory_iterator(c.exeDir))
        {
            if (e.is_regular_file() && lower(e.path().extension().wstring()) == L".dll")
            {
                fs::copy_file(e.path(), temp / e.path().filename(), fs::copy_options::overwrite_existing);
            }
        }
        const auto quote = [](const std::wstring& a) { return L"\"" + a + L"\""; };
        std::wstring cmd = quote((temp / self.filename()).wstring()) + std::format(L" cleanup-after {}", GetCurrentProcessId());
        for (const auto& p : paths)
        {
            cmd += L" " + quote(p);
        }
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        THROW_IF_WIN32_BOOL_FALSE(CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                                                 CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, temp.c_str(), &si, &pi));
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }
    catch (...)
    {
        return false;
    }
}

// Internal command run by startCleanupAfterExit.
int cmdCleanupAfter(const Options& o)
{
    if (o.positional.empty())
    {
        return kExitUsage;
    }
    const DWORD pid = static_cast<DWORD>(std::wcstoul(o.positional.front().c_str(), nullptr, 10));
    if (wil::unique_handle parent(OpenProcess(SYNCHRONIZE, FALSE, pid)); parent)
    {
        WaitForSingleObject(parent.get(), 60'000);
    }
    const bool allowReboot = cli::isElevated();
    cli::FileReport report;
    for (size_t i = 1; i < o.positional.size(); ++i)
    {
        const fs::path p = o.positional[i];
        std::error_code ec;
        for (int attempt = 0; attempt < 20 && fs::exists(p, ec); ++attempt)
        {
            if (fs::is_directory(p, ec) ? RemoveDirectoryW(p.c_str()) : DeleteFileW(p.c_str()))
            {
                break;
            }
            Sleep(250);
        }
        if (fs::exists(p, ec))
        {
            fs::is_directory(p, ec) ? cli::removeDirectory(p, allowReboot, report) : cli::removeFile(p, allowReboot, report);
        }
    }
    // This temporary copy: at the next reboot (administrators), else left in %TEMP%.
    const fs::path dir = registration::modulePath(nullptr).parent_path();
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec))
    {
        cli::removeFile(e.path(), allowReboot, report);
    }
    cli::removeDirectory(dir, allowReboot, report);
    return kExitOk;
}

int cmdUninstall(const Options& o, const Context& c, int argc, wchar_t** argv)
{
    if (o.all && !o.modules.empty())
    {
        return badArguments(L"--all et --modules s'excluent");
    }
    for (const auto& id : o.modules)
    {
        if (registration::findModule(id) == nullptr)
        {
            return badArguments(L"module inconnu : " + toUtf16(id), "unknown_module");
        }
    }
    if (needsElevation(c))
    {
        if (o.elevate && o.all)
        {
            return relaunchElevated(argc, argv);
        }
        return finish(elevationRequired());
    }
    installer::Installer inst(c.root, c.stateFile);
    if (Result r = openState(inst, c); !r.ok)
    {
        return finish(r);
    }
    if (o.openWith)
    {
        // Only the "Open with" entry goes: modules, icons, menu and runtime stay. Not registered again by default.
        Result rw;
        const HRESULT hr = inst.removeOpenWith();
        if (FAILED(hr))
        {
            printWarnings(inst, rw);
            return finish(fromHresult(hr, L"retrait de « Ouvrir avec »"));
        }
        printWarnings(inst, rw);
        if (inst.state().runtime || !inst.state().modules.empty())
        {
            if (const HRESULT hs = inst.setOpenWithOff(true); FAILED(hs))
            {
                return finish(fromHresult(hs, L"état de « Ouvrir avec »"));
            }
        }
        if (inst.empty())
        {
            std::error_code ec;
            fs::remove(c.stateFile, ec);
        }
        if (c.root.isSystem())
        {
            registration::notifyShell();
        }
        out(hr == S_FALSE ? L"open with: nothing to remove" : L"open with removed");
        rw.message = hr == S_FALSE ? L"« Ouvrir avec » n'était pas installé." : L"« Ouvrir avec » retiré.";
        return finish(rw);
    }
    if (o.contextMenu && !o.icons)
    {
        // Only the context menu goes: modules, icons and runtime stay.
        Result rm;
        const HRESULT hr = inst.removeMenu();
        if (FAILED(hr))
        {
            return finish(fromHresult(hr, L"retrait du menu contextuel"));
        }
        if (inst.empty())
        {
            std::error_code ec;
            fs::remove(c.stateFile, ec);
        }
        if (c.root.isSystem())
        {
            registration::notifyShell();
        }
        out(hr == S_FALSE ? L"context menu: nothing to remove" : L"context menu removed");
        rm.message = hr == S_FALSE ? L"Le menu contextuel n'était pas installé." : L"Menu contextuel retiré.";
        return finish(rm);
    }
    if (o.icons)
    {
        // Only the icon pack goes: modules and runtime stay (and the context menu, unless asked too).
        Result ri;
        if (o.contextMenu)
        {
            if (const HRESULT hr = inst.removeMenu(); FAILED(hr))
            {
                return finish(fromHresult(hr, L"retrait du menu contextuel"));
            }
        }
        const HRESULT hr = inst.removeIcons();
        printWarnings(inst, ri);
        if (FAILED(hr))
        {
            return finish(fromHresult(hr, L"retrait des icônes"));
        }
        if (inst.empty())
        {
            std::error_code ec;
            fs::remove(c.stateFile, ec);
        }
        if (c.root.isSystem())
        {
            registration::notifyShell();
        }
        out(hr == S_FALSE ? L"icons: nothing to remove" : L"icons removed");
        ri.message = hr == S_FALSE ? L"Le pack d'icônes n'était pas installé." : L"Icônes retirées.";
        return finish(ri);
    }
    Result r;
    const std::set<std::wstring> before = installedExtensions(inst.state());
    std::vector<std::string> targets = o.modules;
    if (targets.empty())
    {
        for (const auto& m : inst.state().modules)
        {
            targets.push_back(m.id);
        }
    }
    const size_t steps = targets.size() + 2;
    size_t step = 0;
    for (const auto& id : targets)
    {
        progress(static_cast<double>(step++) / steps, L"Désinstallation du module " + toUtf16(id));
        out(L"removing " + toUtf16(id));
        if (const HRESULT hr = inst.remove(id); FAILED(hr))
        {
            printWarnings(inst, r);
            return finish(fromHresult(hr, L"désinstallation du module " + toUtf16(id)));
        }
    }
    printWarnings(inst, r);
    r.changed = diff(before, installedExtensions(inst.state()));
    // Icons and context menu follow the modules: all gone with the last one, else recomputed for the extensions left.
    if (o.modules.empty())
    {
        if (const HRESULT hr = inst.removeOpenWith(); FAILED(hr))
        {
            printWarnings(inst, r);
            return finish(fromHresult(hr, L"retrait de « Ouvrir avec »"));
        }
        if (const HRESULT hr = inst.removeMenu(); FAILED(hr))
        {
            return finish(fromHresult(hr, L"retrait du menu contextuel"));
        }
        if (const HRESULT hr = inst.removeIcons(); FAILED(hr))
        {
            printWarnings(inst, r);
            return finish(fromHresult(hr, L"retrait des icônes"));
        }
        printWarnings(inst, r);
    }
    else if (Result ri; !syncIcons(c, inst, false, false, ri) || !syncMenu(c, inst, false, false, ri) ||
                         !syncOpenWith(c, inst, false, false, false, ri))
    {
        return finish(ri);
    }

    cli::FileReport files;
    std::wstring note;
    if (o.all && inst.state().runtime)
    {
        progress(static_cast<double>(step++) / steps, L"Suppression du runtime");
        const installer::RuntimeState rt = *inst.state().runtime;
        if (const HRESULT hr = inst.removeRuntime(); FAILED(hr))
        {
            return finish(fromHresult(hr, L"suppression de l'entrée Applications"));
        }
        out(L"Settings > Apps entry removed");
        const bool allowReboot = c.root.isSystem() && cli::isElevated();
        const fs::path dir(rt.path);
        for (const auto& f : rt.files)
        {
            if (const HRESULT hr = cli::removeFile(dir / f, allowReboot, files); FAILED(hr))
            {
                out(L"warning: cannot delete " + (dir / f).wstring() + L": " + toUtf16(hresultToString(hr)));
                files.left.push_back((dir / f).wstring());
            }
        }
        if (!rt.shortcut.empty())
        {
            cli::removeFile(rt.shortcut, allowReboot, files);
        }
        cli::removeLeftovers(dir, files);
        if (o.restartExplorer && !files.pendingReboot.empty())
        {
            note += restartExplorerForFiles(files.pendingReboot);
        }
        if (inst.empty())
        {
            std::error_code ec;
            fs::remove(c.stateFile, ec);
        }
        // Folders: deepest first, after their files (at reboot too).
        std::set<fs::path, std::greater<>> dirs;
        for (const auto& f : rt.files)
        {
            for (fs::path p = (dir / f).parent_path(); p.wstring().size() > dir.wstring().size(); p = p.parent_path())
            {
                dirs.insert(p);
            }
        }
        for (const auto& d : dirs)
        {
            cli::removeDirectory(d, allowReboot, files);
        }
        cli::removeDirectory(dir, allowReboot, files);
        // Still there: this exe and its DLLs (in use by this process) and their folders. Deleted by a
        // helper once this process has exited (instead of at reboot).
        std::vector<std::wstring> afterExit;
        if (!files.left.empty() || !files.pendingReboot.empty())
        {
            std::vector<std::wstring> rest = files.left;
            rest.insert(rest.end(), files.pendingReboot.begin(), files.pendingReboot.end());
            std::ranges::stable_sort(rest, [](const std::wstring& a, const std::wstring& b) {
                return fs::is_regular_file(a) && !fs::is_regular_file(b); // files first, folders kept in order
            });
            if (isInside(c.exeDir, dir) && startCleanupAfterExit(c, rest))
            {
                afterExit = rest;
                std::erase_if(files.left, [&](const std::wstring& p) { return std::ranges::find(rest, p) != rest.end(); });
            }
        }
        r.extra["deleted_after_exit"] = json::array();
        for (const auto& p : afterExit)
        {
            r.extra["deleted_after_exit"].push_back(toUtf8(p));
        }
        r.extra["runtime_removed"] = true;
        r.extra["files"] = fileReportJson(files);
        r.extra["reboot_required"] = !files.pendingReboot.empty();
        if (!files.pendingReboot.empty())
        {
            note += std::format(L" {} élément(s) seront supprimés au prochain redémarrage.", files.pendingReboot.size());
        }
        if (!files.left.empty())
        {
            note += std::format(L" {} élément(s) n'ont pas pu être supprimés.", files.left.size());
        }
    }
    else if (inst.empty())
    {
        std::error_code ec;
        fs::remove(c.stateFile, ec);
    }
    if (c.root.isSystem())
    {
        registration::notifyShell();
    }
    progress(1.0, L"Terminé");
    out(L"uninstalled");
    r.message = (o.all ? L"WICKit a été désinstallé." : L"Modules désinstallés.") + note;
    return finish(r);
}

// ---------------------------------------------------------------------------------------------
// runtime install

std::vector<fs::path> packageFiles(const fs::path& package)
{
    std::vector<fs::path> files;
    for (const wchar_t* sub : {L"tools", L"modules", L"icons"})
    {
        std::error_code ec;
        const fs::path base = package / sub;
        for (auto it = fs::recursive_directory_iterator(base, ec); !ec && it != fs::recursive_directory_iterator();
             it.increment(ec))
        {
            const std::wstring name = it->path().filename().wstring();
            if (it->is_regular_file(ec) && name.find(L".old-") == std::wstring::npos && !name.ends_with(L".new") &&
                !name.ends_with(L".pdb") && !name.ends_with(L".ilk"))
            {
                files.push_back(fs::relative(it->path(), package));
            }
        }
    }
    std::ranges::sort(files);
    return files;
}

inline constexpr wchar_t kAppFile[] = L"WICKit.exe";
inline constexpr wchar_t kShortcutFile[] = L"WICKit.lnk";

std::vector<registration::ValueWrite> appsEntryValues(const fs::path& dir, uint64_t totalBytes, bool withApp)
{
    using reg::Hive;
    using reg::Value;
    const std::wstring key(kAppsEntryKey);
    const std::wstring exe = (dir / L"tools" / L"wickit.exe").wstring();
    const auto sz = [&](std::wstring_view name, std::wstring_view v) {
        return registration::ValueWrite{Hive::Software, key, std::wstring(name), Value::sz(v)};
    };
    return {
        sz(L"DisplayName", L"WICKit"),
        sz(L"DisplayVersion", toUtf16(WICKIT_VERSION)),
        sz(L"Publisher", kPublisher),
        sz(L"InstallLocation", dir.wstring()),
        sz(L"UninstallString", L"\"" + exe + L"\" uninstall --all --elevate"),
        registration::ValueWrite{Hive::Software, key, L"EstimatedSize",
                                 Value::dword(static_cast<uint32_t>(std::min<uint64_t>((totalBytes + 1023) / 1024, UINT32_MAX)))},
        registration::ValueWrite{Hive::Software, key, L"NoModify", Value::dword(1)},
        sz(L"DisplayIcon", ((withApp ? dir / kAppFile : fs::path(exe)).wstring() + L",0")),
    };
}

int cmdRuntimeInstall(const Options& o, const Context& ctx)
{
    if (!o.from)
    {
        return badArguments(L"runtime install : --from <dossier du paquet> attendu");
    }
    const fs::path package = *o.from;
    std::error_code ec;
    if (!fs::is_regular_file(package / L"tools" / L"wickit.exe", ec) || !fs::is_directory(package / L"modules", ec))
    {
        return finish(failed("package_invalid", L"Paquet invalide (tools\\wickit.exe et modules\\ attendus) : " +
                                                    package.wstring()));
    }
    if (o.app && !fs::is_regular_file(*o.app, ec))
    {
        return badArguments(L"runtime install --app : fichier introuvable : " + o.app->wstring());
    }
    if (needsElevation(ctx))
    {
        return finish(elevationRequired());
    }
    const fs::path dest = o.runtimeDir ? *o.runtimeDir : o.installDir ? *o.installDir : cli::programFilesDir() / L"WICKit";

    Context c = ctx;
    c.installDir = dest;
    c.stateFile = dest / L"install.json";
    c.moduleDirs = {dest / L"modules"};
    const bool destCreated = !fs::exists(dest, ec);
    fs::create_directories(dest, ec);
    if (ec)
    {
        return finish(fromHresult(HRESULT_FROM_WIN32(static_cast<DWORD>(ec.value())), L"création de " + dest.wstring()));
    }
    installer::Installer inst(c.root, c.stateFile);
    if (Result r = openState(inst, c); !r.ok)
    {
        return finish(r);
    }

    Result r;
    const bool allowReboot = c.root.isSystem() && cli::isElevated();
    cli::FileReport files;
    cli::removeLeftovers(dest, files);

    // 1. Files: the package, and the app in Installer mode (--app, or kept from an earlier Installer install).
    const std::optional<installer::RuntimeState> previous = inst.state().runtime;
    const bool keepApp = !o.app && previous && previous->mode == L"installer" && fs::is_regular_file(dest / kAppFile, ec);
    const bool installerMode = o.app.has_value() || keepApp;
    std::vector<std::pair<fs::path, fs::path>> copies; // source, path relative to dest
    for (const auto& f : packageFiles(package))
    {
        copies.emplace_back(package / f, f);
    }
    if (o.app)
    {
        copies.emplace_back(*o.app, fs::path(kAppFile));
    }
    uint64_t total = 0;
    std::vector<std::wstring> relative;
    std::vector<fs::path> created; // files this run added: removed again if a copy fails
    for (size_t i = 0; i < copies.size(); ++i)
    {
        const auto& [src, rel] = copies[i];
        progress(0.7 * static_cast<double>(i) / static_cast<double>(copies.size()), L"Copie de " + rel.wstring());
        const bool existed = fs::exists(dest / rel, ec);
        if (const HRESULT hr = cli::installFile(src, dest / rel, allowReboot, files); FAILED(hr))
        {
            // Rollback (docs/INSTALLER.md §10.3): what this run added goes away; a first install leaves nothing.
            cli::FileReport undo;
            for (const auto& f : created)
            {
                cli::removeFile(f, false, undo);
            }
            if (destCreated && !previous)
            {
                fs::remove_all(dest, ec);
            }
            Result fr = fromHresult(hr, L"copie de " + rel.wstring());
            fr.message += destCreated && !previous
                              ? L" Rien n'a été installé."
                              : std::format(L" Les {} fichier(s) ajoutés ont été retirés ; les fichiers remplacés restent "
                                            L"ceux de la nouvelle version : relancez l'installation.",
                                            created.size());
            fr.extra["files"] = fileReportJson(files);
            fr.extra["rolled_back"] = true;
            return finish(fr);
        }
        if (!existed)
        {
            created.push_back(dest / rel);
        }
        total += fs::file_size(dest / rel, ec);
        relative.push_back(rel.wstring());
    }
    if (keepApp)
    {
        relative.push_back(kAppFile);
        total += fs::file_size(dest / kAppFile, ec);
    }

    // Start menu shortcut (Installer mode). In a test root: --shortcut-dir, else the runtime folder.
    std::wstring shortcut;
    if (installerMode)
    {
        // An update keeps the shortcut where the first install put it.
        const fs::path lnk = o.shortcutDir                                  ? *o.shortcutDir / kShortcutFile
                             : previous && !previous->shortcut.empty()      ? fs::path(previous->shortcut)
                             : c.root.isSystem()                            ? cli::commonProgramsDir() / kShortcutFile
                                                                            : dest / kShortcutFile;
        progress(0.72, L"Raccourci du menu Démarrer");
        if (const HRESULT hr = cli::createShortcut(lnk, dest / kAppFile, L"Formats d'image et de vidéo pour Windows");
            FAILED(hr))
        {
            return finish(fromHresult(hr, L"raccourci " + lnk.wstring()));
        }
        shortcut = lnk.wstring();
    }
    if (previous && !previous->shortcut.empty() && previous->shortcut != shortcut)
    {
        cli::removeFile(previous->shortcut, allowReboot, files);
    }
    // Files of the previous version that the package no longer has.
    if (inst.state().runtime)
    {
        for (const auto& old : inst.state().runtime->files)
        {
            if (std::ranges::find(relative, old) == relative.end())
            {
                cli::removeFile(dest / old, allowReboot, files);
            }
        }
    }

    // 2. Settings > Apps entry, recorded in install.json.
    progress(0.75, L"Entrée Paramètres › Applications");
    installer::RuntimeState rt;
    rt.path = dest.wstring();
    rt.version = toUtf16(WICKIT_VERSION);
    rt.files = relative;
    rt.appsEntry = installer::OwnedKeyRef{reg::Hive::Software, std::wstring(kAppsEntryKey)};
    rt.mode = installerMode ? L"installer" : L"portable";
    rt.shortcut = shortcut;
    if (const HRESULT hr = inst.applyRuntime(rt, appsEntryValues(dest, total, installerMode)); FAILED(hr))
    {
        return finish(fromHresult(hr, L"entrée Paramètres › Applications"));
    }

    // 3. Modules registered from another folder (the package, or the folder of this exe) move to
    //    the runtime: removed there, registered here with the same extensions.
    const std::set<std::wstring> before = installedExtensions(inst.state());
    std::vector<fs::path> others{package / L"install.json", exeBasedInstallDir(c.exeDir) / L"install.json"};
    std::vector<std::string> moved;
    bool iconsMoved = false; // the icon pack of the other folder moves too, with its replacement request
    bool menuMoved = false;  // and the context menu
    bool openWithMoved = false; // and the "Open with" entry
    installer::IconReplaceRequest movedReplace;
    for (const auto& file : others)
    {
        if (fs::equivalent(file, c.stateFile, ec) || !fs::exists(file, ec))
        {
            continue;
        }
        installer::Installer old(c.root, file);
        if (FAILED(old.open()))
        {
            continue; // another root or unreadable: left alone
        }
        // The icon pack goes first: the keys it shares with the modules are then freed in the right order, and
        // the pack is registered again from the runtime folder below.
        if (old.state().openWith)
        {
            if (const HRESULT hr = old.removeOpenWith(); FAILED(hr))
            {
                return finish(fromHresult(hr, L"retrait de l'ancien « Ouvrir avec »"));
            }
            openWithMoved = true;
        }
        if (old.state().menu)
        {
            if (const HRESULT hr = old.removeMenu(); FAILED(hr))
            {
                return finish(fromHresult(hr, L"retrait de l'ancien menu contextuel"));
            }
            menuMoved = true;
        }
        if (old.state().icons)
        {
            movedReplace = old.state().icons->replace;
            if (const HRESULT hr = old.removeIcons(); FAILED(hr))
            {
                return finish(fromHresult(hr, L"retrait des anciennes icônes"));
            }
            iconsMoved = true;
        }
        const std::vector<installer::ModuleState> mods = old.state().modules;
        for (const auto& m : mods)
        {
            if (const HRESULT hr = old.remove(m.id); FAILED(hr))
            {
                return finish(fromHresult(hr, L"retrait de l'ancien enregistrement de " + toUtf16(m.id)));
            }
            if (!inst.state().module(m.id))
            {
                registration::ModulePlan plan;
                const formats::Module* fm = registration::findModule(m.id);
                const auto dll = fm ? findDll(c.moduleDirs, *fm) : std::nullopt;
                if (dll && SUCCEEDED(registration::planModule(m.id, dll->wstring(), m.extensions, plan)))
                {
                    if (const HRESULT hr = inst.apply(plan); FAILED(hr))
                    {
                        return finish(fromHresult(hr, L"enregistrement de " + toUtf16(m.id)));
                    }
                    moved.push_back(m.id);
                }
            }
        }
        if (old.empty())
        {
            fs::remove(file, ec);
        }
    }

    // 4. Modules already registered here: registered again from the new files (new keys, patterns...).
    progress(0.85, L"Mise à jour de l'enregistrement des modules");
    const std::vector<installer::ModuleState> mods = inst.state().modules;
    for (const auto& m : mods)
    {
        if (std::ranges::find(moved, m.id) != moved.end())
        {
            continue;
        }
        const formats::Module* fm = registration::findModule(m.id);
        const auto dll = fm ? findDll(c.moduleDirs, *fm) : std::nullopt;
        if (!dll)
        {
            out(L"warning: module " + toUtf16(m.id) + L" is registered but its DLL is not in the package");
            continue;
        }
        registration::ModulePlan plan;
        if (const HRESULT hr = registration::planModule(m.id, dll->wstring(), m.extensions, plan); FAILED(hr))
        {
            return finish(fromHresult(hr, L"plan du module " + toUtf16(m.id)));
        }
        if (const HRESULT hr = inst.apply(plan); FAILED(hr))
        {
            return finish(fromHresult(hr, L"enregistrement de " + toUtf16(m.id)));
        }
    }
    // The icon pack, if registered, now points to the copies in the runtime folder.
    if (Result ri; !syncIcons(c, inst, iconsMoved, false, ri, iconsMoved ? &movedReplace : nullptr))
    {
        return finish(ri);
    }
    if (Result rm; !syncMenu(c, inst, menuMoved, false, rm))
    {
        return finish(rm);
    }
    // "Open with": default in Installer mode (unless turned off), follows the runtime and its app.
    if (Result rw; !syncOpenWith(c, inst, openWithMoved || (installerMode && !inst.state().openWithOff && !inst.state().modules.empty()),
                                 false, false, rw))
    {
        return finish(rw);
    }
    printWarnings(inst, r);
    r.changed = diff(before, installedExtensions(inst.state()));
    for (const auto& id : moved)
    {
        for (const auto& e : inst.state().module(id)->extensions)
        {
            r.changed.insert(e);
        }
    }
    if (c.root.isSystem() && !mods.empty())
    {
        registration::notifyShell();
    }
    progress(1.0, L"Terminé");

    out(L"runtime       : " + dest.wstring());
    out(std::format(L"files         : {} copied, {} unchanged, {} in use replaced, {} pending reboot",
                    files.copied.size(), files.unchanged.size(), files.replacedInUse.size(), files.pendingReboot.size()));
    r.extra["runtime"] = json{{"installed", true}, {"path", jstr(dest.wstring())}, {"version", WICKIT_VERSION},
                              {"mode", installerMode ? "installer" : "portable"},
                              {"shortcut", shortcut.empty() ? json(nullptr) : json(jstr(shortcut))}};
    r.extra["files"] = fileReportJson(files);
    r.extra["reboot_required"] = !files.pendingReboot.empty();
    r.message = std::format(L"Runtime installé dans {} ({} fichier(s) copié(s)).", dest.wstring(), files.copied.size());
    if (!files.replacedInUse.empty())
    {
        r.message += std::format(L" {} fichier(s) en cours d'utilisation remplacé(s) ; les anciennes copies seront supprimées "
                                 L"au prochain redémarrage.",
                                 files.replacedInUse.size());
    }
    return finish(r);
}

// ---------------------------------------------------------------------------------------------
// status

// Decoder WIC picks for `file` (CreateDecoderFromStream, as wickitprobe's system mode and Explorer).
std::wstring wicChoice(IWICImagingFactory* factory, const fs::path& file)
{
    wil::com_ptr_nothrow<IStream> stream;
    if (FAILED(SHCreateStreamOnFileEx(file.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, FILE_ATTRIBUTE_NORMAL, FALSE,
                                      nullptr, &stream)))
    {
        return {};
    }
    wil::com_ptr_nothrow<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)))
    {
        return {};
    }
    wil::com_ptr_nothrow<IWICBitmapDecoderInfo> info;
    if (FAILED(decoder->GetDecoderInfo(&info)))
    {
        return {};
    }
    UINT len = 0;
    if (FAILED(info->GetFriendlyName(0, nullptr, &len)) || len == 0)
    {
        return {};
    }
    std::wstring name(len, L'\0');
    if (FAILED(info->GetFriendlyName(len, name.data(), &len)))
    {
        return {};
    }
    name.resize(wcsnlen(name.c_str(), name.size()));
    return name;
}

// First file of `dir` with extension `ext` (case-insensitive).
std::optional<fs::path> sampleFor(const std::vector<fs::path>& samples, std::wstring_view ext)
{
    for (const auto& s : samples)
    {
        if (lower(s.extension().wstring()) == ext)
        {
            return s;
        }
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------------------------
// Previous installations: our decoder CLSIDs registered from another folder than the current
// install dir (an older package registered with regsvr32 or `wickit install`), or registered
// without being recorded in install.json (orphans).

struct RegisteredInstall
{
    fs::path installDir;                 // folder of its install.json (installDirOf rule)
    std::set<std::string> modules;       // modules whose decoders point there
    std::set<std::wstring> dlls;         // InprocServer32 paths
    std::vector<std::wstring> clsids;    // registered decoder CLSIDs
    bool hasInstallJson = false;
    std::vector<std::wstring> extensions; // from its install.json, when readable
    std::wstring runtimeVersion;          // from its install.json, when it has a runtime
};

std::wstring guidString(const GUID& g)
{
    wchar_t text[39]{};
    StringFromGUID2(g, text, 39);
    return text;
}

fs::path installDirOfDll(const fs::path& dll)
{
    fs::path dir = dll.parent_path();
    if (_wcsicmp(dir.filename().c_str(), L"modules") == 0)
    {
        dir = dir.parent_path();
    }
    return dir;
}

bool samePath(const fs::path& a, const fs::path& b)
{
    std::error_code ec;
    const fs::path ca = fs::weakly_canonical(a, ec);
    const fs::path cb = fs::weakly_canonical(b, ec);
    return _wcsicmp(ca.wstring().c_str(), cb.wstring().c_str()) == 0;
}

// Registrations grouped by install dir. `current` (the state of c.installDir) separates the
// current installation from the others; a module registered from c.installDir but absent from
// `current` is an orphan of the current folder.
std::vector<RegisteredInstall> scanRegistrations(const Context& c, const installer::InstallState& current,
                                                 std::vector<RegisteredInstall>& orphansHere)
{
    std::map<std::wstring, RegisteredInstall> byDir;
    for (const auto& f : formats::kAll)
    {
        if (!f.isWic || IsEqualGUID(f.clsid, GUID_NULL))
        {
            continue;
        }
        const std::wstring clsid = guidString(f.clsid);
        const auto server = readString(c.root, reg::Hive::Classes, L"CLSID\\" + clsid + L"\\InprocServer32", L"");
        if (!server || server->empty())
        {
            continue;
        }
        const fs::path dir = installDirOfDll(*server);
        const bool here = samePath(dir, c.installDir);
        // Recorded in the current install.json with this very DLL (the modules folder may be elsewhere,
        // e.g. --modules-dir): the normal case.
        if (const installer::ModuleState* ms = current.module(f.module); ms != nullptr && samePath(ms->dll, *server))
        {
            continue;
        }
        auto& e = byDir[(here ? L"*" : L"") + dir.wstring()];
        e.installDir = dir;
        e.modules.insert(std::string(f.module));
        e.dlls.insert(*server);
        e.clsids.push_back(clsid);
    }

    std::vector<RegisteredInstall> others;
    for (auto& [key, e] : byDir)
    {
        std::error_code ec;
        const fs::path stateFile = e.installDir / L"install.json";
        e.hasInstallJson = !key.starts_with(L"*") && fs::is_regular_file(stateFile, ec);
        if (e.hasInstallJson)
        {
            installer::InstallState s;
            if (SUCCEEDED(installer::InstallState::load(stateFile, s)))
            {
                for (const auto& m : s.modules)
                {
                    e.extensions.insert(e.extensions.end(), m.extensions.begin(), m.extensions.end());
                }
                if (s.runtime)
                {
                    e.runtimeVersion = s.runtime->version;
                }
            }
        }
        (key.starts_with(L"*") ? orphansHere : others).push_back(std::move(e));
    }
    return others;
}

json registeredInstallJson(const RegisteredInstall& e, std::string_view kind)
{
    json modules = json::array();
    for (const auto& m : e.modules)
    {
        modules.push_back(m);
    }
    json dlls = json::array();
    std::error_code ec;
    bool dllsPresent = true;
    for (const auto& d : e.dlls)
    {
        dlls.push_back(toUtf8(d));
        dllsPresent = dllsPresent && fs::is_regular_file(d, ec);
    }
    json exts = json::array();
    for (const auto& x : e.extensions)
    {
        exts.push_back(toUtf8(x));
    }
    return json{{"kind", kind},
                {"install_dir", jstr(e.installDir.wstring())},
                {"install_json", e.hasInstallJson},
                {"runtime_version", jstrOrNull(e.runtimeVersion)},
                {"modules", std::move(modules)},
                {"extensions", std::move(exts)},
                {"dlls", std::move(dlls)},
                {"dlls_present", dllsPresent}};
}

// "1.2.10" < "1.10.0": numeric comparison of dot-separated parts; non-numeric parts count as 0.
bool versionLess(std::wstring_view a, std::wstring_view b)
{
    const auto parts = [](std::wstring_view v) {
        v = v.substr(0, std::min(v.find_first_of(L"+-"), v.size())); // SemVer: "-pre" and "+build" do not count here
        std::vector<unsigned long> p;
        size_t pos = 0;
        while (pos <= v.size())
        {
            const size_t next = std::min(v.find(L'.', pos), v.size());
            p.push_back(std::wcstoul(std::wstring(v.substr(pos, next - pos)).c_str(), nullptr, 10));
            pos = next + 1;
        }
        return p;
    };
    auto pa = parts(a), pb = parts(b);
    const size_t n = std::max(pa.size(), pb.size());
    pa.resize(n, 0);
    pb.resize(n, 0);
    return pa < pb;
}

// uninstall --orphans: removes our decoder registrations that no install.json records (CLSID key and
// WIC category instance). Extension keys written by such a registration cannot be restored (no backup):
// they are left as they are and reported.
int cmdUninstallOrphans(const Options& o, const Context& c)
{
    if (o.all || !o.modules.empty())
    {
        return badArguments(L"--orphans s'utilise seul");
    }
    if (needsElevation(c))
    {
        return finish(elevationRequired());
    }
    installer::Installer inst(c.root, c.stateFile);
    if (Result r = openState(inst, c); !r.ok)
    {
        return finish(r);
    }
    std::vector<RegisteredInstall> targets;
    for (auto& e : scanRegistrations(c, inst.state(), targets))
    {
        if (!e.hasInstallJson)
        {
            targets.push_back(std::move(e));
        }
    }
    Result r;
    json removed = json::array();
    for (const auto& e : targets)
    {
        for (const auto& clsid : e.clsids)
        {
            HRESULT hr = reg::deleteTree(c.root, reg::Hive::Classes, L"CLSID\\" + clsid);
            if (SUCCEEDED(hr))
            {
                hr = reg::deleteTree(c.root, reg::Hive::Classes,
                                     L"CLSID\\" + std::wstring(registration::kDecoderCategory) + L"\\Instance\\" + clsid);
            }
            if (FAILED(hr))
            {
                return finish(fromHresult(hr, L"suppression de " + clsid));
            }
            removed.push_back(toUtf8(clsid));
            out(L"removed " + clsid + L" (" + e.installDir.wstring() + L")");
        }
    }
    if (!removed.empty() && c.root.isSystem())
    {
        registration::notifyShell();
    }
    r.message = removed.empty() ? L"Aucun enregistrement orphelin."
                                : std::format(L"{} décodeur(s) orphelin(s) retiré(s).", removed.size());
    r.extra["removed"] = std::move(removed);
    return finish(r);
}

int cmdStatus(const Options& o, const Context& c)
{
    installer::Installer inst(c.root, c.stateFile);
    if (Result r = openState(inst, c); !r.ok)
    {
        return finish(r);
    }
    std::map<std::wstring, std::vector<registration::WicDecoderEntry>> byExt;
    const HRESULT wicHr = registration::wicDecodersByExtension(byExt);

    // Samples for wic_choice: --samples, else <install dir>\samples.
    std::vector<fs::path> samples;
    {
        std::error_code ec;
        const fs::path dir = o.samplesDir ? *o.samplesDir : c.installDir / L"samples";
        for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
        {
            if (it->is_regular_file(ec))
            {
                samples.push_back(it->path());
            }
        }
        std::ranges::sort(samples);
    }
    auto co = wil::CoInitializeEx(COINIT_MULTITHREADED);
    auto factory = wil::CoCreateInstanceNoThrow<IWICImagingFactory>(CLSID_WICImagingFactory);

    const auto& state = inst.state();
    json j{{"schema", kSchema}, {"version", WICKIT_VERSION}};
    if (state.runtime)
    {
        j["runtime"] = json{{"installed", true}, {"path", jstr(state.runtime->path)}, {"version", jstr(state.runtime->version)},
                            {"mode", jstr(state.runtime->mode)}};
    }
    else
    {
        j["runtime"] = json{{"installed", false}, {"path", nullptr}, {"version", nullptr}, {"mode", nullptr}};
    }
    // Runtime older than this CLI's package, and this CLI is not the runtime's own copy: the app offers
    // "Mettre à jour" (runtime install --from <package>).
    const bool runningFromRuntime = state.runtime && isInside(c.exeDir, fs::path(state.runtime->path));
    j["runtime"]["update_available"] =
        state.runtime && !runningFromRuntime && versionLess(state.runtime->version, toUtf16(WICKIT_VERSION));
    j["runtime"]["running_from_runtime"] = runningFromRuntime;

    // Earlier installations registered from another folder, and orphans of the current folder.
    {
        std::vector<RegisteredInstall> orphans;
        const auto others = scanRegistrations(c, state, orphans);
        j["other_installs"] = json::array();
        for (const auto& e : others)
        {
            j["other_installs"].push_back(registeredInstallJson(e, e.hasInstallJson ? "previous" : "orphan"));
            out(L"other install : " + e.installDir.wstring() + (e.hasInstallJson ? L"" : L" (no install.json)"));
        }
        for (const auto& e : orphans)
        {
            j["other_installs"].push_back(registeredInstallJson(e, "orphan"));
            out(L"orphan        : decoders registered from " + e.installDir.wstring() + L" but not in install.json");
        }
    }
    j["install_dir"] = jstr(c.installDir.wstring());
    j["root"] = jstr(c.root.id());
    j["wic_inventory"] = SUCCEEDED(wicHr);
    j["modules"] = json::array();

    for (const auto& m : formats::kModules)
    {
        const auto dll = findDll(c.moduleDirs, m);
        const installer::ModuleState* ms = state.module(m.id);
        std::vector<std::wstring> defaults;
        if (dll && m.isWic)
        {
            defaults = SUCCEEDED(wicHr) ? registration::defaultExtensionsForMachine(m.id, dll->wstring(), byExt)
                                        : registration::defaultExtensions(m.id, dll->wstring());
        }
        json jm{{"id", std::string(m.id)},
                {"name", nullptr},
                {"dll", jstr(m.dll)},
                {"present", dll.has_value()},
                {"installed", ms != nullptr},
                {"wic", m.isWic},
                {"formats", json::array()}};
        std::wstring moduleName;
        out(std::format(L"{} ({}): {}{}", toUtf16(m.id), m.dll, dll ? L"present" : L"absent", ms ? L", installed" : L""));
        for (const auto& f : formats::kAll)
        {
            if (f.module != m.id)
            {
                continue;
            }
            moduleName += (moduleName.empty() ? L"" : L", ") + std::wstring(f.name);
            // "available" = plugins present (requires_any). A missing external component is reported apart
            // (external_missing): the user can still check the format, the app then asks for the component.
            formats::Format withoutExternal = f;
            withoutExternal.requiresExternal = {};
            const bool available = dll && f.implemented && registration::formatAvailable(withoutExternal, dll->wstring());
            // Components installed separately (formats.toml requires_external) and the ones missing or too
            // old on this machine: the app asks for them when the user checks the format.
            json requiresExternal = json::array();
            json externalMissing = json::array();
            for (const auto component : f.requiresExternal)
            {
                requiresExternal.push_back(toUtf8(component));
                if (dll && !external::available(component, dll->parent_path().wstring()))
                {
                    externalMissing.push_back(toUtf8(component));
                }
            }
            json jf{{"id", std::string(f.id)},
                    {"requires_external", requiresExternal},
                    {"external_missing", externalMissing},
                    {"name", jstr(f.name)},
                    {"implemented", f.implemented},
                    {"available", available},
                    {"extensions", json::array()}};
            for (const auto e16 : f.extensions)
            {
                const std::wstring e = lower(std::wstring(e16));
                std::wstring windowsDecoder;
                if (const auto it = byExt.find(e); it != byExt.end())
                {
                    const auto other = std::ranges::find_if(it->second, [](const auto& d) { return !d.ours && d.works; });
                    if (other != it->second.end())
                    {
                        windowsDecoder = other->name;
                    }
                }
                std::wstring choice;
                std::optional<fs::path> sample = sampleFor(samples, e);
                if (sample && factory)
                {
                    choice = wicChoice(factory.get(), *sample);
                }
                const bool isDefault = dll ? std::ranges::find(defaults, e) != defaults.end()
                                           : (f.enabledByDefault && f.implemented);
                const bool selected = ms && std::ranges::find(ms->extensions, e) != ms->extensions.end();
                jf["extensions"].push_back(json{{"ext", toUtf8(e)},
                                                {"default", isDefault},
                                                {"catalog_default", f.enabledByDefault},
                                                {"selected", selected},
                                                {"has_icon", !icons::logoFor(f, e).empty()},
                                                {"windows_decoder", jstrOrNull(windowsDecoder)},
                                                {"wic_choice", jstrOrNull(choice)},
                                                {"wic_choice_sample", sample ? jstr(sample->wstring()) : json(nullptr)}});
                out(std::format(L"  {:<8} {}{}  windows: {}  wic: {}", e, selected ? L"[x]" : L"[ ]",
                                isDefault ? L" (default)" : L"", windowsDecoder.empty() ? L"-" : windowsDecoder,
                                choice.empty() ? (sample ? L"(none)" : L"(no sample)") : choice));
            }
            jm["formats"].push_back(std::move(jf));
        }
        jm["name"] = jstr(moduleName);
        j["modules"].push_back(std::move(jm));
    }
    {
        json ic{{"enabled", state.icons.has_value()}, {"extensions", json::array()}, {"dir", nullptr},
                {"replaced", json::array()}, {"replace", json{{"all", false}, {"extensions", json::array()}}},
                {"excluded", json::array()}};
        if (state.icons)
        {
            ic["dir"] = jstr(state.icons->dir);
            for (const auto& e : state.icons->replaced)
            {
                ic["replaced"].push_back(toUtf8(e));
            }
            ic["replace"]["all"] = state.icons->replace.all;
            for (const auto& e : state.icons->replace.extensions)
            {
                ic["replace"]["extensions"].push_back(toUtf8(e));
            }
            for (const auto& e : state.icons->extensions)
            {
                ic["extensions"].push_back(toUtf8(e));
            }
            for (const auto& e : state.icons->replace.exclude)
            {
                ic["excluded"].push_back(toUtf8(e));
            }
        }
        j["icons"] = std::move(ic);
    }
    {
        json cm{{"enabled", state.menu.has_value()}, {"extensions", json::array()}, {"exe", nullptr}};
        if (state.menu)
        {
            cm["exe"] = jstr(state.menu->exe);
            for (const auto& e : state.menu->extensions)
            {
                cm["extensions"].push_back(toUtf8(e));
            }
        }
        j["context_menu"] = std::move(cm);
    }
    {
        json ow{{"enabled", state.openWith.has_value()},
                {"turned_off", state.openWithOff},
                {"available", state.runtime && state.runtime->mode == L"installer"},
                {"extensions", json::array()},
                {"exe", nullptr}};
        if (state.openWith)
        {
            ow["exe"] = jstr(state.openWith->exe);
            for (const auto& e : state.openWith->extensions)
            {
                ow["extensions"].push_back(toUtf8(e));
            }
        }
        j["open_with"] = std::move(ow);
    }
    if (g_json)
    {
        printJson(j);
    }
    return kExitOk;
}

// ---------------------------------------------------------------------------------------------
// doctor

const char* severityName(installer::Severity s)
{
    switch (s)
    {
    case installer::Severity::Error:
        return "error";
    case installer::Severity::Warning:
        return "warning";
    default:
        return "info";
    }
}

int cmdDoctor(const Context& c)
{
    installer::Installer inst(c.root, c.stateFile);
    if (Result r = openState(inst, c); !r.ok)
    {
        if (g_json)
        {
            printJson(json{{"schema", kSchema},
                           {"ok", false},
                           {"error", r.error},
                           {"issues", json::array({json{{"severity", "error"},
                                                        {"code", r.error},
                                                        {"message", toUtf8(r.message)},
                                                        {"ext", nullptr}}})}});
        }
        else
        {
            err(r.message);
        }
        return kExitFailed;
    }
    out(L"root          : " + c.root.id());
    out(L"install.json  : " + c.stateFile.wstring() + (inst.state().modules.empty() ? L" (nothing installed)" : L""));
    if (inst.state().runtime)
    {
        out(L"runtime       : " + inst.state().runtime->path + L" (" + inst.state().runtime->version + L")");
    }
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

    // Formats that cannot be registered on this machine, and why (requires_any / requires_external).
    for (const auto& m : formats::kModules)
    {
        if (!m.isWic)
        {
            continue;
        }
        const auto dll = findDll(c.moduleDirs, m);
        if (!dll)
        {
            continue;
        }
        for (const auto& f : formats::kAll)
        {
            if (f.module == m.id && f.implemented)
            {
                if (const std::wstring why = unavailableReason(f, *dll); !why.empty())
                {
                    out(std::format(L"unavailable   : {} ({}): {}", toUtf16(f.id), f.name, why));
                }
            }
        }
    }

    std::vector<installer::Issue> issues;
    if (const HRESULT hr = inst.check(issues); FAILED(hr))
    {
        issues.push_back(installer::Issue{L"check failed: " + toUtf16(hresultToString(hr)), "check_failed",
                                          installer::Severity::Error, L"",
                                          L"vérification impossible : " + toUtf16(hresultToString(hr))});
    }
    if (inst.state().modules.empty())
    {
        issues.push_back(installer::Issue{L"nothing installed", "nothing_installed", installer::Severity::Info, L"",
                                          L"Aucun module n'est installé."});
    }
    {
        std::vector<RegisteredInstall> orphans;
        for (const auto& e : scanRegistrations(c, inst.state(), orphans))
        {
            std::wstring mods;
            for (const auto& m : e.modules)
            {
                mods += (mods.empty() ? L"" : L", ") + toUtf16(m);
            }
            issues.push_back(installer::Issue{
                L"decoders registered from another folder: " + e.installDir.wstring(),
                e.hasInstallJson ? "other_install" : "orphan_registration", installer::Severity::Warning, L"",
                e.hasInstallJson
                    ? L"Une autre installation d'WICKit est enregistrée depuis " + e.installDir.wstring() + L" (" +
                          mods + L") : la retirer ou la reprendre dans l'installation actuelle."
                    : L"Des décodeurs WICKit (" + mods + L") sont enregistrés depuis " + e.installDir.wstring() +
                          L" sans install.json : `wickit uninstall --orphans` les retire."});
        }
        for (const auto& e : orphans)
        {
            issues.push_back(installer::Issue{
                L"decoders registered from the install dir but missing from install.json", "orphan_registration",
                installer::Severity::Warning, L"",
                L"Des décodeurs WICKit sont enregistrés depuis " + e.installDir.wstring() +
                    L" sans figurer dans install.json : `wickit uninstall --orphans` les retire."});
        }
    }

    if (c.root.isSystem() && !inst.state().modules.empty())
    {
        // Which decoders WIC sees for our extensions: ours must be there; others are reported.
        std::map<std::wstring, std::vector<registration::WicDecoderEntry>> byExt;
        if (const HRESULT hr = registration::wicDecodersByExtension(byExt); FAILED(hr))
        {
            issues.push_back(installer::Issue{L"WIC enumeration failed: " + toUtf16(hresultToString(hr)), "wic_enum_failed",
                                              installer::Severity::Error, L"",
                                              L"énumération WIC impossible : " + toUtf16(hresultToString(hr))});
        }
        else
        {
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
                                continue;
                            }
                            others += (others.empty() ? L"" : L", ") + d.name + (d.works ? L"" : L" (does not start)");
                            issues.push_back(installer::Issue{
                                e + L": also decoded by " + d.name + (d.works ? L"" : L" (does not start)"),
                                d.works ? "other_decoder" : "other_decoder_broken", installer::Severity::Info, e,
                                std::format(L"{} : autre décodeur WIC « {} »{}", e, d.name,
                                            d.works ? L"" : L" (ne démarre pas)")});
                        }
                    }
                    out(std::format(L"  {:<8} WIC: {}{}", e, ours ? L"WICKit" : L"WICKit NOT SEEN",
                                    others.empty() ? L"" : L"; also: " + others));
                    if (!ours)
                    {
                        issues.push_back(installer::Issue{e + L": WIC does not list the WICKit decoder", "wic_not_listed",
                                                          installer::Severity::Error, e,
                                                          e + L" : WIC ne liste pas le décodeur WICKit"});
                    }
                }
            }
        }
    }
    else if (!c.root.isSystem())
    {
        out(L"WIC check     : skipped (test root: WIC reads the real machine only)");
    }

    size_t problems = 0;
    json ji = json::array();
    for (const auto& i : issues)
    {
        const bool problem = i.severity != installer::Severity::Info;
        problems += problem ? 1 : 0;
        if (problem)
        {
            out(L"problem: " + i.text);
        }
        ji.push_back(json{{"severity", severityName(i.severity)},
                          {"code", i.code.empty() ? std::string("other") : i.code},
                          {"message", toUtf8(i.messageFr.empty() ? i.text : i.messageFr)},
                          {"ext", jstrOrNull(i.extension)}});
    }
    out(problems == 0 ? std::wstring(L"doctor: OK") : std::format(L"doctor: {} problem(s)", problems));
    if (g_json)
    {
        printJson(json{{"schema", kSchema}, {"ok", problems == 0}, {"issues", ji}});
    }
    return problems == 0 ? kExitOk : kExitFailed;
}

// ---------------------------------------------------------------------------------------------
// fetch: guided retrieval of an external component (app/wickit/fetch.h). Never runs the file.

std::wstring firstModuleDir(const Context& c)
{
    std::error_code ec;
    for (const auto& d : c.moduleDirs)
    {
        if (fs::is_directory(d, ec))
        {
            return d.wstring();
        }
    }
    return {};
}

json sdkJson(const cli::fetch::Sdk& s, const cli::fetch::Installed& inst)
{
    json patterns = json::array();
    for (const auto& p : s.patterns)
    {
        patterns.push_back(toUtf8(p));
    }
    return json{{"id", s.id},
                {"name", jstr(s.name)},
                {"page", jstr(s.page)},
                {"patterns", std::move(patterns)},
                {"publisher", jstr(s.publisher)},
                {"action", s.action},
                {"modules", s.modules},
                {"installed", inst.installed},
                {"too_old", inst.tooOld},
                {"version", jstrOrNull(inst.version)},
                {"minimum_version", jstrOrNull(inst.minimum)},
                {"detail", jstrOrNull(inst.detail)}};
}

// Checks a downloaded file: Authenticode signature, signer, SHA-256.
Result verifyDownload(const cli::fetch::Sdk& sdk, const fs::path& file, bool foundExisting)
{
    std::error_code ec;
    if (!fs::is_regular_file(file, ec))
    {
        return failed("file_not_found", L"Fichier introuvable : " + file.wstring());
    }
    progress(0.8, L"Vérification de la signature de " + file.filename().wstring());
    const auto sig = cli::fetch::verifySignature(file);
    const bool publisherOk = sig.signedValid && cli::fetch::publisherMatches(sig.signer, sdk.publisher);
    const std::wstring hash = cli::fetch::sha256(file);

    Result r;
    if (!sig.signedValid)
    {
        r = failed("signature_invalid", L"« " + file.filename().wstring() +
                                            L" » n'a pas de signature numérique valide : il n'est pas utilisé. "
                                            L"Téléchargez-le de nouveau depuis la page officielle.");
    }
    else if (!publisherOk)
    {
        r = failed("publisher_mismatch", L"« " + file.filename().wstring() + L" » est signé par « " + sig.signer +
                                             L" », pas par l'éditeur attendu (« " + sdk.publisher +
                                             L" ») : il n'est pas utilisé.");
    }
    else
    {
        r.message = L"« " + file.filename().wstring() + L" » vérifié : signé par « " + sig.signer + L" ».";
    }
    r.extra["sdk"] = sdk.id;
    r.extra["file"] = jstr(file.wstring());
    r.extra["found_existing"] = foundExisting;
    r.extra["size"] = static_cast<uint64_t>(fs::file_size(file, ec));
    r.extra["sha256"] = jstrOrNull(hash);
    r.extra["signature"] = json{{"valid", sig.signedValid},
                                {"status", std::format("0x{:08X}", static_cast<uint32_t>(sig.status))},
                                {"signer", jstrOrNull(sig.signer)},
                                {"expected_publisher", jstr(sdk.publisher)},
                                {"publisher_ok", publisherOk}};
    r.extra["next"] = r.ok ? json{{"action", sdk.action}, {"path", jstr(file.wstring())}} : json(nullptr);
    progress(1.0, r.ok ? L"Fichier vérifié" : L"Fichier refusé");
    return r;
}

int cmdFetch(const Options& o)
{
    const Context c = makeContext(o);
    const std::wstring moduleDir = firstModuleDir(c);
    if (o.list)
    {
        if (!o.positional.empty())
        {
            return badArguments(L"fetch --list : aucun autre argument attendu");
        }
        Result r;
        r.extra["sdks"] = json::array();
        for (const auto& s : cli::fetch::catalog())
        {
            const auto inst = cli::fetch::installedState(s, moduleDir);
            out(std::format(L"{:<12} {}  {}", toUtf16(s.id),
                            inst.installed ? L"installé    " : inst.tooOld ? L"trop ancien " : L"non installé", s.name));
            r.extra["sdks"].push_back(sdkJson(s, inst));
        }
        return finish(r);
    }
    if (o.positional.size() != 1)
    {
        return badArguments(L"fetch : nom du composant attendu (wickit fetch --list)");
    }
    const std::string id = toUtf8(lower(o.positional.front()));
    const cli::fetch::Sdk* sdk = cli::fetch::find(id);
    if (sdk == nullptr)
    {
        return badArguments(L"fetch : composant inconnu « " + o.positional.front() + L" » (wickit fetch --list)",
                            "unknown_sdk");
    }

    // Manual choice of the file (app: "Choisir le fichier…").
    if (o.fetchFile)
    {
        return finish(verifyDownload(*sdk, *o.fetchFile, false));
    }

    const auto inst = cli::fetch::installedState(*sdk, moduleDir);
    if (inst.installed)
    {
        Result r;
        r.message = sdk->name + L" est déjà installé (" + inst.detail + L").";
        r.extra["sdk"] = sdk->id;
        r.extra["already_installed"] = true;
        r.extra["detail"] = jstr(inst.detail);
        r.extra["next"] = nullptr;
        return finish(r);
    }

    const std::optional<fs::path> dir = o.downloadsDir ? o.downloadsDir : cli::fetch::downloadsFolder();
    std::error_code ec;
    if (!dir || !fs::is_directory(*dir, ec))
    {
        return finish(failed("downloads_not_found", L"Dossier Téléchargements introuvable : choisissez le fichier "
                                                    L"à la main."));
    }

    // A matching file already downloaded (and complete) is used directly.
    if (const auto existing = cli::fetch::candidates(*dir, *sdk);
        !existing.empty() && cli::fetch::noWriter(existing.front()))
    {
        return finish(verifyDownload(*sdk, existing.front(), true));
    }

    if (!o.noOpen)
    {
        ShellExecuteW(nullptr, L"open", sdk->page.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    if (inst.tooOld)
    {
        out(inst.detail);
    }
    out(L"En attente du téléchargement dans " + dir->wstring() + L" (" + sdk->patterns.front() + L")…");
    progress(0.1, L"En attente du téléchargement de " + sdk->name + L" dans " + dir->wstring());

    // Complete = not a temporary name, same non-zero size on two consecutive polls, no writer.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(o.timeoutSeconds);
    fs::path watched;
    uintmax_t lastSize = 0;
    int stablePolls = 0;
    while (std::chrono::steady_clock::now() < deadline)
    {
        Sleep(1000);
        const auto found = cli::fetch::candidates(*dir, *sdk);
        if (found.empty())
        {
            continue;
        }
        const uintmax_t size = fs::file_size(found.front(), ec);
        if (ec || size == 0 || found.front() != watched || size != lastSize)
        {
            if (found.front() != watched)
            {
                progress(0.5, L"Téléchargement détecté : " + found.front().filename().wstring());
            }
            watched = found.front();
            lastSize = ec ? 0 : size;
            stablePolls = 0;
            continue;
        }
        if (++stablePolls >= 2 && cli::fetch::noWriter(watched))
        {
            return finish(verifyDownload(*sdk, watched, false));
        }
    }
    Result r = failed("timeout", L"Aucun téléchargement de " + sdk->name + L" terminé dans " + dir->wstring() +
                                     L" : réessayez ou choisissez le fichier à la main.");
    r.extra["sdk"] = sdk->id;
    return finish(r);
}

// ---------------------------------------------------------------------------------------------
// clear-cache

int cmdClearCache(const Options& o)
{
    const bool real = !o.cacheDir.has_value();
    const fs::path dir = real ? cli::localAppDataDir() / L"Microsoft" / L"Windows" / L"Explorer" : *o.cacheDir;
    cli::CacheReport rep;
    if (const HRESULT hr = cli::clearThumbnailCache(dir, real, o.restartExplorer, rep); FAILED(hr))
    {
        return finish(fromHresult(hr, L"vidage du cache des miniatures"));
    }
    Result r;
    const auto arr = [](const std::vector<std::wstring>& v) {
        json a = json::array();
        for (const auto& s : v)
        {
            a.push_back(toUtf8(s));
        }
        return a;
    };
    r.extra["cache_dir"] = jstr(rep.cacheDir);
    r.extra["handler"] = json{{"run", rep.handlerRun},
                              {"clsid", jstrOrNull(rep.handlerClsid)},
                              {"result", hresultToString(rep.handlerResult)},
                              {"space_bytes", rep.handlerSpace}};
    r.extra["deleted"] = arr(rep.deleted);
    r.extra["locked"] = arr(rep.locked);
    r.extra["explorer_restarted"] = rep.explorerRestarted;
    r.extra["restart_explorer_needed"] = !rep.locked.empty();
    out(L"cache folder  : " + rep.cacheDir);
    if (real)
    {
        out(L"cleanup handler: " + (rep.handlerRun ? rep.handlerClsid + L" -> " + toUtf16(hresultToString(rep.handlerResult))
                                                   : std::wstring(L"not run (") + toUtf16(hresultToString(rep.handlerResult)) + L")"));
    }
    out(std::format(L"deleted       : {} file(s); still locked: {}", rep.deleted.size(), rep.locked.size()));
    if (rep.locked.empty())
    {
        r.message = L"Cache des miniatures vidé.";
    }
    else
    {
        r.message = std::format(L"Cache des miniatures vidé en partie : {} fichier(s) restent ouverts par l'Explorateur. "
                                L"Redémarrez l'Explorateur (--restart-explorer) ou fermez la session pour finir.",
                                rep.locked.size());
    }
    if (rep.explorerRestarted)
    {
        r.message += L" L'Explorateur a été redémarré.";
    }
    else if (o.restartExplorer && FAILED(rep.restartResult))
    {
        r.message += L" Le redémarrage de l'Explorateur a échoué (" + toUtf16(hresultToString(rep.restartResult)) + L").";
    }
    return finish(r);
}

// ---------------------------------------------------------------------------------------------
// convert (docs/CLI_JSON.md "convert")

int cmdConvert(const Options& o)
{
    if (!o.convertTo)
    {
        return badArguments(L"convert : --to png|jpeg est obligatoire");
    }
    if (o.positional.empty())
    {
        return badArguments(L"convert : au moins un fichier est attendu");
    }
    if (o.decoderDll && !o.decoderClsid)
    {
        return badArguments(L"--decoder-dll s'utilise avec --decoder-clsid");
    }
    const auto com = wil::CoInitializeEx(COINIT_MULTITHREADED);
    wil::com_ptr<IWICImagingFactory> factory;
    if (const HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        FAILED(hr))
    {
        return finish(fromHresult(hr, L"initialisation de WIC"));
    }
    wickit::cli::ConvertOptions co;
    co.target = *o.convertTo;
    co.outDir = o.convertOut;
    co.quality = o.quality;
    co.decoderDll = o.decoderDll.value_or(fs::path{});
    co.decoderClsid = o.decoderClsid;

    Result r;
    json results = json::array();
    size_t okCount = 0;
    const size_t total = o.positional.size();
    for (size_t i = 0; i < total; ++i)
    {
        const fs::path input = fs::absolute(o.positional[i]);
        progress(static_cast<double>(i) / static_cast<double>(total), L"Conversion de " + input.filename().wstring());
        wickit::cli::ConvertReport rep;
        const HRESULT hr = wickit::cli::convertFile(factory.get(), input, co, rep);
        json item{{"input", toUtf8(input.wstring())}, {"ok", SUCCEEDED(hr)}};
        if (SUCCEEDED(hr))
        {
            ++okCount;
            item["output"] = toUtf8(rep.output.wstring());
            item["width"] = rep.width;
            item["height"] = rep.height;
            item["icc"] = rep.iccKept;
            item["metadata"] = toUtf8(rep.metadata);
            json notes = json::array();
            for (const auto& n : rep.notes)
            {
                notes.push_back(toUtf8(n));
            }
            item["notes"] = std::move(notes);
            out(std::format(L"{} -> {}", input.wstring(), rep.output.wstring()));
        }
        else
        {
            item["output"] = nullptr;
            item["stage"] = toUtf8(rep.stage);
            item["error"] = hresultToString(hr);
            item["message"] = toUtf8(std::format(L"{} : échec ({}) à l'étape « {} »", input.filename().wstring(),
                                                 toUtf16(hresultToString(hr)), rep.stage));
            err(std::format(L"error: {}: {} ({})", input.wstring(), toUtf16(hresultToString(hr)), rep.stage));
        }
        results.push_back(std::move(item));
    }
    r.extra["converted"] = std::move(results);
    if (okCount == total)
    {
        r.message = std::format(L"{} fichier(s) converti(s).", total);
    }
    else
    {
        r.ok = false;
        r.error = "convert_failed";
        r.message = std::format(L"{} fichier(s) sur {} converti(s).", okCount, total);
    }
    return finish(r);
}

// ---------------------------------------------------------------------------------------------
// rotate (docs/CLI_JSON.md "rotate"): lossless, only the Orientation value changes (core/orientation.h)

int cmdRotate(const Options& o)
{
    if (!o.rotateOp)
    {
        return badArguments(L"rotate : --left, --right, --180, --flip-h ou --flip-v est obligatoire");
    }
    if (o.positional.empty())
    {
        return badArguments(L"rotate : au moins un fichier est attendu");
    }
    Result r;
    json results = json::array();
    size_t okCount = 0;
    for (const auto& name : o.positional)
    {
        const fs::path input = fs::absolute(name);
        orientation::Report rep;
        const HRESULT hr = orientation::rotateFile(input, *o.rotateOp, o.dryRun, rep);
        json item{{"input", toUtf8(input.wstring())}, {"ok", SUCCEEDED(hr)}};
        if (SUCCEEDED(hr))
        {
            ++okCount;
            item["orientation_before"] = rep.before;
            item["orientation_after"] = rep.after;
            item["xmp_updated"] = rep.xmpUpdated;
            item["dry_run"] = o.dryRun;
            out(std::format(L"{} : orientation {} -> {}{}", input.wstring(), rep.before, rep.after,
                            o.dryRun ? L" (simulation)" : L""));
        }
        else
        {
            const char* code = hr == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) ? "unsupported_format"
                               : hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)   ? "no_orientation_tag"
                               : hr == HRESULT_FROM_WIN32(ERROR_INVALID_DATA) ? "invalid_file"
                               : hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? "file_not_found"
                               : hr == E_ACCESSDENIED                         ? "access_denied"
                                                                              : "failed";
            item["error"] = code;
            item["detail"] = hresultToString(hr);
            err(std::format(L"error ({}): {}: {}", toUtf16(code), input.wstring(), toUtf16(hresultToString(hr))));
        }
        results.push_back(std::move(item));
    }
    r.extra["rotated"] = std::move(results);
    if (okCount == o.positional.size())
    {
        r.message = std::format(L"{} fichier(s) {}.", okCount, o.dryRun ? L"simulé(s)" : L"pivoté(s)");
    }
    else
    {
        r.ok = false;
        r.error = "rotate_failed";
        r.message = std::format(L"{} fichier(s) sur {} pivoté(s).", okCount, o.positional.size());
    }
    return finish(r);
}

// ---------------------------------------------------------------------------------------------
// props (docs/CLI_JSON.md "props"): properties as the Windows Shell property system sees them

int cmdProps(const Options& o)
{
    if (o.positional.empty())
    {
        return badArguments(L"props : au moins un fichier est attendu");
    }
    const auto com = wil::CoInitializeEx(COINIT_APARTMENTTHREADED);
    static constexpr const wchar_t* kNames[] = {
        L"System.Image.Dimensions",         L"System.Image.HorizontalSize",    L"System.Image.VerticalSize",
        L"System.Image.BitDepth",           L"System.Image.HorizontalResolution", L"System.Image.VerticalResolution",
        L"System.Photo.CameraManufacturer", L"System.Photo.CameraModel",       L"System.Photo.LensModel",
        L"System.Photo.DateTaken",          L"System.Photo.ExposureTime",      L"System.Photo.FNumber",
        L"System.Photo.ISOSpeed",           L"System.Photo.FocalLength",       L"System.Photo.Orientation",
        L"System.ItemType",                 L"System.PerceivedType",           L"System.Kind"};
    Result r;
    json results = json::array();
    size_t okCount = 0;
    for (const auto& name : o.positional)
    {
        const fs::path input = fs::absolute(name);
        json item{{"input", toUtf8(input.wstring())}};
        wil::com_ptr<IPropertyStore> store;
        const HRESULT hr = SHGetPropertyStoreFromParsingName(input.c_str(), nullptr, GPS_DEFAULT,
                                                             IID_PPV_ARGS(&store));
        if (FAILED(hr))
        {
            item["ok"] = false;
            item["error"] = hresultToString(hr);
            err(std::format(L"error: {}: {}", input.wstring(), toUtf16(hresultToString(hr))));
            results.push_back(std::move(item));
            continue;
        }
        ++okCount;
        item["ok"] = true;
        json props = json::object();
        for (const wchar_t* canonical : kNames)
        {
            PROPERTYKEY key{};
            if (FAILED(PSGetPropertyKeyFromName(canonical, &key)))
            {
                continue;
            }
            PROPVARIANT pv;
            PropVariantInit(&pv);
            json entry{{"present", false}, {"value", nullptr}, {"display", nullptr}};
            if (SUCCEEDED(store->GetValue(key, &pv)) && pv.vt != VT_EMPTY)
            {
                entry["present"] = true;
                wil::unique_cotaskmem_string text;
                if (SUCCEEDED(PropVariantToStringAlloc(pv, &text)))
                {
                    entry["value"] = toUtf8(text.get());
                }
                wil::unique_cotaskmem_string shown;
                if (SUCCEEDED(PSFormatForDisplayAlloc(key, pv, PDFF_DEFAULT, &shown)))
                {
                    entry["display"] = toUtf8(shown.get());
                }
            }
            PropVariantClear(&pv);
            if (entry["present"].get<bool>())
            {
                out(std::format(L"{}: {}", canonical, toUtf16(entry["display"].is_string() ? entry["display"].get<std::string>() : std::string())));
            }
            props[toUtf8(canonical)] = std::move(entry);
        }
        item["properties"] = std::move(props);
        results.push_back(std::move(item));
    }
    r.extra["files"] = std::move(results);
    if (okCount != o.positional.size())
    {
        r.ok = false;
        r.error = "props_failed";
        r.message = std::format(L"{} fichier(s) sur {} lus.", okCount, o.positional.size());
    }
    return finish(r);
}

} // namespace

int wmain(int argc, wchar_t** argv)
try
{
    Options o;
    for (int i = 1; i < argc; ++i)
    {
        if (std::wstring_view(argv[i]) == L"--json")
        {
            g_json = true; // so that argument errors are JSON too
        }
    }
    if (const std::wstring problem = parse(argc, argv, o); !problem.empty())
    {
        return badArguments(problem);
    }
    if (o.command == L"list")
    {
        return cmdList();
    }
    if (o.command == L"fetch")
    {
        return cmdFetch(o);
    }
    if (o.command == L"cleanup-after")
    {
        return cmdCleanupAfter(o);
    }
    if (o.command == L"convert")
    {
        return cmdConvert(o);
    }
    if (o.command == L"rotate")
    {
        return cmdRotate(o);
    }
    if (o.command == L"props")
    {
        return cmdProps(o);
    }
    if (o.command == L"clear-cache")
    {
        return cmdClearCache(o);
    }
    const Context c = makeContext(o);
    if (o.command == L"install")
    {
        return cmdInstall(o, c);
    }
    if (o.command == L"uninstall" && o.orphans)
    {
        return cmdUninstallOrphans(o, c);
    }
    if (o.command == L"uninstall")
    {
        return cmdUninstall(o, c, argc, argv);
    }
    if (o.command == L"doctor")
    {
        return cmdDoctor(c);
    }
    if (o.command == L"status")
    {
        return cmdStatus(o, c);
    }
    if (o.command == L"runtime install")
    {
        return cmdRuntimeInstall(o, c);
    }
    return badArguments(L"commande inconnue : " + o.command);
}
catch (...)
{
    const HRESULT hr = wil::ResultFromCaughtException();
    if (g_json)
    {
        return finish(fromHresult(hr, L"erreur inattendue"));
    }
    err(L"error: " + toUtf16(hresultToString(hr)));
    return kExitFailed;
}
