// Unit tests of the registration layer: plan contents (values relevés in
// docs/WINDOWS_REFERENCE.md), registry primitives on a test key under HKCU, install.json round trip.
// Nothing is written outside HKCU\Software\OmniCodecTest-unit-<pid>.

#include <windows.h>

#include <wincodec.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <print>
#include <string>

#include "omni/core/installer.h"
#include "omni/core/registration.h"
#include "omni/core/registry.h"
#include "omni/core/text.h"
#include "omni/core/wic_inventory.h"

using namespace omni;
using reg::Hive;
using reg::Value;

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

const registration::ValueWrite* findValue(const std::vector<registration::ValueWrite>& values, std::wstring_view key,
                                          std::wstring_view name)
{
    const auto it = std::ranges::find_if(values, [&](const auto& v) { return v.key == key && v.name == name; });
    return it == values.end() ? nullptr : &*it;
}

void testValues()
{
    const Value s = Value::sz(L"ab");
    EXPECT(s.type == REG_SZ);
    EXPECT(s.data.size() == 6); // with the terminating null, as RegSetValueEx expects
    EXPECT(s.describe() == L"REG_SZ \"ab\"");
    EXPECT(Value::dword(10).describe() == L"REG_DWORD 0xa");
    const uint8_t raw[] = {0x0A, 0xFF};
    EXPECT(Value::binary(raw).describe() == L"REG_BINARY 0AFF");
    EXPECT(Value::sz(L"x") == Value::sz(L"x"));
    EXPECT(!(Value::sz(L"x") == Value::sz(L"y")));
}

