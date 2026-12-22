#include "platform/windows/win_util.h"

#include "core/json.h"
#include "core/sha256.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <sstream>
#include <vector>

namespace rpa::win {

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring w(static_cast<size_t>(len), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), len);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string s(static_cast<size_t>(len), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), len, nullptr, nullptr);
    return s;
}

std::filesystem::path GetExeDirectory() {
    std::vector<wchar_t> buf(MAX_PATH * 2, L'\0');
    while (buf.size() <= 32768) {
        DWORD n = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) {
            std::error_code ec;
            return std::filesystem::current_path(ec);
        }
        if (n < buf.size()) {
            return std::filesystem::path(std::wstring(buf.data(), n)).parent_path();
        }
        buf.resize(buf.size() * 2, L'\0');
    }
    std::error_code ec;
    return std::filesystem::current_path(ec);
}

std::filesystem::path GetDefaultDataDir() {
    wchar_t envBuf[1024] = {};
    DWORD n = ::GetEnvironmentVariableW(L"RPA_DATA_DIR", envBuf, static_cast<DWORD>(std::size(envBuf)));
    if (n > 0 && n < std::size(envBuf)) {
        return std::filesystem::path(envBuf);
    }
    wchar_t profBuf[1024] = {};
    DWORD pn = ::GetEnvironmentVariableW(L"USERPROFILE", profBuf, static_cast<DWORD>(std::size(profBuf)));
    if (pn > 0 && pn < std::size(profBuf)) {
        return std::filesystem::path(profBuf) / L".rpa";
    }
    return GetExeDirectory() / L".rpa";
}

bool OpenFolderInExplorer(const std::filesystem::path& dirPath) {
    std::error_code ec;
    std::filesystem::create_directories(dirPath, ec);
    if (!std::filesystem::is_directory(dirPath, ec)) return false;
    std::filesystem::path norm = std::filesystem::path(dirPath).lexically_normal().make_preferred();
    auto wpath = norm.wstring();
    HRESULT hrCom = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    HINSTANCE h = ::ShellExecuteW(nullptr, L"open", wpath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (SUCCEEDED(hrCom)) ::CoUninitialize();
    return reinterpret_cast<intptr_t>(h) > 32;
}

bool WriteClipboardUtf8(const std::string& text, std::string* err) {
    std::wstring wide = Utf8ToWide(text);
    bool opened = false;
    for (int i = 0; i < 10; ++i) {
        if (::OpenClipboard(nullptr)) {
            opened = true;
            break;
        }
        ::Sleep(15);
    }
    if (!opened) {
        if (err) *err = "failed to open Windows clipboard";
        return false;
    }
    ::EmptyClipboard();
    size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = ::GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hMem) {
        ::CloseClipboard();
        if (err) *err = "GlobalAlloc failed for clipboard";
        return false;
    }
    void* ptr = ::GlobalLock(hMem);
    if (!ptr) {
        ::GlobalFree(hMem);
        ::CloseClipboard();
        if (err) *err = "GlobalLock failed for clipboard";
        return false;
    }
    std::memcpy(ptr, wide.c_str(), bytes);
    ::GlobalUnlock(hMem);
    if (!::SetClipboardData(CF_UNICODETEXT, hMem)) {
        ::GlobalFree(hMem);
        ::CloseClipboard();
        if (err) *err = "SetClipboardData failed";
        return false;
    }
    ::CloseClipboard();
    return true;
}

