#include "wickit/core/installer.h"

#include <algorithm>
#include <format>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>
#include <wil/result.h>

#include "wickit/core/text.h"

namespace wickit::installer
{

using nlohmann::json;
using reg::Hive;
using reg::Value;

namespace
{

constexpr int kSchema = 1;

std::string toHex(const std::vector<std::byte>& data)
{
    static constexpr char kDigits[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(data.size() * 2);
    for (const std::byte b : data)
    {
        const auto v = std::to_integer<unsigned>(b);
        out += kDigits[v >> 4];
        out += kDigits[v & 15];
    }
    return out;
}

std::vector<std::byte> fromHex(const std::string& text)
{
    if (text.size() % 2 != 0)
    {
        throw std::invalid_argument("odd hex length");
    }
    std::vector<std::byte> out(text.size() / 2);
    for (size_t i = 0; i < out.size(); ++i)
    {
        out[i] = static_cast<std::byte>(std::stoul(text.substr(i * 2, 2), nullptr, 16));
    }
    return out;
}

json valueToJson(const Value& v)
{
    return json{{"type", v.type}, {"data", toHex(v.data)}};
}

Value valueFromJson(const json& j)
{
    Value v;
    v.type = j.at("type").get<DWORD>();
    v.data = fromHex(j.at("data").get<std::string>());
    return v;
}

Hive hiveFromJson(const json& j)
{
    Hive h{};
    if (!reg::hiveFromName(j.get<std::string>(), h))
    {
        throw std::invalid_argument("unknown hive");
    }
    return h;
}

std::string w2u(std::wstring_view s)
{
    return toUtf8(s);
}

std::wstring u2w(const json& j)
{
    return toUtf16(j.get<std::string>());
}

// "a\b\c" -> "a", "a\b", "a\b\c"
std::vector<std::wstring> keyPrefixes(std::wstring_view key)
{
    std::vector<std::wstring> out;
    size_t pos = 0;
    while (true)
    {
        const size_t next = key.find(L'\\', pos);
        out.emplace_back(key.substr(0, next));
        if (next == std::wstring_view::npos)
        {
            break;
        }
        pos = next + 1;
    }
    return out;
}

} // namespace

const ModuleState* InstallState::module(std::string_view id) const noexcept
{
    const auto it = std::ranges::find_if(modules, [&](const ModuleState& m) { return m.id == id; });
    return it == modules.end() ? nullptr : &*it;
}

HRESULT InstallState::load(const std::filesystem::path& file, InstallState& out) noexcept
try
{
    out = InstallState{};
    std::error_code ec;
    if (!std::filesystem::exists(file, ec))
    {
        return S_FALSE;
    }
    std::ifstream in(file, std::ios::binary);
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_OPEN_FAILED), !in);
    const json j = json::parse(in);
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_DATA), j.at("schema").get<int>() != kSchema);

    InstallState s;
    s.root = u2w(j.at("root"));
    for (const auto& m : j.at("modules"))
    {
        ModuleState ms;
        ms.id = m.at("id").get<std::string>();
        ms.dll = u2w(m.at("dll"));
        for (const auto& e : m.at("extensions"))
        {
            ms.extensions.push_back(u2w(e));
        }
        for (const auto& k : m.at("ownedKeys"))
        {
            ms.ownedKeys.push_back(OwnedKeyRef{hiveFromJson(k.at("hive")), u2w(k.at("key"))});
        }
        if (m.contains("ownedValues"))
        {
            for (const auto& v : m.at("ownedValues"))
            {
                ms.ownedValues.push_back(OwnedValueRef{hiveFromJson(v.at("hive")), u2w(v.at("key")), u2w(v.at("name"))});
            }
        }
        s.modules.push_back(std::move(ms));
    }
    for (const auto& b : j.at("backups"))
    {
        BackupEntry e;
        e.module = b.at("module").get<std::string>();
        e.extension = u2w(b.at("extension"));
        e.hive = hiveFromJson(b.at("hive"));
        e.key = u2w(b.at("key"));
        e.name = u2w(b.at("name"));
        if (!b.at("previous").is_null())
        {
            e.previous = valueFromJson(b.at("previous"));
        }
        e.written = valueFromJson(b.at("written"));
        s.backups.push_back(std::move(e));
    }
    for (const auto& c : j.at("createdKeys"))
    {
        s.createdKeys.push_back(CreatedKey{c.at("module").get<std::string>(), u2w(c.at("extension")),
                                           hiveFromJson(c.at("hive")), u2w(c.at("key"))});
    }
    if (j.contains("runtime") && !j.at("runtime").is_null())
    {
        const json& r = j.at("runtime");
        RuntimeState rt;
        rt.path = u2w(r.at("path"));
        rt.version = u2w(r.at("version"));
        for (const auto& f : r.at("files"))
        {
            rt.files.push_back(u2w(f));
        }
        rt.appsEntry = OwnedKeyRef{hiveFromJson(r.at("appsEntry").at("hive")), u2w(r.at("appsEntry").at("key"))};
        if (r.contains("mode"))
        {
            rt.mode = u2w(r.at("mode"));
        }
        if (r.contains("shortcut"))
        {
            rt.shortcut = u2w(r.at("shortcut"));
        }
        s.runtime = std::move(rt);
    }
    if (j.contains("icons") && !j.at("icons").is_null())
    {
        const json& i = j.at("icons");
        IconsState ic;
        ic.dir = u2w(i.at("dir"));
        for (const auto& e : i.at("extensions"))
        {
            ic.extensions.push_back(u2w(e));
        }
        for (const auto& k : i.at("ownedKeys"))
        {
            ic.ownedKeys.push_back(OwnedKeyRef{hiveFromJson(k.at("hive")), u2w(k.at("key"))});
        }
        if (i.contains("replaced"))
        {
            for (const auto& e : i.at("replaced"))
            {
                ic.replaced.push_back(u2w(e));
            }
        }
        if (i.contains("replace"))
        {
            ic.replace.all = i.at("replace").value("all", false);
            for (const auto& e : i.at("replace").value("extensions", json::array()))
            {
                ic.replace.extensions.push_back(u2w(e));
            }
        }
        if (i.contains("excluded"))
        {
            for (const auto& e : i.at("excluded"))
            {
                ic.replace.exclude.push_back(u2w(e));
            }
        }
        s.icons = std::move(ic);
    }
    if (j.contains("menu") && !j.at("menu").is_null())
    {
        const json& i = j.at("menu");
        MenuState ms;
        ms.exe = u2w(i.at("exe"));
        for (const auto& e : i.at("extensions"))
        {
            ms.extensions.push_back(u2w(e));
        }
        for (const auto& k : i.at("ownedKeys"))
        {
            ms.ownedKeys.push_back(OwnedKeyRef{hiveFromJson(k.at("hive")), u2w(k.at("key"))});
        }
        s.menu = std::move(ms);
    }
    if (j.contains("openWith") && !j.at("openWith").is_null())
    {
        const json& i = j.at("openWith");
        OpenWithState ow;
        ow.exe = u2w(i.at("exe"));
        for (const auto& e : i.at("extensions"))
        {
            ow.extensions.push_back(u2w(e));
        }
        for (const auto& k : i.at("ownedKeys"))
        {
            ow.ownedKeys.push_back(OwnedKeyRef{hiveFromJson(k.at("hive")), u2w(k.at("key"))});
        }
        s.openWith = std::move(ow);
    }
    s.openWithOff = j.value("openWithOff", false);
    out = std::move(s);
    return S_OK;
}
catch (const json::exception&)
{
    return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
}
catch (const std::invalid_argument&)
{
    return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
}
CATCH_RETURN()

