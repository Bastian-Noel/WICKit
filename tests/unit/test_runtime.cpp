// Unit tests of the runtime layer of omnicodec: Settings > Apps entry through the installer (test
// root HKCU\Software\OmniCodecTest-runtime-<pid>, never HKLM), install.json "runtime" round trip,
// file replacement with a file in use, deletions.

#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <print>
#include <string>

#include "files.h"
#include "omni/core/installer.h"
#include "omni/core/registry.h"

using namespace omni;
namespace fs = std::filesystem;

namespace
{

int g_failures = 0;
int g_checks = 0;

#define EXPECT(cond)                                                                                                   \
    do                                                                                                                 \
    {                                                                                                                  \
        ++g_checks;                                                                                                    \
        if (!(cond))                                                                                                   \
        {                                                                                                              \
            ++g_failures;                                                                                              \
            std::println(stderr, "FAILED {}:{}: {}", __FILE__, __LINE__, #cond);                                       \
        }                                                                                                              \
    } while (0)

void writeFile(const fs::path& p, std::string_view text)
{
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string readFile(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void testAppsEntry(const fs::path& work)
{
    const std::wstring prefix = L"Software\\OmniCodecTest-runtime-" + std::to_wstring(GetCurrentProcessId());
    reg::deleteTestRoot(prefix);
    const reg::Root root = reg::Root::test(prefix);
    // The hive roots exist on a real machine.
    EXPECT(SUCCEEDED(reg::writeValue(root, reg::Hive::Software, L"Unrelated", L"", reg::Value::sz(L"x"))));
    const fs::path state = work / L"install.json";
    const std::wstring key = L"Microsoft\\Windows\\CurrentVersion\\Uninstall\\OmniCodec";

    installer::RuntimeState rt;
    rt.path = work.wstring();
    rt.version = L"1.2.3";
    rt.files = {L"tools\\omnicodec.exe", L"modules\\img_legacy.dll"};
    rt.appsEntry = installer::OwnedKeyRef{reg::Hive::Software, key};
    const std::vector<registration::ValueWrite> values{
        {reg::Hive::Software, key, L"DisplayName", reg::Value::sz(L"OmniCodec")},
        {reg::Hive::Software, key, L"NoModify", reg::Value::dword(1)},
    };
    {
        installer::Installer inst(root, state);
        EXPECT(SUCCEEDED(inst.open()));
        EXPECT(inst.empty());
        EXPECT(SUCCEEDED(inst.applyRuntime(rt, values)));
        EXPECT(!inst.empty());
        // Applied twice: same result (the key is rewritten as a whole).
        EXPECT(SUCCEEDED(inst.applyRuntime(rt, values)));
    }
    std::optional<reg::Value> v;
    EXPECT(SUCCEEDED(reg::readValue(root, reg::Hive::Software, key, L"DisplayName", v)) && v && *v == reg::Value::sz(L"OmniCodec"));
    EXPECT(SUCCEEDED(reg::readValue(root, reg::Hive::Software, key, L"NoModify", v)) && v && *v == reg::Value::dword(1));

    installer::InstallState loaded;
    EXPECT(installer::InstallState::load(state, loaded) == S_OK);
    EXPECT(loaded.runtime.has_value());
    if (loaded.runtime)
    {
        EXPECT(loaded.runtime->path == work.wstring());
        EXPECT(loaded.runtime->version == L"1.2.3");
        EXPECT(loaded.runtime->files == rt.files);
        EXPECT(loaded.runtime->appsEntry.key == key);
    }
    // Parents created for the entry are recorded under the runtime owner.
    EXPECT(std::ranges::any_of(loaded.createdKeys, [](const auto& c) { return c.module == installer::kRuntimeOwner; }));

    // check(): runtime files missing are errors.
    {
        installer::Installer inst(root, state);
        EXPECT(SUCCEEDED(inst.open()));
        std::vector<installer::Issue> issues;
        EXPECT(SUCCEEDED(inst.check(issues)));
        EXPECT(std::ranges::count_if(issues, [](const auto& i) { return i.code == "runtime_file_missing"; }) == 2);
        EXPECT(std::ranges::none_of(issues, [](const auto& i) { return i.code == "apps_entry_missing"; }));
        EXPECT(SUCCEEDED(reg::deleteTree(root, reg::Hive::Software, key)));
        issues.clear();
        EXPECT(SUCCEEDED(inst.check(issues)));
        EXPECT(std::ranges::any_of(issues, [](const auto& i) { return i.code == "apps_entry_missing" && !i.messageFr.empty(); }));

        EXPECT(inst.removeRuntime() == S_OK);
        EXPECT(inst.empty());
        EXPECT(inst.removeRuntime() == S_FALSE);
    }
    bool exists = true;
    EXPECT(SUCCEEDED(reg::keyExists(root, reg::Hive::Software, L"Microsoft", exists)) && !exists);
    EXPECT(SUCCEEDED(reg::keyExists(root, reg::Hive::Software, L"Unrelated", exists)) && exists);
    EXPECT(installer::InstallState::load(state, loaded) == S_OK && !loaded.runtime);

    // A state without "runtime" (written before this field existed) still loads.
    writeFile(state, R"({"schema":1,"root":"x","modules":[],"backups":[],"createdKeys":[]})");
    EXPECT(installer::InstallState::load(state, loaded) == S_OK && !loaded.runtime);
    fs::remove(state);
    reg::deleteTestRoot(prefix);
}

void testFiles(const fs::path& work)
{
    const fs::path src = work / L"src.bin";
    const fs::path dst = work / L"sub" / L"dst.bin";
    writeFile(src, "one");
    cli::FileReport r;
    EXPECT(SUCCEEDED(cli::installFile(src, dst, false, r)));
    EXPECT(r.copied.size() == 1 && readFile(dst) == "one");
    r = {};
    EXPECT(SUCCEEDED(cli::installFile(src, dst, false, r)));
    EXPECT(r.unchanged.size() == 1 && r.copied.empty());
    EXPECT(cli::sameContent(src, dst));

    // In use, as a loaded DLL: open without write sharing but with delete sharing (renamable).
    writeFile(src, "two");
    {
        HANDLE h = CreateFileW(dst.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        EXPECT(h != INVALID_HANDLE_VALUE);
        r = {};
        EXPECT(SUCCEEDED(cli::installFile(src, dst, false, r)));
        EXPECT(r.replacedInUse.size() == 1);
        EXPECT(readFile(dst) == "two");
        CloseHandle(h);
    }
    r = {};
    cli::removeLeftovers(work, r);
    bool leftover = false;
    for (const auto& e : fs::recursive_directory_iterator(work))
    {
        leftover = leftover || e.path().filename().wstring().find(L".old-") != std::wstring::npos;
    }
    EXPECT(!leftover);

    // Deletion of a file opened without delete sharing: reported as left (no reboot scheduling here).
    {
        HANDLE h = CreateFileW(dst.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        r = {};
        EXPECT(SUCCEEDED(cli::removeFile(dst, false, r)));
        EXPECT(r.left.size() == 1 && fs::exists(dst));
        CloseHandle(h);
    }
    r = {};
    EXPECT(SUCCEEDED(cli::removeFile(dst, false, r)));
    EXPECT(r.removed.size() == 1 && !fs::exists(dst));
    EXPECT(SUCCEEDED(cli::removeFile(dst, false, r))); // absent: fine
    r = {};
    EXPECT(SUCCEEDED(cli::removeDirectory(work / L"sub", false, r)));
    EXPECT(r.removed.size() == 1 && !fs::exists(work / L"sub"));
}

} // namespace

int wmain()
{
    wchar_t temp[MAX_PATH + 1]{};
    GetTempPathW(MAX_PATH + 1, temp);
    const fs::path work = fs::path(temp) / (L"omnicodec-runtime-test-" + std::to_wstring(GetCurrentProcessId()));
    fs::remove_all(work);
    fs::create_directories(work);
    testAppsEntry(work);
    testFiles(work);
    std::error_code ec;
    fs::remove_all(work, ec);
    std::println("{} checks, {} failure(s)", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
