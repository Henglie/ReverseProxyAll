#include "platform/windows/http_server.h"

#include "core/json.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <vector>

namespace rpa::win {

namespace {

std::string LowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string Trim(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string UrlDecode(const std::string& s, bool plusAsSpace = true) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int h1 = hex(s[i + 1]), h2 = hex(s[i + 2]);
            if (h1 >= 0 && h2 >= 0) {
                out.push_back(static_cast<char>((h1 << 4) | h2));
                i += 2;
                continue;
            }
        } else if (plusAsSpace && s[i] == '+') {
            out.push_back(' ');
            continue;
        }
        out.push_back(s[i]);
    }
    return out;
}

bool ConstantTimeEqual(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return diff == 0;
}

std::string StatusReason(int code) {
    switch (code) {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 409: return "Conflict";
        case 413: return "Payload Too Large";
        default: return "Internal Server Error";
    }
}

std::string StaticMimeType(const std::filesystem::path& p) {
    std::string ext = LowerAscii(p.extension().u8string());
    if (ext == ".html" || ext == ".htm") return "text/html; charset=utf-8";
    if (ext == ".js" || ext == ".mjs") return "application/javascript; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".json") return "application/json; charset=utf-8";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".woff2") return "font/woff2";
    if (ext == ".woff") return "font/woff";
    if (ext == ".ttf") return "font/ttf";
    if (ext == ".ico") return "image/x-icon";
    return "application/octet-stream";
}

HttpResponse JsonError(int code, const std::string& errCode, const std::string& msg) {
    Json j = Json::MakeObject();
    j["ok"] = false;
    j["error_code"] = errCode;
    j["error"] = msg;
    return {code, "application/json; charset=utf-8", j.dump(), {}};
}

}  // namespace

LoopbackHttpServer::~LoopbackHttpServer() {
    stop();
}

bool LoopbackHttpServer::start(uint16_t preferredPort,
                               const std::string& authToken,
                               const std::filesystem::path& staticUiRoot,
                               Handler apiHandler,
                               std::string* err) {
    if (running_.load()) return true;
    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        if (err) *err = "WSAStartup failed";
        return false;
    }
    wsaInitialized_ = true;

    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        if (err) *err = "failed creating listen socket";
        ::WSACleanup();
        wsaInitialized_ = false;
        return false;
    }

    // Bind strictly to 127.0.0.1 — NEVER 0.0.0.0!
    auto tryBind = [&](uint16_t p) -> bool {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = ::htons(p);
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        return ::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
    };

    if (!tryBind(preferredPort)) {
        if (preferredPort == 0 || !tryBind(0)) {
            if (err) *err = "failed binding 127.0.0.1 loopback socket";
            ::closesocket(s);
            ::WSACleanup();
            wsaInitialized_ = false;
            return false;
        }
    }

    if (::listen(s, SOMAXCONN) != 0) {
        if (err) *err = "listen() failed on loopback socket";
        ::closesocket(s);
        ::WSACleanup();
        wsaInitialized_ = false;
        return false;
    }

    sockaddr_in bound{};
    int blen = sizeof(bound);
    ::getsockname(s, reinterpret_cast<sockaddr*>(&bound), &blen);
    port_.store(::ntohs(bound.sin_port));

    listenSock_ = static_cast<uintptr_t>(s);
    authToken_ = authToken;
    staticUiRoot_ = staticUiRoot;
    apiHandler_ = std::move(apiHandler);
    running_.store(true);

    acceptThread_ = std::thread([this]() { acceptLoop(); });
    return true;
}

void LoopbackHttpServer::stop() {
    bool wasRunning = running_.exchange(false);
    SOCKET s = static_cast<SOCKET>(listenSock_);
    listenSock_ = static_cast<uintptr_t>(INVALID_SOCKET);
    if (s != INVALID_SOCKET) {
        ::shutdown(s, SD_BOTH);
        ::closesocket(s);
    }
    if (acceptThread_.joinable()) {
        acceptThread_.join();
    }
    if (wasRunning && wsaInitialized_) {
        ::WSACleanup();
        wsaInitialized_ = false;
    }
}

