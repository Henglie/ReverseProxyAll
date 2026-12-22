#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace rpa::win {

struct HttpRequest {
    std::string method;
    std::string rawTarget;
    std::string path;
    std::map<std::string, std::string> query;
    std::map<std::string, std::string> headers;  // lowercase keys
    std::string body;
};

struct HttpResponse {
    int statusCode = 200;
    std::string contentType = "application/json; charset=utf-8";
    std::string body;
    std::map<std::string, std::string> extraHeaders;
};

// Loopback-only (127.0.0.1) authenticated HTTP/1.1 server with strict Host/Origin validation.
class LoopbackHttpServer {
public:
    using Handler = std::function<HttpResponse(const HttpRequest&)>;

    LoopbackHttpServer() = default;
    ~LoopbackHttpServer();
    LoopbackHttpServer(const LoopbackHttpServer&) = delete;
    LoopbackHttpServer& operator=(const LoopbackHttpServer&) = delete;

    // Starts listening strictly on 127.0.0.1:<preferredPort> (if preferredPort==0 or busy, picks ephemeral port).
    bool start(uint16_t preferredPort,
               const std::string& authToken,
               const std::filesystem::path& staticUiRoot,
               Handler apiHandler,
               std::string* err = nullptr);

    void stop();

    uint16_t port() const { return port_.load(); }
    const std::string& authToken() const { return authToken_; }
    bool isRunning() const { return running_.load(); }

private:
    void acceptLoop();
    void handleClient(uintptr_t sockVal);
    bool validateHostAndOrigin(const HttpRequest& req, std::string& reason) const;
    bool validateAuthToken(const HttpRequest& req) const;
    HttpResponse serveStaticFile(const std::string& urlPath) const;

    std::atomic<uintptr_t> listenSock_{static_cast<uintptr_t>(~0ULL)};
    std::atomic<uint16_t> port_{0};
    std::atomic<bool> running_{false};
    std::string authToken_;
    std::filesystem::path staticUiRoot_;
    Handler apiHandler_;
    std::thread acceptThread_;
    std::mutex clientsMu_;
    std::condition_variable clientsCv_;
    std::set<uintptr_t> activeClientSocks_;
    size_t activeClientThreads_ = 0;
    bool wsaInitialized_ = false;
};

}  // namespace rpa::win
