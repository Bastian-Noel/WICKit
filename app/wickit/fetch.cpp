#include "fetch.h"

#include <bcrypt.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include <algorithm>
#include <array>
#include <cwctype>

#include <wil/resource.h>

#include "wickit/core/external_tools.h"

namespace fs = std::filesystem;

namespace wickit::cli::fetch
{

const std::vector<Sdk>& catalog()
{
    // Ghostscript: official Windows builds of Artifex, AGPL (never shipped, CLAUDE.md §9). Page, file name
    // and signer to confirm on a real download (docs/notes/cli.md, "fetch").
    static const std::vector<Sdk> sdks{
        Sdk{"ghostscript",
            L"Ghostscript (EPS, anciens fichiers AI)",
            L"https://ghostscript.com/releases/gsdnld.html",
            {L"gs*w64.exe"},
            L"Artifex",
            "run_installer",
            {"vector"}},
    };
    return sdks;
}

const Sdk* find(std::string_view id)
{
    for (const auto& s : catalog())
    {
        if (s.id == id)
        {
            return &s;
        }
    }
    return nullptr;
}

Installed installedState(const Sdk& sdk, std::wstring_view moduleFolder)
{
    Installed r;
    if (sdk.id == "ghostscript")
    {
        r.minimum = std::wstring(external::kMinGhostscriptVersionText);
        const auto probe = external::probeGhostscript(moduleFolder);
        if (probe.found)
        {
            r.installed = true;
            r.detail = probe.gs.exe;
            r.version = probe.gs.version;
        }
        else if (!probe.tooOldVersion.empty())
        {
            r.tooOld = true;
            r.version = probe.tooOldVersion;
            r.detail = L"Version " + probe.tooOldVersion + L" trop ancienne (minimum " + r.minimum +
                       L") : mettez Ghostscript à jour.";
        }
    }
    return r;
}

bool matchName(std::wstring_view pattern, std::wstring_view name)
{
    return PathMatchSpecW(std::wstring(name).c_str(), std::wstring(pattern).c_str()) != FALSE;
}

std::optional<fs::path> downloadsFolder()
{
    wil::unique_cotaskmem_string path;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_DEFAULT, nullptr, &path)))
    {
        return std::nullopt;
    }
    return fs::path(path.get());
}

bool isTemporaryName(std::wstring_view name)
{
    static constexpr std::array<std::wstring_view, 6> kTemp{L".crdownload", L".part", L".partial", L".download",
                                                            L".tmp", L".opdownload"};
    std::wstring lower(name);
    std::ranges::transform(lower, lower.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return std::ranges::any_of(kTemp, [&](std::wstring_view ext) { return lower.ends_with(ext); });
}

std::vector<fs::path> candidates(const fs::path& dir, const Sdk& sdk)
{
    std::vector<std::pair<fs::file_time_type, fs::path>> found;
    std::error_code ec;
    for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    {
        std::error_code fe;
        if (!it->is_regular_file(fe))
        {
            continue;
        }
        const std::wstring name = it->path().filename().wstring();
        if (isTemporaryName(name) ||
            std::ranges::none_of(sdk.patterns, [&](const std::wstring& p) { return matchName(p, name); }))
        {
            continue;
        }
        found.emplace_back(it->last_write_time(fe), it->path());
    }
    std::ranges::sort(found, [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<fs::path> out;
    for (auto& [t, p] : found)
    {
        out.push_back(std::move(p));
    }
    return out;
}

bool noWriter(const fs::path& file)
{
    // Read sharing only: the open fails (sharing violation) while another handle can write.
    wil::unique_hfile h(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr));
    return h.is_valid();
}

Signature verifySignature(const fs::path& file)
{
    Signature s;
    WINTRUST_FILE_INFO fileInfo{};
    fileInfo.cbStruct = sizeof(fileInfo);
    fileInfo.pcwszFilePath = file.c_str();

    WINTRUST_DATA data{};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE; // no network wait; the chain itself is still verified
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &fileInfo;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_SAFER_FLAG;

    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    s.status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    s.signedValid = s.status == ERROR_SUCCESS;

    if (data.hWVTStateData != nullptr)
    {
        if (CRYPT_PROVIDER_DATA* prov = WTHelperProvDataFromStateData(data.hWVTStateData))
        {
            if (CRYPT_PROVIDER_SGNR* signer = WTHelperGetProvSignerFromChain(prov, 0, FALSE, 0);
                signer != nullptr && signer->csCertChain > 0 && signer->pasCertChain[0].pCert != nullptr)
            {
                PCCERT_CONTEXT cert = signer->pasCertChain[0].pCert;
                const DWORD n = CertGetNameStringW(cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, nullptr, 0);
                if (n > 1)
                {
                    std::wstring name(n, L'\0');
                    CertGetNameStringW(cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name.data(), n);
                    name.resize(n - 1);
                    s.signer = std::move(name);
                }
            }
        }
        data.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    }
    return s;
}

std::wstring sha256(const fs::path& file)
{
    wil::unique_hfile h(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!h)
    {
        return {};
    }
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)))
    {
        return {};
    }
    auto closeAlg = wil::scope_exit([&] { BCryptCloseAlgorithmProvider(alg, 0); });
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0)))
    {
        return {};
    }
    auto closeHash = wil::scope_exit([&] { BCryptDestroyHash(hash); });

    std::vector<UCHAR> buffer(1 << 20);
    for (;;)
    {
        DWORD read = 0;
        if (!ReadFile(h.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr))
        {
            return {};
        }
        if (read == 0)
        {
            break;
        }
        if (!BCRYPT_SUCCESS(BCryptHashData(hash, buffer.data(), read, 0)))
        {
            return {};
        }
    }
    std::array<UCHAR, 32> digest{};
    if (!BCRYPT_SUCCESS(BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0)))
    {
        return {};
    }
    static constexpr wchar_t kHex[] = L"0123456789abcdef";
    std::wstring hex;
    hex.reserve(64);
    for (const UCHAR b : digest)
    {
        hex.push_back(kHex[b >> 4]);
        hex.push_back(kHex[b & 15]);
    }
    return hex;
}

bool publisherMatches(std::wstring_view signer, std::wstring_view expected)
{
    if (expected.empty())
    {
        return true;
    }
    const auto lower = [](std::wstring_view v) {
        std::wstring s(v);
        std::ranges::transform(s, s.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        return s;
    };
    return lower(signer).find(lower(expected)) != std::wstring::npos;
}

} // namespace wickit::cli::fetch
