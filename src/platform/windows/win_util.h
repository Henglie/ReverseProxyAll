#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace rpa::win {

std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& w);

std::filesystem::path GetExeDirectory();
std::filesystem::path GetDefaultDataDir();

bool OpenFolderInExplorer(const std::filesystem::path& dirPath);
bool WriteClipboardUtf8(const std::string& text, std::string* err = nullptr);
bool ReadClipboardUtf8(std::string& outText, std::string* err = nullptr);

// Windows BCryptGenRandom cryptographically strong hex token
std::string GenerateCryptoRandomHex(size_t byteCount);

// Runtime discovery file (%USERPROFILE%\.rpa\runtime.json)
struct RuntimeEndpointInfo {
    uint16_t port = 0;
    std::string token;
    uint32_t pid = 0;
    std::string version;
};

bool WriteRuntimeEndpoint(const std::filesystem::path& dataDir, const RuntimeEndpointInfo& info, std::string* err = nullptr);
bool ReadRuntimeEndpoint(const std::filesystem::path& dataDir, RuntimeEndpointInfo& out, std::string* err = nullptr);
void RemoveRuntimeEndpointIfOwned(const std::filesystem::path& dataDir, uint32_t pid);

// Lightweight synchronous HTTP/1.1 loopback client (127.0.0.1 only) for CLI & integration tests.
struct LocalHttpResponse {
    int statusCode = 0;
    std::string body;
    std::string error;
};

LocalHttpResponse SendLocalHttpRequest(uint16_t port,
                                       const std::string& method,
                                       const std::string& path,
                                       const std::string& token,
                                       const std::string& body = "",
                                       const std::string& contentType = "application/json",
                                       int timeoutMs = 30000);

}  // namespace rpa::win