void LoopbackHttpServer::acceptLoop() {
    while (running_.load()) {
        SOCKET ls = static_cast<SOCKET>(listenSock_);
        if (ls == INVALID_SOCKET) break;
        sockaddr_in peer{};
        int plen = sizeof(peer);
        SOCKET client = ::accept(ls, reinterpret_cast<sockaddr*>(&peer), &plen);
        if (client == INVALID_SOCKET) {
            if (!running_.load()) break;
            continue;
        }
        // Extra safety check: verify peer IP is strictly 127.0.0.1.
        if (peer.sin_addr.s_addr != ::htonl(INADDR_LOOPBACK)) {
            ::closesocket(client);
            continue;
        }
        std::thread([this, c = static_cast<uintptr_t>(client)]() {
            handleClient(c);
        }).detach();
    }
}

bool LoopbackHttpServer::validateHostAndOrigin(const HttpRequest& req, std::string& reason) const {
    const std::string pStr = std::to_string(port_.load());
    const std::string h1 = "127.0.0.1:" + pStr;
    const std::string h2 = "localhost:" + pStr;

    auto hit = req.headers.find("host");
    if (hit == req.headers.end()) {
        reason = "missing Host header";
        return false;
    }
    std::string host = LowerAscii(Trim(hit->second));
    if (host != h1 && host != h2) {
        reason = "disallowed Host header (DNS rebinding guard): " + host;
        return false;
    }

    auto oit = req.headers.find("origin");
    if (oit != req.headers.end()) {
        std::string orig = LowerAscii(Trim(oit->second));
        if (orig != ("http://" + h1) && orig != ("http://" + h2)) {
            reason = "disallowed Origin header: " + orig;
            return false;
        }
    }
    return true;
}

bool LoopbackHttpServer::validateAuthToken(const HttpRequest& req) const {
    if (authToken_.empty()) return true;
    auto it = req.headers.find("x-rpa-token");
    if (it != req.headers.end() && ConstantTimeEqual(Trim(it->second), authToken_)) {
        return true;
    }
    auto ait = req.headers.find("authorization");
    if (ait != req.headers.end()) {
        std::string v = Trim(ait->second);
        if (v.size() > 7 && LowerAscii(v.substr(0, 7)) == "bearer ") {
            if (ConstantTimeEqual(Trim(v.substr(7)), authToken_)) return true;
        }
    }
    return false;
}