bool ReadClipboardUtf8(std::string& outText, std::string* err) {
    bool opened = false;
    for (int i = 0; i < 10; ++i) {
        if (::OpenClipboard(nullptr)) {
            opened = true;
            break;
        }
        ::Sleep(15);
    }
    if (!opened) {
        if (err) *err = "failed to open Windows clipboard";
        return false;
    }
    HANDLE hData = ::GetClipboardData(CF_UNICODETEXT);
    if (!hData) {
        ::CloseClipboard();
        outText.clear();
        return true;
    }
    const wchar_t* ptr = static_cast<const wchar_t*>(::GlobalLock(hData));
    if (!ptr) {
        ::CloseClipboard();
        if (err) *err = "GlobalLock failed reading clipboard";
        return false;
    }
    const size_t maxChars = ::GlobalSize(hData) / sizeof(wchar_t);
    const size_t safeLen = ::wcsnlen(ptr, maxChars);
    outText = WideToUtf8(std::wstring(ptr, safeLen));
    ::GlobalUnlock(hData);
    ::CloseClipboard();
    return true;
}

std::string GenerateCryptoRandomHex(size_t byteCount) {
    std::vector<uint8_t> buf(byteCount);
    NTSTATUS st = ::BCryptGenRandom(nullptr, buf.data(), static_cast<ULONG>(buf.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (st != 0) {
        return rpa::GenerateRandomHex(byteCount);
    }
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(byteCount * 2);
    for (uint8_t b : buf) {
        out.push_back(kHex[(b >> 4) & 0xF]);
        out.push_back(kHex[b & 0xF]);
    }
    return out;
}

bool WriteRuntimeEndpoint(const std::filesystem::path& dataDir, const RuntimeEndpointInfo& info, std::string* err) {
    std::error_code ec;
    std::filesystem::create_directories(dataDir, ec);
    Json j = Json::MakeObject();
    j["host"] = "127.0.0.1";
    j["port"] = static_cast<int>(info.port);
    j["token"] = info.token;
    j["pid"] = static_cast<int64_t>(info.pid);
    j["version"] = info.version;
    j["updated_at"] = CurrentIso8601Utc();

    auto tmpPath = dataDir / L"runtime.json.tmp";
    auto dstPath = dataDir / L"runtime.json";
    std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        if (err) *err = "failed writing runtime.json.tmp";
        return false;
    }
    std::string text = j.dump(2);
    ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
    ofs.flush();
    const bool writeOk = ofs.good();
    ofs.close();
    if (!writeOk) {
        std::error_code rmEc;
        std::filesystem::remove(tmpPath, rmEc);
        if (err) *err = "failed flushing runtime.json.tmp";
        return false;
    }
    std::filesystem::rename(tmpPath, dstPath, ec);
    if (ec) {
        std::error_code copyEc;
        std::filesystem::copy_file(tmpPath, dstPath, std::filesystem::copy_options::overwrite_existing, copyEc);
        std::error_code rmEc;
        std::filesystem::remove(tmpPath, rmEc);
        if (copyEc) {
            if (err) *err = "failed replacing runtime.json: " + copyEc.message();
            return false;
        }
        return true;
    }
    return true;
}

bool ReadRuntimeEndpoint(const std::filesystem::path& dataDir, RuntimeEndpointInfo& out, std::string* err) {
    auto p = dataDir / L"runtime.json";
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs.is_open()) {
        if (err) *err = "runtime.json not found (is RPA running?)";
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    Json j;
    if (!Json::Parse(oss.str(), j, err) || !j.isObject()) {
        return false;
    }
    const int64_t rawPort = j.getInt("port", 0);
    if (rawPort < 1 || rawPort > 65535) {
        if (err) *err = "invalid port in runtime.json";
        return false;
    }
    out.port = static_cast<uint16_t>(rawPort);
    out.token = j.getString("token");
    out.pid = static_cast<uint32_t>(std::max<int64_t>(0, j.getInt("pid", 0)));
    out.version = j.getString("version");
    if (out.token.empty()) {
        if (err) *err = "invalid runtime.json contents";
        return false;
    }
    return true;
}

void RemoveRuntimeEndpointIfOwned(const std::filesystem::path& dataDir, uint32_t pid) {
    RuntimeEndpointInfo cur;
    if (ReadRuntimeEndpoint(dataDir, cur) && cur.pid == pid) {
        std::error_code ec;
        std::filesystem::remove(dataDir / L"runtime.json", ec);
    }
}

LocalHttpResponse SendLocalHttpRequest(uint16_t port,
                                       const std::string& method,
                                       const std::string& path,
                                       const std::string& token,
                                       const std::string& body,
                                       const std::string& contentType,
                                       int timeoutMs) {
    LocalHttpResponse res;
    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        res.error = "WSAStartup failed";
        return res;
    }

    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        ::WSACleanup();
        res.error = "socket creation failed";
        return res;
    }

    DWORD tv = static_cast<DWORD>(timeoutMs);
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = ::htons(port);
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::closesocket(s);
        ::WSACleanup();
        res.error = "connection refused on 127.0.0.1:" + std::to_string(port);
        return res;
    }

    std::ostringstream req;
    req << method << " " << path << " HTTP/1.1\r\n"
        << "Host: 127.0.0.1:" << port << "\r\n"
        << "Connection: close\r\n";
    if (!token.empty()) req << "X-RPA-Token: " << token << "\r\n";
    if (!body.empty()) {
        req << "Content-Type: " << contentType << "\r\n"
            << "Content-Length: " << body.size() << "\r\n";
    }
    req << "\r\n" << body;

    std::string rawReq = req.str();
    size_t sent = 0;
    while (sent < rawReq.size()) {
        int n = ::send(s, rawReq.data() + sent, static_cast<int>(rawReq.size() - sent), 0);
        if (n <= 0) {
            ::closesocket(s);
            ::WSACleanup();
            res.error = "failed sending HTTP request";
            return res;
        }
        sent += static_cast<size_t>(n);
    }

    std::string rawResp;
    char buf[8192];
    int recvErr = 0;
    while (true) {
        int n = ::recv(s, buf, sizeof(buf), 0);
        if (n < 0) {
            recvErr = ::WSAGetLastError();
            break;
        }
        if (n == 0) break;
        rawResp.append(buf, static_cast<size_t>(n));
    }
    ::closesocket(s);
    ::WSACleanup();

    if (recvErr != 0) {
        res.statusCode = 0;
        res.body.clear();
        res.error = "HTTP recv failed (WSA error " + std::to_string(recvErr) + ")";
        return res;
    }

    auto hdrEnd = rawResp.find("\r\n\r\n");
    if (hdrEnd == std::string::npos) {
        res.error = "malformed HTTP response";
        return res;
    }
    std::string hdrBlock = rawResp.substr(0, hdrEnd);
    std::string statusLine = hdrBlock.substr(0, hdrBlock.find("\r\n"));
    auto sp1 = statusLine.find(' ');
    if (sp1 != std::string::npos) {
        res.statusCode = std::atoi(statusLine.c_str() + sp1 + 1);
    }
    res.body = rawResp.substr(hdrEnd + 4);

    // Verify full body received when Content-Length is provided.
    std::istringstream hiss(hdrBlock);
    std::string hline;
    std::getline(hiss, hline);  // status line
    while (std::getline(hiss, hline)) {
        if (!hline.empty() && hline.back() == '\r') hline.pop_back();
        auto col = hline.find(':');
        if (col == std::string::npos) continue;
        std::string k = hline.substr(0, col);
        std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (k == "content-length") {
            std::string v = hline.substr(col + 1);
            size_t b = 0;
            while (b < v.size() && std::isspace(static_cast<unsigned char>(v[b]))) ++b;
            size_t e = v.size();
            while (e > b && std::isspace(static_cast<unsigned char>(v[e - 1]))) --e;
            v = v.substr(b, e - b);
            char* endp = nullptr;
            errno = 0;
            unsigned long long expectedLen = std::strtoull(v.c_str(), &endp, 10);
            if (errno == 0 && endp && *endp == '\0' && res.body.size() < expectedLen) {
                res.statusCode = 0;
                res.body.clear();
                res.error = "truncated HTTP response body";
                return res;
            }
        }
    }
    return res;
}

}  // namespace rpa::win
