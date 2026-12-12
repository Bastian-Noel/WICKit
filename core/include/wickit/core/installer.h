// Applies registration plans to the registry and undoes them, keeping in install.json what is
// needed to restore the machine exactly:
//  - owned keys are deleted on uninstall;
//  - before an extension value is written, its previous state (absent, or type + data) is saved;
//    on uninstall it is restored only if the value still holds what we wrote (a value changed by
//    another program since is left alone and reported);
//  - keys created for extension values are deleted on uninstall when they are empty.
// install.json is saved before each registry write, so an interrupted install can be undone.
#pragma once

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "wickit/core/registration.h"
#include "wickit/core/registry.h"

namespace wickit::installer
{

struct BackupEntry
{
    std::string module;
    std::wstring extension;
    reg::Hive hive = reg::Hive::Classes;
    std::wstring key;
    std::wstring name;
    std::optional<reg::Value> previous; // empty: the value did not exist
    reg::Value written;
};

struct CreatedKey
{
    std::string module; // empty with an empty extension: orphan, deleted once empty
    std::wstring extension;
    reg::Hive hive = reg::Hive::Classes;
    std::wstring key;
};

struct OwnedKeyRef
{
    reg::Hive hive = reg::Hive::Classes;
    std::wstring key;
};

struct OwnedValueRef
{
    reg::Hive hive = reg::Hive::Software;
    std::wstring key;
    std::wstring name;
};

struct ModuleState
{
    std::string id;
    std::wstring dll;
    std::vector<std::wstring> extensions;
    std::vector<OwnedKeyRef> ownedKeys;
    std::vector<OwnedValueRef> ownedValues; // absent from install.json files written before them
};

// Runtime copied to its own folder (CLAUDE.md §10.3: C:\Program Files\WICKit) and its entry in
// Settings > Apps (an owned key under the Software hive).
struct RuntimeState
{
    std::wstring path;               // runtime folder (holds install.json)
    std::wstring version;            // product version of the copied package
    std::vector<std::wstring> files; // copied files, relative to `path` (L"tools\\wickit.exe")
    OwnedKeyRef appsEntry;           // Microsoft\Windows\CurrentVersion\Uninstall\WICKit
    // docs/INSTALLER.md §10.1: "portable" (the app stays where it is) or "installer" (the app is copied as
    // <path>\WICKit.exe, listed in `files`, with a Start menu shortcut). Absent in older install.json:
    // "portable".
    std::wstring mode = L"portable";
    std::wstring shortcut; // full path of the Start menu shortcut, empty in portable mode
};

// Owner recorded for the keys created for the runtime's Apps entry.
inline constexpr std::string_view kRuntimeOwner = "@runtime";

// Owner recorded in the backups and created keys of the icon pack (docs/WINDOWS_INTEGRATION.md §6.4).
inline constexpr std::string_view kIconsOwner = "@icons";
// Owner of the backups of icons we put in place of an icon a program already provides
// (install --icons --replace-icons): the DefaultIcon value of that program's ProgID, saved and restored like any
// extension value.
inline constexpr std::string_view kIconReplaceOwner = "@icons-replace";

// What the user asked to replace: every extension, or this list. Empty and not `all`: nothing (the default).
struct IconReplaceRequest
{
    bool all = false;
    std::vector<std::wstring> extensions;
    // Extensions the user left out of the icon pack (install --icons-exclude): no icon is registered for them.
    std::vector<std::wstring> exclude;
    [[nodiscard]] bool wants(std::wstring_view ext) const noexcept
    {
        return all || std::ranges::find(extensions, ext) != extensions.end();
    }
};

// Owner recorded for the keys created for the Explorer context menu (docs/WINDOWS_INTEGRATION.md §6.5).
inline constexpr std::string_view kMenuOwner = "@menu";

// Context menu "Convert to PNG / JPEG": verbs are owned keys, deleted as a whole.
struct MenuState
{
    std::wstring exe;                     // the converter the verbs run
    std::vector<std::wstring> extensions; // extensions that got the verbs
    std::vector<OwnedKeyRef> ownedKeys;   // ...\shell\WICKit.ConvertPng / ...ConvertJpeg
};

// Owner recorded for the "Open with" entry (docs/WINDOWS_INTEGRATION.md §6.7).
inline constexpr std::string_view kOpenWithOwner = "@openwith";

// "Open with" entry: one ProgID (an owned key) plus one OpenWithProgids value per extension (saved in `backups`
// under kOpenWithOwner). Absent when not registered.
struct OpenWithState
{
    std::wstring exe;                     // the installed WICKit.exe the ProgID runs
    std::vector<std::wstring> extensions; // extensions that got the value
    std::vector<OwnedKeyRef> ownedKeys;   // WICKit.Image
};

// Icon pack: one ProgID (an owned key) per extension, plus the extension values written for it (saved
// in `backups` under kIconsOwner). Absent when the pack is not registered.
struct IconsState
{
    std::wstring dir;                      // folder of the .ico files the ProgIDs point to
    std::vector<std::wstring> extensions;  // extensions that got an icon
    std::vector<OwnedKeyRef> ownedKeys;    // WICKit.<ext>
    std::vector<std::wstring> replaced;    // extensions whose existing icon we replaced (backups under kIconReplaceOwner)
    IconReplaceRequest replace;            // what was asked, kept so later module changes apply it again
};

struct InstallState
{
    std::wstring root; // reg::Root::id() the state applies to
    std::vector<ModuleState> modules;
    std::vector<BackupEntry> backups;
    std::vector<CreatedKey> createdKeys;
    std::optional<RuntimeState> runtime; // absent: modules registered from a package folder
    std::optional<IconsState> icons;     // absent: icon pack not registered
    std::optional<MenuState> menu;       // absent: context menu not registered
    std::optional<OpenWithState> openWith; // absent: "Open with" entry not registered
    bool openWithOff = false;            // the user turned the entry off: not registered again by default