HRESULT InstallState::save(const std::filesystem::path& file) const noexcept
try
{
    json j;
    j["schema"] = kSchema;
    j["root"] = w2u(root);
    j["modules"] = json::array();
    for (const auto& m : modules)
    {
        json jm{{"id", m.id}, {"dll", w2u(m.dll)}, {"extensions", json::array()}, {"ownedKeys", json::array()}};
        for (const auto& e : m.extensions)
        {
            jm["extensions"].push_back(w2u(e));
        }
        for (const auto& k : m.ownedKeys)
        {
            jm["ownedKeys"].push_back(json{{"hive", reg::hiveName(k.hive)}, {"key", w2u(k.key)}});
        }
        jm["ownedValues"] = json::array();
        for (const auto& v : m.ownedValues)
        {
            jm["ownedValues"].push_back(
                json{{"hive", reg::hiveName(v.hive)}, {"key", w2u(v.key)}, {"name", w2u(v.name)}});
        }
        j["modules"].push_back(std::move(jm));
    }
    j["backups"] = json::array();
    for (const auto& b : backups)
    {
        j["backups"].push_back(json{{"module", b.module},
                                    {"extension", w2u(b.extension)},
                                    {"hive", reg::hiveName(b.hive)},
                                    {"key", w2u(b.key)},
                                    {"name", w2u(b.name)},
                                    {"previous", b.previous ? valueToJson(*b.previous) : json(nullptr)},
                                    {"written", valueToJson(b.written)}});
    }
    j["createdKeys"] = json::array();
    for (const auto& c : createdKeys)
    {
        j["createdKeys"].push_back(json{{"module", c.module},
                                        {"extension", w2u(c.extension)},
                                        {"hive", reg::hiveName(c.hive)},
                                        {"key", w2u(c.key)}});
    }

    if (runtime)
    {
        json r{{"path", w2u(runtime->path)},
               {"version", w2u(runtime->version)},
               {"files", json::array()},
               {"appsEntry", json{{"hive", reg::hiveName(runtime->appsEntry.hive)}, {"key", w2u(runtime->appsEntry.key)}}},
               {"mode", w2u(runtime->mode)}};
        if (!runtime->shortcut.empty())
        {
            r["shortcut"] = w2u(runtime->shortcut);
        }
        for (const auto& f : runtime->files)
        {
            r["files"].push_back(w2u(f));
        }
        j["runtime"] = std::move(r);
    }

    if (icons)
    {
        json i{{"dir", w2u(icons->dir)}, {"extensions", json::array()}, {"ownedKeys", json::array()}};
        for (const auto& e : icons->extensions)
        {
            i["extensions"].push_back(w2u(e));
        }
        for (const auto& k : icons->ownedKeys)
        {
            i["ownedKeys"].push_back(json{{"hive", reg::hiveName(k.hive)}, {"key", w2u(k.key)}});
        }
        i["replaced"] = json::array();
        for (const auto& e : icons->replaced)
        {
            i["replaced"].push_back(w2u(e));
        }
        i["replace"] = json{{"all", icons->replace.all}, {"extensions", json::array()}};
        for (const auto& e : icons->replace.extensions)
        {
            i["replace"]["extensions"].push_back(w2u(e));
        }
        i["excluded"] = json::array();
        for (const auto& e : icons->replace.exclude)
        {
            i["excluded"].push_back(w2u(e));
        }
        j["icons"] = std::move(i);
    }

    if (menu)
    {
        json i{{"exe", w2u(menu->exe)}, {"extensions", json::array()}, {"ownedKeys", json::array()}};
        for (const auto& e : menu->extensions)
        {
            i["extensions"].push_back(w2u(e));
        }
        for (const auto& k : menu->ownedKeys)
        {
            i["ownedKeys"].push_back(json{{"hive", reg::hiveName(k.hive)}, {"key", w2u(k.key)}});
        }
        j["menu"] = std::move(i);
    }

    if (openWith)
    {
        json i{{"exe", w2u(openWith->exe)}, {"extensions", json::array()}, {"ownedKeys", json::array()}};
        for (const auto& e : openWith->extensions)
        {
            i["extensions"].push_back(w2u(e));
        }
        for (const auto& k : openWith->ownedKeys)
        {
            i["ownedKeys"].push_back(json{{"hive", reg::hiveName(k.hive)}, {"key", w2u(k.key)}});
        }
        j["openWith"] = std::move(i);
    }
    if (openWithOff)
    {
        j["openWithOff"] = true;
    }

    if (file.has_parent_path())
    {
        std::filesystem::create_directories(file.parent_path());
    }
    std::filesystem::path tmp = file;
    tmp += L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_OPEN_FAILED), !out);
        out << j.dump(2) << '\n';
        out.flush();
        RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT), !out);
    }
    RETURN_IF_WIN32_BOOL_FALSE(
        MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::open() noexcept
try
{
    RETURN_IF_FAILED(InstallState::load(m_file, m_state));
    if (m_state.root.empty())
    {
        m_state.root = m_root.id();
    }
    // A state belongs to one root: never apply a test state to the machine, or the reverse.
    RETURN_HR_IF(E_INVALIDARG, m_state.root != m_root.id());
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::writeValue(const registration::ValueWrite& v) noexcept
{
    if (v.value.type == REG_NONE)
    {
        return reg::createKey(m_root, v.hive, v.key);
    }
    return reg::writeValue(m_root, v.hive, v.key, v.name, v.value);
}

HRESULT Installer::apply(const registration::ModulePlan& plan) noexcept
try
{
    auto it = std::ranges::find_if(m_state.modules, [&](const ModuleState& m) { return m.id == plan.module; });
    if (it != m_state.modules.end())
    {
        // Extensions no longer wanted.
        const std::vector<std::wstring> installed = it->extensions;
        for (const auto& e : installed)
        {
            const bool kept = std::ranges::any_of(plan.extensions, [&](const auto& p) { return p.extension == e; });
            if (!kept)
            {
                RETURN_IF_FAILED(restoreExtension(plan.module, e));
            }
        }
        it = std::ranges::find_if(m_state.modules, [&](const ModuleState& m) { return m.id == plan.module; });
        RETURN_IF_FAILED(deleteOwnedKeys(*it));
    }
    else
    {
        m_state.modules.push_back(ModuleState{plan.module, {}, {}, {}});
        it = std::prev(m_state.modules.end());
    }

    // Track owned keys and values (and the parents we create for them) before writing anything.
    it->dll = plan.dllPath;
    it->ownedKeys.clear();
    it->ownedValues.clear();
    std::vector<OwnedKeyRef> parents; // ancestors of owned keys, and the keys of owned values
    for (const auto& k : plan.ownedKeys)
    {
        it->ownedKeys.push_back(OwnedKeyRef{k.hive, k.key});
        const auto prefixes = keyPrefixes(k.key);
        for (size_t i = 0; i + 1 < prefixes.size(); ++i)
        {
            parents.push_back(OwnedKeyRef{k.hive, prefixes[i]});
        }
    }
    for (const auto& v : plan.ownedValues)
    {
        it->ownedValues.push_back(OwnedValueRef{v.hive, v.key, v.name});
        for (const auto& prefix : keyPrefixes(v.key))
        {
            parents.push_back(OwnedKeyRef{v.hive, prefix});
        }
    }
    for (const auto& p : parents)
    {
        bool exists = false;
        RETURN_IF_FAILED(reg::keyExists(m_root, p.hive, p.key, exists));
        const bool known = std::ranges::any_of(m_state.createdKeys, [&](const CreatedKey& c) {
            return c.hive == p.hive && c.key == p.key;
        });
        if (!exists && !known)
        {
            m_state.createdKeys.push_back(CreatedKey{plan.module, L"", p.hive, p.key});
        }
    }
    RETURN_IF_FAILED(m_state.save(m_file));
    for (const auto& k : plan.ownedKeys)
    {
        RETURN_IF_FAILED(reg::createKey(m_root, k.hive, k.key));
        for (const auto& v : k.values)
        {
            RETURN_IF_FAILED(writeValue(v));
        }
    }
    for (const auto& v : plan.ownedValues)
    {
        RETURN_IF_FAILED(reg::createKey(m_root, v.hive, v.key));
        RETURN_IF_FAILED(writeValue(v));
    }

    for (const auto& ext : plan.extensions)
    {
        auto& mod = *std::ranges::find_if(m_state.modules, [&](const ModuleState& m) { return m.id == plan.module; });
        if (std::ranges::find(mod.extensions, ext.extension) != mod.extensions.end())
        {
            continue; // already installed
        }
        RETURN_IF_FAILED(writeExtension(plan.module, ext));
    }
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::writeExtension(std::string_view module, const registration::ExtensionPlan& ext) noexcept
try
{
    // Save the previous state of every value (and which keys we create) before writing.
    for (const auto& v : ext.values)
    {
        for (const auto& prefix : keyPrefixes(v.key))
        {
            bool exists = false;
            RETURN_IF_FAILED(reg::keyExists(m_root, v.hive, prefix, exists));
            const bool known = std::ranges::any_of(m_state.createdKeys, [&](const CreatedKey& c) {
                return c.hive == v.hive && c.key == prefix;
            });
            if (!exists && !known)
            {
                m_state.createdKeys.push_back(CreatedKey{std::string(module), ext.extension, v.hive, prefix});
            }
        }
        if (module == kIconReplaceOwner &&
            std::ranges::any_of(m_state.backups, [&](const BackupEntry& o) {
                return o.hive == v.hive && o.key == v.key && o.name == v.name && o.written == v.value;
            }))
        {
            continue; // the same ProgID already replaced for another extension: its backup holds the original
        }
        BackupEntry b;
        b.module = std::string(module);
        b.extension = ext.extension;
        b.hive = v.hive;
        b.key = v.key;
        b.name = v.name;
        RETURN_IF_FAILED(reg::readValue(m_root, v.hive, v.key, v.name, b.previous));
        b.written = v.value;
        m_state.backups.push_back(std::move(b));
    }
    if (module == kIconsOwner || module == kIconReplaceOwner)
    {
        RETURN_HR_IF(E_UNEXPECTED, !m_state.icons);
        (module == kIconsOwner ? m_state.icons->extensions : m_state.icons->replaced).push_back(ext.extension);
    }
    else if (module == kOpenWithOwner)
    {
        RETURN_HR_IF(E_UNEXPECTED, !m_state.openWith);
        m_state.openWith->extensions.push_back(ext.extension);
    }
    else
    {
        auto& mod = *std::ranges::find_if(m_state.modules, [&](const ModuleState& m) { return m.id == module; });
        mod.extensions.push_back(ext.extension);
    }
    RETURN_IF_FAILED(m_state.save(m_file));

    for (const auto& v : ext.values)
    {
        RETURN_IF_FAILED(writeValue(v));
    }
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::restoreExtension(std::string_view module, std::wstring_view extension) noexcept
try
{
    const auto matches = [&](const auto& e) { return e.module == module && e.extension == extension; };

    for (auto b = m_state.backups.rbegin(); b != m_state.backups.rend(); ++b)
    {
        if (!matches(*b))
        {
            continue;
        }
        std::optional<Value> current;
        RETURN_IF_FAILED(reg::readValue(m_root, b->hive, b->key, b->name, current));
        const std::wstring where = m_root.describe(b->hive, b->key) + L" [" + (b->name.empty() ? L"(default)" : b->name) + L"]";
        if (current && *current == b->written)
        {
            if (b->previous)
            {
                RETURN_IF_FAILED(reg::writeValue(m_root, b->hive, b->key, b->name, *b->previous));
            }
            else
            {
                RETURN_IF_FAILED(reg::deleteValue(m_root, b->hive, b->key, b->name));
            }
        }
        else
        {
            m_warnings.push_back(Issue{where + L": changed by another program since installation, left as is (" +
                                           (current ? current->describe() : std::wstring(L"absent")) + L")",
                                       "value_changed", Severity::Warning, std::wstring(extension),
                                       where + L" : modifiée par un autre programme depuis l'installation, laissée telle quelle"});
        }
    }
    std::erase_if(m_state.backups, matches);
    RETURN_IF_FAILED(pruneCreatedKeys(matches));
    for (auto& m : m_state.modules)
    {
        if (m.id == module)
        {
            std::erase(m.extensions, std::wstring(extension));
        }
    }
    if (m_state.icons && module == kIconsOwner)
    {
        std::erase(m_state.icons->extensions, std::wstring(extension));
    }
    if (m_state.icons && module == kIconReplaceOwner)
    {
        std::erase(m_state.icons->replaced, std::wstring(extension));
    }
    if (m_state.openWith && module == kOpenWithOwner)
    {
        std::erase(m_state.openWith->extensions, std::wstring(extension));
    }
    RETURN_IF_FAILED(m_state.save(m_file));
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::deleteOwnedKeys(const ModuleState& module) noexcept
{
    for (const auto& k : module.ownedKeys)
    {
        RETURN_IF_FAILED(reg::deleteTree(m_root, k.hive, k.key));
    }
    for (const auto& v : module.ownedValues)
    {
        RETURN_IF_FAILED(reg::deleteValue(m_root, v.hive, v.key, v.name));
    }
    return S_OK;
}

HRESULT Installer::pruneCreatedKeys(const std::function<bool(const CreatedKey&)>& pred) noexcept
try
{
    const auto selected = [&](const CreatedKey& c) { return pred(c) || (c.module.empty() && c.extension.empty()); };
    std::vector<size_t> order;
    for (size_t i = 0; i < m_state.createdKeys.size(); ++i)
    {
        if (selected(m_state.createdKeys[i]))
        {
            order.push_back(i);
        }
    }
    const auto depth = [&](size_t i) { return std::ranges::count(m_state.createdKeys[i].key, L'\\'); };
    std::ranges::stable_sort(order, [&](size_t a, size_t b) { return depth(a) > depth(b); });
    std::vector<bool> erase(m_state.createdKeys.size(), false);
    for (const size_t i : order)
    {
        auto& c = m_state.createdKeys[i];
        const HRESULT hr = reg::deleteKeyIfEmpty(m_root, c.hive, c.key);
        RETURN_IF_FAILED(hr);
        if (hr == S_FALSE)
        {
            c.module.clear();
            c.extension.clear();
        }
        else
        {
            erase[i] = true;
        }
    }
    size_t i = 0;
    std::erase_if(m_state.createdKeys, [&](const CreatedKey&) { return erase[i++]; });
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::remove(std::string_view module) noexcept
try
{
    const ModuleState* m = m_state.module(module);
    if (m == nullptr)
    {
        return S_FALSE;
    }
    const std::vector<std::wstring> extensions = m->extensions;
    for (const auto& e : extensions)
    {
        RETURN_IF_FAILED(restoreExtension(module, e));
    }
    RETURN_IF_FAILED(deleteOwnedKeys(*m_state.module(module)));
    // Parents created for the owned keys.
    RETURN_IF_FAILED(pruneCreatedKeys([&](const CreatedKey& c) { return c.module == module; }));
    std::erase_if(m_state.modules, [&](const ModuleState& s) { return s.id == module; });
    RETURN_IF_FAILED(m_state.save(m_file));
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::applyIcons(const registration::ModulePlan& plan, std::span<const registration::ExtensionPlan> replacements,
                              const IconReplaceRequest& request) noexcept
try
{
    if (plan.extensions.empty() && replacements.empty())
    {
        return removeIcons();
    }
    if (!m_state.icons)
    {
        m_state.icons = IconsState{};
    }
    // Replaced icons that are no longer wanted (or whose module is gone) come back first.
    const std::vector<std::wstring> replacedBefore = m_state.icons->replaced;
    for (const auto& e : replacedBefore)
    {
        if (!std::ranges::any_of(replacements, [&](const auto& p) { return p.extension == e; }))
        {
            RETURN_IF_FAILED(restoreExtension(kIconReplaceOwner, e));
        }
    }
    m_state.icons->replace = request;
    // Extensions that lose their icon.
    const std::vector<std::wstring> installed = m_state.icons->extensions;
    for (const auto& e : installed)
    {
        if (!std::ranges::any_of(plan.extensions, [&](const auto& p) { return p.extension == e; }))
        {
            RETURN_IF_FAILED(restoreExtension(kIconsOwner, e));
        }
    }
    for (const auto& k : m_state.icons->ownedKeys)
    {
        RETURN_IF_FAILED(reg::deleteTree(m_root, k.hive, k.key));
    }
    m_state.icons->dir = plan.dllPath;
    m_state.icons->ownedKeys.clear();
    for (const auto& k : plan.ownedKeys)
    {
        m_state.icons->ownedKeys.push_back(OwnedKeyRef{k.hive, k.key});
    }
    RETURN_IF_FAILED(m_state.save(m_file));
    for (const auto& k : plan.ownedKeys)
    {
        RETURN_IF_FAILED(reg::createKey(m_root, k.hive, k.key));
        for (const auto& v : k.values)
        {
            RETURN_IF_FAILED(writeValue(v));
        }
    }
    for (const auto& ext : plan.extensions)
    {
        const auto& have = m_state.icons->extensions;
        if (std::ranges::find(have, ext.extension) == have.end())
        {
            RETURN_IF_FAILED(writeExtension(kIconsOwner, ext));
        }
    }
    for (const auto& ext : replacements)
    {
        const auto& have = m_state.icons->replaced;
        if (std::ranges::find(have, ext.extension) == have.end())
        {
            RETURN_IF_FAILED(writeExtension(kIconReplaceOwner, ext));
        }
    }
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::removeIcons() noexcept
try
{
    if (!m_state.icons)
    {
        return S_FALSE;
    }
    const std::vector<std::wstring> replaced = m_state.icons->replaced;
    for (const auto& e : replaced)
    {
        RETURN_IF_FAILED(restoreExtension(kIconReplaceOwner, e));
    }
    const std::vector<std::wstring> extensions = m_state.icons->extensions;
    for (const auto& e : extensions)
    {
        RETURN_IF_FAILED(restoreExtension(kIconsOwner, e));
    }
    for (const auto& k : m_state.icons->ownedKeys)
    {
        RETURN_IF_FAILED(reg::deleteTree(m_root, k.hive, k.key));
    }
    RETURN_IF_FAILED(pruneCreatedKeys([](const CreatedKey& c) { return c.module == kIconsOwner; }));
    m_state.icons.reset();
    RETURN_IF_FAILED(m_state.save(m_file));
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::applyMenu(const registration::ModulePlan& plan) noexcept
try
{
    if (plan.extensions.empty())
    {
        return removeMenu();
    }
    if (!m_state.menu)
    {
        m_state.menu = MenuState{};
    }
    // Verbs of extensions that lose them, and the previous ones (rewritten below).
    for (const auto& k : m_state.menu->ownedKeys)
    {
        RETURN_IF_FAILED(reg::deleteTree(m_root, k.hive, k.key));
    }
    // Parents of the deleted verbs go too when empty; those still needed are recorded again just below.
    RETURN_IF_FAILED(pruneCreatedKeys([](const CreatedKey& c) { return c.module == kMenuOwner; }));
    // The parents we create (SystemFileAssociations\<ext>\shell...) are recorded before anything is written.
    for (const auto& k : plan.ownedKeys)
    {
        const auto prefixes = keyPrefixes(k.key);
        for (size_t i = 0; i + 1 < prefixes.size(); ++i)
        {
            bool exists = false;
            RETURN_IF_FAILED(reg::keyExists(m_root, k.hive, prefixes[i], exists));
            const bool known = std::ranges::any_of(m_state.createdKeys, [&](const CreatedKey& c) {
                return c.hive == k.hive && c.key == prefixes[i];
            });
            if (!exists && !known)
            {
                m_state.createdKeys.push_back(CreatedKey{std::string(kMenuOwner), L"", k.hive, prefixes[i]});
            }
        }
    }
    m_state.menu->exe = plan.dllPath;
    m_state.menu->extensions.clear();
    m_state.menu->ownedKeys.clear();
    for (const auto& e : plan.extensions)
    {
        m_state.menu->extensions.push_back(e.extension);
    }
    for (const auto& k : plan.ownedKeys)
    {
        m_state.menu->ownedKeys.push_back(OwnedKeyRef{k.hive, k.key});
    }
    RETURN_IF_FAILED(m_state.save(m_file));
    for (const auto& k : plan.ownedKeys)
    {
        RETURN_IF_FAILED(reg::createKey(m_root, k.hive, k.key));
        for (const auto& v : k.values)
        {
            RETURN_IF_FAILED(writeValue(v));
        }
    }
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::removeMenu() noexcept
try
{
    if (!m_state.menu)
    {
        return S_FALSE;
    }
    for (const auto& k : m_state.menu->ownedKeys)
    {
        RETURN_IF_FAILED(reg::deleteTree(m_root, k.hive, k.key));
    }
    RETURN_IF_FAILED(pruneCreatedKeys([](const CreatedKey& c) { return c.module == kMenuOwner; }));
    m_state.menu.reset();
    RETURN_IF_FAILED(m_state.save(m_file));
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::applyOpenWith(const registration::ModulePlan& plan) noexcept
try
{
    if (plan.extensions.empty())
    {
        return removeOpenWith();
    }
    if (!m_state.openWith)
    {
        m_state.openWith = OpenWithState{};
    }
    // Extensions that lose the entry.
    const std::vector<std::wstring> installed = m_state.openWith->extensions;
    for (const auto& e : installed)
    {
        if (!std::ranges::any_of(plan.extensions, [&](const auto& p) { return p.extension == e; }))
        {
            RETURN_IF_FAILED(restoreExtension(kOpenWithOwner, e));
        }
    }
    for (const auto& k : m_state.openWith->ownedKeys)
    {
        RETURN_IF_FAILED(reg::deleteTree(m_root, k.hive, k.key));
    }
    m_state.openWith->exe = plan.dllPath;
    m_state.openWith->ownedKeys.clear();
    for (const auto& k : plan.ownedKeys)
    {
        m_state.openWith->ownedKeys.push_back(OwnedKeyRef{k.hive, k.key});
    }
    RETURN_IF_FAILED(m_state.save(m_file));
    for (const auto& k : plan.ownedKeys)
    {
        RETURN_IF_FAILED(reg::createKey(m_root, k.hive, k.key));
        for (const auto& v : k.values)
        {
            RETURN_IF_FAILED(writeValue(v));
        }
    }
    for (const auto& ext : plan.extensions)
    {
        const auto& have = m_state.openWith->extensions;
        if (std::ranges::find(have, ext.extension) == have.end())
        {
            RETURN_IF_FAILED(writeExtension(kOpenWithOwner, ext));
        }
    }
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::removeOpenWith() noexcept
try
{
    if (!m_state.openWith)
    {
        return S_FALSE;
    }
    const std::vector<std::wstring> extensions = m_state.openWith->extensions;
    for (const auto& e : extensions)
    {
        RETURN_IF_FAILED(restoreExtension(kOpenWithOwner, e));
    }
    for (const auto& k : m_state.openWith->ownedKeys)
    {
        RETURN_IF_FAILED(reg::deleteTree(m_root, k.hive, k.key));
    }
    RETURN_IF_FAILED(pruneCreatedKeys([](const CreatedKey& c) { return c.module == kOpenWithOwner; }));
    m_state.openWith.reset();
    RETURN_IF_FAILED(m_state.save(m_file));
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::setOpenWithOff(bool off) noexcept
try
{
    if (m_state.openWithOff == off)
    {
        return S_OK;
    }
    m_state.openWithOff = off;
    return m_state.save(m_file);
}
CATCH_RETURN()

HRESULT Installer::applyRuntime(const RuntimeState& runtime, const std::vector<registration::ValueWrite>& entryValues) noexcept
try
{
    // A previous entry (other key name, older version) is deleted first.
    if (m_state.runtime)
    {
        RETURN_IF_FAILED(reg::deleteTree(m_root, m_state.runtime->appsEntry.hive, m_state.runtime->appsEntry.key));
    }
    const std::string owner(kRuntimeOwner);
    const auto prefixes = keyPrefixes(runtime.appsEntry.key);
    for (size_t i = 0; i + 1 < prefixes.size(); ++i)
    {
        bool exists = false;
        RETURN_IF_FAILED(reg::keyExists(m_root, runtime.appsEntry.hive, prefixes[i], exists));
        const bool known = std::ranges::any_of(m_state.createdKeys, [&](const CreatedKey& c) {
            return c.hive == runtime.appsEntry.hive && c.key == prefixes[i];
        });
        if (!exists && !known)
        {
            m_state.createdKeys.push_back(CreatedKey{owner, L"", runtime.appsEntry.hive, prefixes[i]});
        }
    }
    m_state.runtime = runtime;
    RETURN_IF_FAILED(m_state.save(m_file));
    RETURN_IF_FAILED(reg::deleteTree(m_root, runtime.appsEntry.hive, runtime.appsEntry.key));
    RETURN_IF_FAILED(reg::createKey(m_root, runtime.appsEntry.hive, runtime.appsEntry.key));
    for (const auto& v : entryValues)
    {
        RETURN_IF_FAILED(writeValue(v));
    }
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::removeRuntime() noexcept
try
{
    if (!m_state.runtime)
    {
        return S_FALSE;
    }
    RETURN_IF_FAILED(reg::deleteTree(m_root, m_state.runtime->appsEntry.hive, m_state.runtime->appsEntry.key));
    RETURN_IF_FAILED(pruneCreatedKeys([](const CreatedKey& c) { return c.module == kRuntimeOwner; }));
    m_state.runtime.reset();
    RETURN_IF_FAILED(m_state.save(m_file));
    return S_OK;
}
CATCH_RETURN()

HRESULT Installer::check(std::vector<Issue>& issues) const noexcept
try
{
    for (const auto& m : m_state.modules)
    {
        std::error_code ec;
        if (!std::filesystem::exists(m.dll, ec))
        {
            issues.push_back(Issue{std::format(L"module {}: DLL missing: {}", toUtf16(m.id), m.dll), "dll_missing",
                                   Severity::Error, L"",
                                   std::format(L"module {} : DLL introuvable : {}", toUtf16(m.id), m.dll)});
        }
        for (const auto& k : m.ownedKeys)
        {
            bool exists = false;
            RETURN_IF_FAILED(reg::keyExists(m_root, k.hive, k.key, exists));
            if (!exists)
            {
                issues.push_back(Issue{L"key missing: " + m_root.describe(k.hive, k.key), "key_missing", Severity::Error,
                                       L"", L"clé absente : " + m_root.describe(k.hive, k.key)});
                continue;
            }
            std::optional<Value> server;
            RETURN_IF_FAILED(reg::readValue(m_root, k.hive, k.key + L"\\InprocServer32", L"", server));
            if (k.key.find(L"\\Instance\\") == std::wstring::npos && (!server || *server != Value::sz(m.dll)))
            {
                issues.push_back(Issue{L"InprocServer32 does not point to " + m.dll + L": " +
                                           m_root.describe(k.hive, k.key),
                                       "inproc_server_mismatch", Severity::Error, L"",
                                       L"InprocServer32 ne désigne pas " + m.dll + L" : " + m_root.describe(k.hive, k.key)});
            }
        }
    }
    for (const auto& m : m_state.modules)
    {
        for (const auto& v : m.ownedValues)
        {
            std::optional<Value> current;
            RETURN_IF_FAILED(reg::readValue(m_root, v.hive, v.key, v.name, current));
            if (!current)
            {
                issues.push_back(Issue{L"value missing: " + m_root.describe(v.hive, v.key) + L" [" + v.name + L"]"});
            }
        }
    }
    if (m_state.icons)
    {
        for (const auto& k : m_state.icons->ownedKeys)
        {
            bool exists = false;
            RETURN_IF_FAILED(reg::keyExists(m_root, k.hive, k.key, exists));
            if (!exists)
            {
                issues.push_back(Issue{L"key missing: " + m_root.describe(k.hive, k.key), "key_missing", Severity::Error,
                                       L"", L"clé absente : " + m_root.describe(k.hive, k.key)});
            }
        }
    }
    if (m_state.menu)
    {
        for (const auto& k : m_state.menu->ownedKeys)
        {
            bool exists = false;
            RETURN_IF_FAILED(reg::keyExists(m_root, k.hive, k.key, exists));
            if (!exists)
            {
                issues.push_back(Issue{L"key missing: " + m_root.describe(k.hive, k.key), "key_missing", Severity::Error,
                                       L"", L"clé absente : " + m_root.describe(k.hive, k.key)});
            }
        }
    }
    if (m_state.openWith)
    {
        for (const auto& k : m_state.openWith->ownedKeys)
        {
            bool exists = false;
            RETURN_IF_FAILED(reg::keyExists(m_root, k.hive, k.key, exists));
            if (!exists)
            {
                issues.push_back(Issue{L"key missing: " + m_root.describe(k.hive, k.key), "key_missing", Severity::Error,
                                       L"", L"clé absente : " + m_root.describe(k.hive, k.key)});
            }
        }
    }
    for (const auto& b : m_state.backups)
    {
        std::optional<Value> current;
        RETURN_IF_FAILED(reg::readValue(m_root, b.hive, b.key, b.name, current));
        if (!current || *current != b.written)
        {
            const std::wstring where =
                m_root.describe(b.hive, b.key) + L" [" + (b.name.empty() ? L"(default)" : b.name) + L"]";
            issues.push_back(Issue{where + L": changed by another program (" +
                                       (current ? current->describe() : std::wstring(L"absent")) + L", expected " +
                                       b.written.describe() + L")",
                                   "value_changed", Severity::Warning, b.extension,
                                   where + L" : modifiée par un autre programme (" +
                                       (current ? current->describe() : std::wstring(L"absente")) + L", attendu " +
                                       b.written.describe() + L")"});
        }
    }
    if (m_state.runtime)
    {
        const RuntimeState& rt = *m_state.runtime;
        for (const auto& f : rt.files)
        {
            std::error_code ec;
            const std::filesystem::path p = std::filesystem::path(rt.path) / f;
            if (!std::filesystem::exists(p, ec))
            {
                issues.push_back(Issue{L"runtime file missing: " + p.wstring(), "runtime_file_missing", Severity::Error,
                                       L"", L"fichier du runtime absent : " + p.wstring()});
            }
        }
        bool exists = false;
        RETURN_IF_FAILED(reg::keyExists(m_root, rt.appsEntry.hive, rt.appsEntry.key, exists));
        if (!exists)
        {
            issues.push_back(Issue{L"Settings > Apps entry missing: " + m_root.describe(rt.appsEntry.hive, rt.appsEntry.key),
                                   "apps_entry_missing", Severity::Error, L"",
                                   L"entrée absente de Paramètres › Applications : " +
                                       m_root.describe(rt.appsEntry.hive, rt.appsEntry.key)});
        }
    }
    return S_OK;
}
CATCH_RETURN()

} // namespace wickit::installer