void testPlan()
{
    const auto defaults = registration::defaultExtensions("legacy", L"C:\\OmniCodec\\modules\\img_legacy.dll");
    EXPECT(std::ranges::find(defaults, L".tga") != defaults.end());
    EXPECT(std::ranges::find(defaults, L".pbm") != defaults.end());

    registration::ModulePlan plan;
    EXPECT(FAILED(registration::planModule("legacy", L"relative\\img_legacy.dll", defaults, plan)));
    EXPECT(FAILED(registration::planModule("nope", L"C:\\x.dll", defaults, plan)));
    const std::vector<std::wstring> foreign{L".webp"};
    EXPECT(FAILED(registration::planModule("legacy", L"C:\\x.dll", foreign, plan)));

    // HEIC needs an HEVC plugin next to the module DLL (formats.toml requires_any, CLAUDE.md §3.3):
    // none in a folder that does not exist, so it is neither selected nor planned.
    const std::wstring noPlugin = L"C:\\OmniCodec-no-such-folder\\modules\\img_heif.dll";
    const formats::Format* heic = formats::find("heic");
    EXPECT(heic != nullptr && !registration::formatAvailable(*heic, noPlugin));
    EXPECT(registration::formatAvailable(*formats::find("avif"), noPlugin));
    const auto heifDefaults = registration::defaultExtensions("heif", noPlugin);
    EXPECT(std::ranges::find(heifDefaults, L".heic") == heifDefaults.end());
    EXPECT(std::ranges::find(heifDefaults, L".avif") != heifDefaults.end());
    const std::vector<std::wstring> heicExt{L".heic"};
    EXPECT(registration::planModule("heif", noPlugin, heicExt, plan) == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND));

    // BPG decodes its HEVC bitstream with the same plugin: same rule (docs/notes/bpg.md).
    const formats::Format* bpg = formats::find("bpg");
    EXPECT(bpg != nullptr && bpg->implemented && !registration::formatAvailable(*bpg, noPlugin));
    EXPECT(std::ranges::find(heifDefaults, L".bpg") == heifDefaults.end());
    const std::vector<std::wstring> bpgExt{L".bpg"};
    EXPECT(registration::planModule("heif", noPlugin, bpgExt, plan) == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND));
    {
        // With the plugin file next to the module, .bpg is selected and planned (one decoder).
        wchar_t temp[MAX_PATH] = {};
        EXPECT(GetTempPathW(MAX_PATH, temp) > 0);
        const std::wstring folder = std::wstring(temp) + L"omni_bpg_plan_" + std::to_wstring(GetCurrentProcessId()) + L"\\";
        CreateDirectoryW(folder.c_str(), nullptr);
        const std::wstring pluginPath = folder + L"heif-ffmpegdec.dll";
        const HANDLE file = CreateFileW(pluginPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        EXPECT(file != INVALID_HANDLE_VALUE);
        if (file != INVALID_HANDLE_VALUE)
        {
            CloseHandle(file);
        }
        const std::wstring withPlugin = folder + L"img_heif.dll";
        EXPECT(registration::formatAvailable(*bpg, withPlugin));
        const auto withDefaults = registration::defaultExtensions("heif", withPlugin);
        EXPECT(std::ranges::find(withDefaults, L".bpg") != withDefaults.end());
        registration::ModulePlan bpgPlan;
        EXPECT(SUCCEEDED(registration::planModule("heif", withPlugin, bpgExt, bpgPlan)));
        EXPECT(bpgPlan.ownedKeys.size() == 2); // CLSID key + category instance
        EXPECT(bpgPlan.extensions.size() == 1);
        DeleteFileW(pluginPath.c_str());
        RemoveDirectoryW(folder.c_str());
    }

    // DNG is declared replace_windows: selected by default even where Windows' built-in DNG decoder
    // claims .dng (it renders only the embedded preview). Holds on any machine.
    EXPECT(formats::find("raw_dng") != nullptr && formats::find("raw_dng")->replaceWindows);
    {
        const auto rawDefaults =
            registration::defaultExtensionsForMachine("raw", L"C:\\OmniCodec\\modules\\img_raw.dll", nullptr);
        EXPECT(std::ranges::find(rawDefaults, std::wstring(L".dng")) != rawDefaults.end());
    }

    // TGA with two of its four extensions, plus PGM: two decoders, four extensions.
    const std::vector<std::wstring> exts{L".tga", L".VST", L".pgm"};
    EXPECT(SUCCEEDED(registration::planModule("legacy", L"C:\\OmniCodec\\modules\\img_legacy.dll", exts, plan)));
    EXPECT(plan.ownedKeys.size() == 4); // 2 x (CLSID key + category instance)
    EXPECT(plan.extensions.size() == 3);

    const formats::Format* tga = formats::find("tga");
    const std::wstring clsid = toUtf16(guidToString(tga->clsid));
    const auto& dec = plan.ownedKeys[0];
    EXPECT(dec.hive == Hive::Classes);
    EXPECT(dec.key == L"CLSID\\" + clsid);
    const auto* fe = findValue(dec.values, dec.key, L"FileExtensions");
    EXPECT(fe != nullptr && fe->value == Value::sz(L".tga,.vst"));
    const auto* server = findValue(dec.values, dec.key + L"\\InprocServer32", L"");
    EXPECT(server != nullptr && server->value == Value::sz(L"C:\\OmniCodec\\modules\\img_legacy.dll"));
    const auto* tm = findValue(dec.values, dec.key + L"\\InprocServer32", L"ThreadingModel");
    EXPECT(tm != nullptr && tm->value == Value::sz(L"Both"));
    const auto* anim = findValue(dec.values, dec.key, L"SupportAnimation");
    EXPECT(anim != nullptr && anim->value == Value::dword(0));
    const auto* vendor = findValue(dec.values, dec.key, L"Vendor");
    EXPECT(vendor != nullptr && vendor->value == Value::sz(toUtf16(guidToString(formats::kVendor))));
    const auto* bgra = findValue(dec.values, dec.key + L"\\Formats\\" + toUtf16(guidToString(GUID_WICPixelFormat32bppBGRA)), L"");
    EXPECT(bgra != nullptr && bgra->value.type == REG_NONE);
    // TGA: masked patterns starting at offset 1 (color map type, image type ... pixel depth).
    const auto* tgaPos = findValue(dec.values, dec.key + L"\\Patterns\\0", L"Position");
    EXPECT(tgaPos != nullptr && tgaPos->value == Value::dword(1));
    const auto* tgaMask = findValue(dec.values, dec.key + L"\\Patterns\\0", L"Mask");
    EXPECT(tgaMask != nullptr && tgaMask->value.data.size() == 16 &&
           tgaMask->value.data[2] == std::byte{0} && tgaMask->value.data[15] == std::byte{0xFF});

    const auto& inst = plan.ownedKeys[1];
    EXPECT(inst.key == L"CLSID\\{7ED96837-96F0-4812-B211-F13C24117ED3}\\Instance\\" + clsid);

    // PGM: 16-bit output declared, patterns P2 and P5.
    const auto& pgm = plan.ownedKeys[2];
    const auto* rgba16 = findValue(pgm.values, pgm.key + L"\\Formats\\" + toUtf16(guidToString(GUID_WICPixelFormat64bppRGBA)), L"");
    EXPECT(rgba16 != nullptr);
    const auto* len = findValue(pgm.values, pgm.key + L"\\Patterns\\0", L"Length");
    EXPECT(len != nullptr && len->value == Value::dword(2));
    const uint8_t p2[] = {'P', '2'};
    const auto* pat = findValue(pgm.values, pgm.key + L"\\Patterns\\0", L"Pattern");
    EXPECT(pat != nullptr && pat->value == Value::binary(p2));

    const auto& vst = plan.extensions[1];
    EXPECT(vst.extension == L".vst");
    const auto* kind = findValue(vst.values, std::wstring(registration::kKindMapKey), L".vst");
    EXPECT(kind != nullptr && kind->value == Value::sz(L"picture"));
    const auto* thumb = findValue(vst.values, L".vst\\ShellEx\\{e357fccd-a995-4576-b01f-234630154e96}", L"");
    EXPECT(thumb != nullptr && thumb->value == Value::sz(L"{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}"));
    const auto* ct = findValue(vst.values, L".vst", L"Content Type");
    EXPECT(ct != nullptr && ct->value == Value::sz(L"image/x-tga"));
    // Details lists: Explorer's Details tab, Preview Pane, tooltip and tiles, under SystemFileAssociations\<ext>.
    for (const wchar_t* list : {L"FullDetails", L"PreviewDetails", L"InfoTip", L"ExtendedTileInfo"})
    {
        const auto* v = findValue(vst.values, L"SystemFileAssociations\\.vst", list);
        EXPECT(v != nullptr && v->value.type == REG_SZ);
    }
    const auto* full = findValue(vst.values, L"SystemFileAssociations\\.vst", L"FullDetails");
    const std::wstring fullText(reinterpret_cast<const wchar_t*>(full->value.data.data()), full->value.data.size() / 2);
    for (const wchar_t* key : {L"System.Image.Dimensions", L"System.Image.HorizontalSize", L"System.Image.VerticalSize",
                               L"System.Image.BitDepth", L"System.Image.HorizontalResolution", L"System.Photo.CameraModel",
                               L"System.Photo.LensModel", L"System.Photo.DateTaken", L"System.Photo.ExposureTime",
                               L"System.Photo.ISOSpeed", L"System.Photo.FocalLength"})
    {
        EXPECT(fullText.find(key) != std::wstring::npos);
    }
    EXPECT(fullText.starts_with(L"prop:"));
}

