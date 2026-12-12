#pragma once

#include <windows.h>
#include <wincred.h>

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>

namespace media::win::chrome_inspect::connection {

// One local-machine credential per Windows user. The URL and key change together.
inline constexpr wchar_t target[] = L"PolyMech/Tanit/Chrome/Agent";

struct Settings {
    int port = 0; // No saved credential: launch a private agent.
    std::string key;
    std::wstring executable;

    ~Settings()
    {
        if (!key.empty()) SecureZeroMemory(key.data(), key.size());
    }

    std::string url() const
    {
        return port ? "http://127.0.0.1:" + std::to_string(port) : "";
    }
};

inline constexpr int local_port(std::string_view url)
{
    if (url.ends_with('/')) url.remove_suffix(1);
    for (const std::string_view prefix : {"http://127.0.0.1:", "http://localhost:"}) {
        if (!url.starts_with(prefix)) continue;
        url.remove_prefix(prefix.size());
        if (url.empty() || url.size() > 5 || url.front() == '0') return 0;
        int port = 0;
        for (char digit : url) {
            if (digit < '0' || digit > '9') return 0;
            port = port * 10 + (digit - '0');
        }
        return port <= 65535 ? port : 0;
    }
    return 0;
}

inline constexpr bool valid_key(std::string_view key)
{
    return !key.empty() && key.size() <= CRED_MAX_CREDENTIAL_BLOB_SIZE
        && std::all_of(key.begin(), key.end(), [](unsigned char ch) { return ch > 32 && ch < 127; });
}

static_assert(local_port("http://localhost:8090/") == 8090);
static_assert(local_port("http://127.0.0.1:65535") == 65535);
static_assert(!local_port("http://127.0.0.1:65536") && !local_port("http://localhost:0"));
static_assert(!local_port("http://localhost:80/path") && !local_port("http://localhost:80@other"));
static_assert(!local_port("http://192.168.1.1:8090") && !local_port("http://localhost.example:8090"));
static_assert(!valid_key("") && !valid_key("a\r\nb") && !valid_key("Bearer value"));

inline Settings read(std::string& error)
{
    PCREDENTIALW raw = nullptr;
    if (!::CredReadW(target, CRED_TYPE_GENERIC, 0, &raw)) {
        if (::GetLastError() != ERROR_NOT_FOUND)
            error = "Cannot read Windows Credential Manager.";
        return {};
    }
    std::unique_ptr<CREDENTIALW, decltype(&::CredFree)> credential(raw, &::CredFree);
    std::string url;
    for (auto p = raw->UserName; p && *p; ++p) {
        if (*p > 127) { url.clear(); break; }
        url.push_back(static_cast<char>(*p));
    }
    Settings settings;
    if (raw->Comment) settings.executable = raw->Comment;
    settings.port = local_port(url);
    if (raw->CredentialBlob && raw->CredentialBlobSize) {
        settings.key.assign(reinterpret_cast<const char*>(raw->CredentialBlob), raw->CredentialBlobSize);
        SecureZeroMemory(raw->CredentialBlob, raw->CredentialBlobSize);
    }
    if (!settings.port || !valid_key(settings.key) || settings.executable.empty())
        error = "Invalid saved server settings. Save a new key or select Automatic.";
    return settings;
}

inline bool save(const Settings& settings)
{
    if (!settings.port)
        return ::CredDeleteW(target, CRED_TYPE_GENERIC, 0) || ::GetLastError() == ERROR_NOT_FOUND;
    const auto url = settings.url();
    std::wstring user(url.begin(), url.end());
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.Comment = const_cast<wchar_t*>(settings.executable.c_str());
    credential.TargetName = const_cast<wchar_t*>(target);
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.UserName = user.data();
    credential.CredentialBlobSize = static_cast<DWORD>(settings.key.size());
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(settings.key.data()));
    return ::CredWriteW(&credential, 0) != FALSE;
}

} // namespace media::win::chrome_inspect::connection