HttpResponse LoopbackHttpServer::serveStaticFile(const std::string& urlPath) const {
    if (staticUiRoot_.empty()) {
        return JsonError(404, "NO_UI_ROOT", "UI directory not configured");
    }
    std::string rel = (urlPath == "/" || urlPath.empty()) ? "index.html" : urlPath;
    if (!rel.empty() && rel.front() == '/') rel.erase(0, 1);
    if (rel.find("..") != std::string::npos || rel.find('\\') != std::string::npos || rel.find(':') != std::string::npos) {
        return JsonError(403, "PATH_TRAVERSAL", "Invalid static file path");
    }

    std::error_code ec;
    auto canonRoot = std::filesystem::weakly_canonical(staticUiRoot_, ec);
    auto target = std::filesystem::weakly_canonical(canonRoot / std::filesystem::u8path(rel), ec);
    auto rootStr = canonRoot.generic_u8string();
    auto targetStr = target.generic_u8string();
    while (rootStr.size() > 1 && rootStr.back() == '/') rootStr.pop_back();
    bool insideRoot = !ec && targetStr.size() > rootStr.size()
                      && targetStr.compare(0, rootStr.size(), rootStr) == 0
                      && (rootStr.back() == '/' || targetStr[rootStr.size()] == '/');
    if (!insideRoot) {
        return JsonError(403, "PATH_ESCAPE", "Static path escapes UI root");
    }
    if (!std::filesystem::exists(target, ec) || !std::filesystem::is_regular_file(target, ec)) {
        return JsonError(404, "NOT_FOUND", "Static resource not found");
    }
    std::ifstream ifs(target, std::ios::binary);
    if (!ifs.is_open()) {
        return JsonError(500, "READ_ERROR", "Failed reading static resource");
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    HttpResponse resp;
    resp.statusCode = 200;
    resp.contentType = StaticMimeType(target);
    resp.body = oss.str();
    resp.extraHeaders["Cache-Control"] = "no-store";
    return resp;
}

void LoopbackHttpServer::handleClient(uintptr_t sockVal) {
    SOCKET client = static_cast<SOCKET>(sockVal);
    DWORD rcvTimeout = 30000;
    ::setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcvTimeout), sizeof(rcvTimeout));

    std::string raw;
    char buf[8192];
    size_t hdrEnd = std::string::npos;
    size_t contentLength = 0;
    static constexpr size_t kMaxRequestBytes = 32 * 1024 * 1024;  // 32 MB cap

    while (true) {
        int n = ::recv(client, buf, sizeof(buf), 0);
        if (n <= 0) break;
        raw.append(buf, static_cast<size_t>(n));
        if (raw.size() > kMaxRequestBytes) {
            auto resp = JsonError(413, "PAYLOAD_TOO_LARGE", "Request body exceeds 32 MB limit");
            std::ostringstream oss;
            oss << "HTTP/1.1 413 Payload Too Large\r\nContent-Type: " << resp.contentType
                << "\r\nContent-Length: " << resp.body.size() << "\r\nConnection: close\r\n\r\n" << resp.body;
            std::string wire = oss.str();
            ::send(client, wire.data(), static_cast<int>(wire.size()), 0);
            ::closesocket(client);
            return;
        }
        if (hdrEnd == std::string::npos) {
            hdrEnd = raw.find("\r\n\r\n");
            if (hdrEnd != std::string::npos) {
                std::string hdrPart = raw.substr(0, hdrEnd);
                std::istringstream iss(hdrPart);
                std::string line;
                std::getline(iss, line);  // request line
                while (std::getline(iss, line)) {
                    auto colon = line.find(':');
                    if (colon != std::string::npos) {
                        std::string k = LowerAscii(Trim(line.substr(0, colon)));
                        if (k == "content-length") {
                            contentLength = static_cast<size_t>(std::strtoull(Trim(line.substr(colon + 1)).c_str(), nullptr, 10));
                        }
                    }
                }
                if (contentLength > kMaxRequestBytes || hdrEnd + 4 + contentLength > kMaxRequestBytes) {
                    auto resp = JsonError(413, "PAYLOAD_TOO_LARGE", "Request body exceeds 32 MB limit");
                    std::ostringstream oss;
                    oss << "HTTP/1.1 413 Payload Too Large\r\nContent-Type: " << resp.contentType
                        << "\r\nContent-Length: " << resp.body.size() << "\r\nConnection: close\r\n\r\n" << resp.body;
                    std::string wire = oss.str();
                    ::send(client, wire.data(), static_cast<int>(wire.size()), 0);
                    ::closesocket(client);
                    return;
                }
            }
        }
        if (hdrEnd != std::string::npos && raw.size() >= hdrEnd + 4 + contentLength) {
            break;
        }
    }

    if (hdrEnd == std::string::npos) {
        ::closesocket(client);
        return;
    }
    if (raw.size() < hdrEnd + 4 + contentLength) {
        auto resp = JsonError(400, "TRUNCATED_BODY", "Request body truncated before Content-Length bytes received");
        std::ostringstream oss;
        oss << "HTTP/1.1 400 Bad Request\r\nContent-Type: " << resp.contentType
            << "\r\nContent-Length: " << resp.body.size() << "\r\nConnection: close\r\n\r\n" << resp.body;
        std::string wire = oss.str();
        ::send(client, wire.data(), static_cast<int>(wire.size()), 0);
        ::closesocket(client);
        return;
    }

    HttpRequest req;
    std::string hdrPart = raw.substr(0, hdrEnd);
    std::istringstream iss(hdrPart);
    std::string reqLine;
    std::getline(iss, reqLine);
    if (!reqLine.empty() && reqLine.back() == '\r') reqLine.pop_back();
    {
        std::istringstream rl(reqLine);
        rl >> req.method >> req.rawTarget;
    }
    auto qpos = req.rawTarget.find('?');
    if (qpos == std::string::npos) {
        req.path = UrlDecode(req.rawTarget, false);
    } else {
        req.path = UrlDecode(req.rawTarget.substr(0, qpos), false);
        std::string qs = req.rawTarget.substr(qpos + 1);
        size_t pos = 0;
        while (pos < qs.size()) {
            size_t amp = qs.find('&', pos);
            std::string kv = (amp == std::string::npos) ? qs.substr(pos) : qs.substr(pos, amp - pos);
            auto eq = kv.find('=');
            if (eq != std::string::npos) {
                req.query[UrlDecode(kv.substr(0, eq), true)] = UrlDecode(kv.substr(eq + 1), true);
            } else if (!kv.empty()) {
                req.query[UrlDecode(kv, true)] = "";
            }
            if (amp == std::string::npos) break;
            pos = amp + 1;
        }
    }

    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto colon = line.find(':');
        if (colon != std::string::npos) {
            req.headers[LowerAscii(Trim(line.substr(0, colon)))] = Trim(line.substr(colon + 1));
        }
    }
    req.body = raw.substr(hdrEnd + 4, contentLength);

    HttpResponse resp;
    std::string secReason;
    if (!validateHostAndOrigin(req, secReason)) {
        resp = JsonError(403, "FORBIDDEN_ORIGIN", secReason);
    } else if (req.method == "OPTIONS") {
        resp.statusCode = 204;
        resp.body.clear();
    } else if (req.path.rfind("/api/", 0) == 0) {
        if (req.path != "/api/v1/health" && !validateAuthToken(req)) {
            resp = JsonError(401, "UNAUTHORIZED", "Missing or invalid X-RPA-Token");
        } else if (apiHandler_) {
            resp = apiHandler_(req);
        } else {
            resp = JsonError(404, "NO_HANDLER", "API handler not registered");
        }
    } else if (req.method == "GET") {
        resp = serveStaticFile(req.path);
    } else {
        resp = JsonError(405, "METHOD_NOT_ALLOWED", "Method not allowed");
    }

    // Security headers on every response.
    std::ostringstream oss;
    oss << "HTTP/1.1 " << resp.statusCode << " " << StatusReason(resp.statusCode) << "\r\n"
        << "Content-Type: " << resp.contentType << "\r\n"
        << "Content-Length: " << resp.body.size() << "\r\n"
        << "X-Content-Type-Options: nosniff\r\n"
        << "X-Frame-Options: DENY\r\n"
        << "Referrer-Policy: no-referrer\r\n";
    if (auto oit = req.headers.find("origin"); oit != req.headers.end() && secReason.empty()) {
        oss << "Access-Control-Allow-Origin: " << oit->second << "\r\n"
            << "Access-Control-Allow-Headers: Content-Type, X-RPA-Token, Authorization\r\n"
            << "Access-Control-Allow-Methods: GET, POST, PUT, DELETE, OPTIONS\r\n";
    }
    for (const auto& kv : resp.extraHeaders) {
        oss << kv.first << ": " << kv.second << "\r\n";
    }
    oss << "Connection: close\r\n\r\n";

    std::string headerBytes = oss.str();
    ::send(client, headerBytes.data(), static_cast<int>(headerBytes.size()), 0);
    size_t sent = 0;
    while (sent < resp.body.size()) {
        int n = ::send(client, resp.body.data() + sent, static_cast<int>(resp.body.size() - sent), 0);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
    ::closesocket(client);
}

}  // namespace rpa::win