    [[nodiscard]] const ModuleState* module(std::string_view id) const noexcept;

    // S_FALSE (and an empty state) when the file does not exist.
    static HRESULT load(const std::filesystem::path& file, InstallState& out) noexcept;
    // Written to a temporary file, then moved over the old one.
    HRESULT save(const std::filesystem::path& file) const noexcept;
};

// Something that does not match what was installed (doctor, uninstall).
enum class Severity : uint8_t
{
    Error,
    Warning,
    Info,
};

struct Issue
{
    std::wstring text;      // English (human output)
    std::string code;       // stable identifier for `--json` ("key_missing"...)
    Severity severity = Severity::Error;
    std::wstring extension; // ".webp" when the issue is about one extension
    std::wstring messageFr; // French text for `--json` (shown by the app)
};

class Installer
{
  public:
    Installer(reg::Root root, std::filesystem::path stateFile) : m_root(std::move(root)), m_file(std::move(stateFile))
    {
    }

    // Loads install.json; refuses a state written for another root (E_INVALIDARG).
    HRESULT open() noexcept;
    [[nodiscard]] const InstallState& state() const noexcept
    {
        return m_state;
    }

    // Brings one module to `plan`: removes the extensions it no longer has, rewrites its owned
    // keys, writes the new extensions (with backup).
    HRESULT apply(const registration::ModulePlan& plan) noexcept;
    // Undoes everything a module wrote. Values changed by others since are left and reported.
    HRESULT remove(std::string_view module) noexcept;

    // Records the runtime and (re)writes its Settings > Apps entry: an owned key, deleted and
    // rewritten as a whole; parents created for it are recorded under kRuntimeOwner.
    // install.json is saved before the registry is written.
    HRESULT applyRuntime(const RuntimeState& runtime, const std::vector<registration::ValueWrite>& entryValues) noexcept;
    // Deletes the Apps entry (and the parents created for it) and forgets the runtime. Files are
    // the caller's job. S_FALSE when no runtime is recorded.
    HRESULT removeRuntime() noexcept;
    // Brings the icon pack to `plan` (module kIconsOwner, dllPath = the .ico folder, ownedKeys = ProgIDs,
    // extensions = values to write): extensions it no longer has are restored, ProgIDs rewritten, new
    // extensions written with backup. An empty plan removes the pack.
    // `replacements`: one entry per extension whose existing icon is replaced (values = the DefaultIcon to write,
    // empty for one already replaced); those no longer listed get their icon back. `request` is recorded.
    HRESULT applyIcons(const registration::ModulePlan& plan, std::span<const registration::ExtensionPlan> replacements = {},
                       const IconReplaceRequest& request = {}) noexcept;
    // Undoes the icon pack. S_FALSE when it is not registered.
    HRESULT removeIcons() noexcept;
    // Brings the context menu to `plan` (module kMenuOwner, see core/menu.h): verbs of extensions no longer listed
    // are deleted, the others rewritten; parents created for them are recorded. An empty plan removes the menu.
    HRESULT applyMenu(const registration::ModulePlan& plan) noexcept;
    // Deletes the verbs and the parents created for them. S_FALSE when the menu is not registered.
    HRESULT removeMenu() noexcept;
    // Brings the "Open with" entry to `plan` (module kOpenWithOwner, see core/openwith.h): values of extensions no
    // longer listed are restored, the ProgID is rewritten, new values written with backup. An empty plan removes it.
    HRESULT applyOpenWith(const registration::ModulePlan& plan) noexcept;
    // Undoes the entry. S_FALSE when it is not registered.
    HRESULT removeOpenWith() noexcept;
    // Remembers that the user turned the "Open with" entry off (not registered again by default). Saves when changed.
    HRESULT setOpenWithOff(bool off) noexcept;
    // Nothing left to undo: install.json can be deleted.
    [[nodiscard]] bool empty() const noexcept
    {
        return m_state.modules.empty() && m_state.createdKeys.empty() && !m_state.runtime && !m_state.icons &&
               !m_state.menu && !m_state.openWith;
    }

    // Compares the registry with the state: missing owned keys, extension values changed by others.
    HRESULT check(std::vector<Issue>& issues) const noexcept;

    // Reports collected during apply/remove (values left in place because others changed them).
    [[nodiscard]] const std::vector<Issue>& warnings() const noexcept
    {
        return m_warnings;
    }

  private:
    HRESULT restoreExtension(std::string_view module, std::wstring_view extension) noexcept;
    HRESULT writeExtension(std::string_view module, const registration::ExtensionPlan& ext) noexcept;
    HRESULT deleteOwnedKeys(const ModuleState& module) noexcept;
    // Deletes the created keys selected by `pred` (and the orphans) when they are empty, deepest
    // first. A key still in use (by another extension or module) becomes an orphan: module and
    // extension cleared, retried at every later removal.
    HRESULT pruneCreatedKeys(const std::function<bool(const CreatedKey&)>& pred) noexcept;
    HRESULT writeValue(const registration::ValueWrite& v) noexcept;

    reg::Root m_root;
    std::filesystem::path m_file;
    InstallState m_state;
    std::vector<Issue> m_warnings;
};

} // namespace wickit::installer