void testRegistry(const std::wstring& prefix)
{
    const reg::Root root = reg::Root::test(prefix);
    EXPECT(!root.isSystem());
    EXPECT(root.id() == L"test:" + prefix);
    EXPECT(root.describe(Hive::Software, L"A") == L"HKCU\\" + prefix + L"\\Software\\A");
    EXPECT(reg::Root::system().describe(Hive::Classes, L".x") == L"HKLM\\SOFTWARE\\Classes\\.x");

    std::optional<Value> v;
    EXPECT(SUCCEEDED(reg::readValue(root, Hive::Classes, L"a\\b", L"n", v)) && !v);
    EXPECT(SUCCEEDED(reg::writeValue(root, Hive::Classes, L"a\\b", L"n", Value::dword(7))));
    EXPECT(SUCCEEDED(reg::readValue(root, Hive::Classes, L"a\\b", L"n", v)) && v && *v == Value::dword(7));
    EXPECT(reg::deleteKeyIfEmpty(root, Hive::Classes, L"a\\b") == S_FALSE);
    EXPECT(SUCCEEDED(reg::deleteValue(root, Hive::Classes, L"a\\b", L"n")));
    EXPECT(SUCCEEDED(reg::deleteValue(root, Hive::Classes, L"a\\b", L"n"))); // already absent
    EXPECT(reg::deleteKeyIfEmpty(root, Hive::Classes, L"a\\b") == S_OK);
    bool exists = true;
    EXPECT(SUCCEEDED(reg::keyExists(root, Hive::Classes, L"a\\b", exists)) && !exists);
    EXPECT(SUCCEEDED(reg::createKey(root, Hive::Classes, L"t\\u\\v")));
    EXPECT(SUCCEEDED(reg::writeValue(root, Hive::Classes, L"t\\u", L"", Value::sz(L"d"))));
    EXPECT(SUCCEEDED(reg::deleteTree(root, Hive::Classes, L"t")));
    EXPECT(SUCCEEDED(reg::keyExists(root, Hive::Classes, L"t", exists)) && !exists);
    EXPECT(reg::deleteTree(root, Hive::Classes, L"") == E_INVALIDARG);
}

void testState(const std::filesystem::path& dir)
{
    installer::InstallState s;
    s.root = L"test:X";
    s.modules.push_back(installer::ModuleState{"legacy", L"C:\\é\\img_legacy.dll", {L".tga"}, {{Hive::Classes, L"CLSID\\{1}"}},
                                                {{Hive::Software, L"A\\B", L"{2}"}}});
    installer::BackupEntry b;
    b.module = "legacy";
    b.extension = L".tga";
    b.hive = Hive::Software;
    b.key = L"K";
    b.name = L"N";
    b.previous = Value::sz(L"old");
    b.written = Value::dword(1);
    s.backups.push_back(b);
    b.previous.reset();
    s.backups.push_back(b);
    s.createdKeys.push_back(installer::CreatedKey{"legacy", L".tga", Hive::Classes, L".tga"});

    const auto file = dir / L"install.json";
    EXPECT(SUCCEEDED(s.save(file)));
    installer::InstallState r;
    EXPECT(installer::InstallState::load(file, r) == S_OK);
    EXPECT(r.root == L"test:X");
    EXPECT(r.modules.size() == 1 && r.modules[0].dll == L"C:\\é\\img_legacy.dll" && r.modules[0].extensions[0] == L".tga");
    EXPECT(r.modules[0].ownedKeys.size() == 1 && r.modules[0].ownedKeys[0].key == L"CLSID\\{1}");
    EXPECT(r.modules[0].ownedValues.size() == 1 && r.modules[0].ownedValues[0].key == L"A\\B" &&
           r.modules[0].ownedValues[0].name == L"{2}" && r.modules[0].ownedValues[0].hive == Hive::Software);
    EXPECT(r.backups.size() == 2 && r.backups[0].previous && *r.backups[0].previous == Value::sz(L"old"));
    EXPECT(!r.backups[1].previous && r.backups[1].written == Value::dword(1) && r.backups[1].hive == Hive::Software);
    EXPECT(r.createdKeys.size() == 1 && r.createdKeys[0].key == L".tga");
    EXPECT(installer::InstallState::load(dir / L"missing.json", r) == S_FALSE);

    // A state written for another root is refused.
    installer::Installer other(reg::Root::test(L"Y"), file);
    EXPECT(other.open() == E_INVALIDARG);
}

} // namespace

int main()
{
    const std::wstring prefix = std::format(L"Software\\OmniCodecTest-unit-{}", GetCurrentProcessId());
    const auto dir = std::filesystem::temp_directory_path() / std::format(L"omni-unit-{}", GetCurrentProcessId());
    std::filesystem::create_directories(dir);

    testValues();
    testPlan();
    testRegistry(prefix);
    testState(dir);

    reg::deleteTestRoot(prefix);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::println("{} checks, {} failure(s)", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
