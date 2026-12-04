#include "app/api_router.h"
#include "app/version.h"
#include "core/json.h"
#include "core/relay_engine.h"
#include "platform/windows/http_server.h"
#include "platform/windows/win_util.h"

#include <windows.h>

#include <atomic>
#include <csignal>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::atomic<bool> gStopServe{false};

BOOL WINAPI ConsoleCtrlHandler(DWORD ctrlType) {
    if (ctrlType == CTRL_C_EVENT || ctrlType == CTRL_BREAK_EVENT || ctrlType == CTRL_CLOSE_EVENT) {
        gStopServe.store(true);
        return TRUE;
    }
    return FALSE;
}

void PrintUsage() {
    std::cout
        << "Reverse Proxy All (RPA) CLI v" << rpa::kAppVersion << " (" << rpa::kProtocolVersion << ")\n"
        << "Usage: rpa <command> [args...]\n\n"
        << "Commands:\n"
        << "  status                     Show active sessions, pending turns, and server status\n"
        << "  get [turn_id]              Print prompt text for active or specified turn\n"
        << "  copy [turn_id]             Copy prompt text to Windows clipboard\n"
        << "  paste [turn_id] [--file F] Submit reply from clipboard, stdin ('--stdin'), or file\n"
        << "  validate [turn_id]         Show validation details & retry prompt if needed\n"
        << "  import <turn_id> <file>    Import a downloaded response file into turn artifacts dir\n"
        << "  rescan [turn_id]           Rescan turn artifacts directory\n"
        << "  full [session_id]          Switch session to Full Sync mode & rebuild prompt\n"
        << "  delta [session_id]         Switch session to Delta mode\n"
        << "  checkpoint [session_id]    Switch session to Checkpoint mode\n"
        << "  new-chat [session_id]      Switch to a new web AI conversation (auto Full Sync)\n"
        << "  cancel [turn_id]           Cancel pending wait on turn\n"
        << "  resume                     List persisted resumable sessions and active turns\n"
        << "  profiles                   List configured Web AI profiles\n"
        << "  serve [--port N]           Run headless local loopback server (no GUI required)\n";
}

bool RequireServer(const std::filesystem::path& dataDir, rpa::win::RuntimeEndpointInfo& ep) {
    std::string err;
    if (!rpa::win::ReadRuntimeEndpoint(dataDir, ep, &err)) {
        std::cerr << "[RPA] " << err << "\n"
                  << "Run 'rpa serve' first for CLI/headless mode, or use the embedded DSH Desktop plugin.\n";
        return false;
    }
    return true;
}

std::string ResolveActiveTurnId(const rpa::win::RuntimeEndpointInfo& ep, const std::string& explicitId) {
    if (!explicitId.empty()) return explicitId;
    auto resp = rpa::win::SendLocalHttpRequest(ep.port, "GET", "/api/v1/dashboard", ep.token);
    rpa::Json j;
    if (resp.statusCode == 200 && rpa::Json::Parse(resp.body, j)) {
        if (const auto* active = j.get("active_turns"); active && active->isArray() && !active->asArray().empty()) {
            return active->asArray()[0].getString("turn_id");
        }
    }
    return "";
}

std::string ResolveActiveSessionId(const rpa::win::RuntimeEndpointInfo& ep, const std::string& explicitId) {
    if (!explicitId.empty()) return explicitId;
    auto resp = rpa::win::SendLocalHttpRequest(ep.port, "GET", "/api/v1/dashboard", ep.token);
    rpa::Json j;
    if (resp.statusCode == 200 && rpa::Json::Parse(resp.body, j)) {
        if (const auto* active = j.get("active_turns"); active && active->isArray() && !active->asArray().empty()) {
            return active->asArray()[0].getString("session_id");
        }
        if (const auto* sess = j.get("sessions"); sess && sess->isArray() && !sess->asArray().empty()) {
            return sess->asArray()[0].getString("session_id");
        }
    }
    return "";
}

}  // namespace

int main(int argc, char** argv) {
    ::SetConsoleOutputCP(CP_UTF8);
    ::SetConsoleCP(CP_UTF8);

    if (argc < 2) {
        PrintUsage();
        return 0;
    }

    std::string cmd = argv[1];
    std::filesystem::path dataDir = rpa::win::GetDefaultDataDir();

    if (cmd == "--version" || cmd == "-v") {
        std::cout << rpa::kAppName << " " << rpa::kAppVersion << " (" << rpa::kProtocolVersion << ")\n";
        return 0;
    }
    if (cmd == "--help" || cmd == "-h" || cmd == "help") {
        PrintUsage();
        return 0;
    }

    // Headless daemon mode (works without GUI / WebView2!)
    if (cmd == "serve") {
        uint16_t port = 18423;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--port" && i + 1 < argc) port = static_cast<uint16_t>(std::atoi(argv[++i]));
            else if (a == "--data-dir" && i + 1 < argc) dataDir = std::filesystem::u8path(argv[++i]);
        }
        ::SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);

        rpa::RelayEngine engine;
        std::string err;
        if (!engine.init(dataDir, &err)) {
            std::cerr << "[RPA] Engine init failed: " << err << "\n";
            return 1;
        }
        auto uiDir = rpa::win::GetExeDirectory() / L"ui";
        std::string token = rpa::win::GenerateCryptoRandomHex(32);
        rpa::app::ApiRouter router(engine);
        rpa::win::LoopbackHttpServer server;
        if (!server.start(port, token, uiDir,
                          [&router](const rpa::win::HttpRequest& req) { return router.handle(req); }, &err)) {
            std::cerr << "[RPA] Loopback server failed: " << err << "\n";
            return 1;
        }
        uint32_t pid = ::GetCurrentProcessId();
        rpa::win::WriteRuntimeEndpoint(dataDir, {server.port(), token, pid, rpa::kAppVersion});

        std::cout << "[RPA] Headless server listening on http://127.0.0.1:" << server.port() << "\n"
                  << "[RPA] Browser fallback panel URL: http://127.0.0.1:" << server.port()
                  << "/index.html?token=" << token << "\n"
                  << "[RPA] Press Ctrl+C to stop cleanly.\n" << std::flush;

        while (!gStopServe.load()) {
            ::Sleep(150);
        }
        rpa::win::RemoveRuntimeEndpointIfOwned(dataDir, pid);
        server.stop();
        engine.shutdown();
        return 0;
    }

    rpa::win::RuntimeEndpointInfo ep;
    if (!RequireServer(dataDir, ep)) return 1;

    if (cmd == "status" || cmd == "resume") {
        auto resp = rpa::win::SendLocalHttpRequest(ep.port, "GET", "/api/v1/dashboard", ep.token);
        if (resp.statusCode != 200) {
            std::cerr << "[RPA] Request failed (" << resp.statusCode << "): " << resp.error << " " << resp.body << "\n";
            return 1;
        }
        rpa::Json j;
        if (!rpa::Json::Parse(resp.body, j)) {
            std::cout << resp.body << "\n";
            return 0;
        }
        std::cout << "RPA v" << j.getString("version") << " | Loopback 127.0.0.1:" << ep.port << "\n";
        const auto* active = j.get("active_turns");
        std::cout << "Active turns: " << (active ? active->size() : 0) << "\n";
        if (active && active->isArray()) {
            for (const auto& t : active->asArray()) {
                std::cout << "  - turn_id=" << t.getString("turn_id")
                          << " session=" << t.getString("session_id")
                          << " turn=#" << t.getInt("turn_number")
                          << " status=" << t.getString("status")
                          << " mode=" << t.getString("sync_mode")
                          << " nonce=" << t.getString("request_nonce") << "\n";
            }
        }
        const auto* sessions = j.get("sessions");
        std::cout << "Persisted sessions: " << (sessions ? sessions->size() : 0) << "\n";
        if (sessions && sessions->isArray()) {
            for (const auto& s : sessions->asArray()) {
                std::cout << "  * " << s.getString("session_id")
                          << " [" << s.getString("host_type") << "] profile=" << s.getString("profile_id")
                          << " turn=" << s.getInt("current_turn")
                          << " mode=" << s.getString("context_mode") << "\n";
            }
        }
        return 0;
    }

    if (cmd == "profiles") {
        auto resp = rpa::win::SendLocalHttpRequest(ep.port, "GET", "/api/v1/profiles", ep.token);
        std::cout << resp.body << "\n";
        return resp.statusCode == 200 ? 0 : 1;
    }

    if (cmd == "get" || cmd == "copy") {
        std::string tid = ResolveActiveTurnId(ep, argc >= 3 ? argv[2] : "");
        if (tid.empty()) {
            std::cerr << "[RPA] No active turn found.\n";
            return 1;
        }
        auto resp = rpa::win::SendLocalHttpRequest(ep.port, "GET", "/api/v1/turns/" + tid, ep.token);
        rpa::Json j;
        if (resp.statusCode != 200 || !rpa::Json::Parse(resp.body, j)) {
            std::cerr << "[RPA] Failed fetching turn: " << resp.body << "\n";
            return 1;
        }
        std::string prompt = j.get("turn") ? j.get("turn")->getString("prompt_text") : "";
        if (cmd == "copy") {
            std::string cerr;
            if (!rpa::win::WriteClipboardUtf8(prompt, &cerr)) {
                std::cerr << "[RPA] Clipboard write failed: " << cerr << "\n";
                return 1;
            }
            std::cout << "[RPA] Copied turn " << tid << " prompt (" << prompt.size() << " bytes) to clipboard.\n";
        } else {
            std::cout << prompt << "\n";
        }
        return 0;
    }

    if (cmd == "paste") {
        std::string explicitId;
        std::string filePath;
        bool useStdin = false;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--file" && i + 1 < argc) filePath = argv[++i];
            else if (a == "--stdin") useStdin = true;
            else if (explicitId.empty()) explicitId = a;
        }
        std::string tid = ResolveActiveTurnId(ep, explicitId);
        if (tid.empty()) {
            std::cerr << "[RPA] No active turn found.\n";
            return 1;
        }
        std::string text;
        if (!filePath.empty()) {
            std::ifstream ifs(std::filesystem::u8path(filePath), std::ios::binary);
            if (!ifs.is_open()) {
                std::cerr << "[RPA] Cannot open file: " << filePath << "\n";
                return 1;
            }
            std::ostringstream oss;
            oss << ifs.rdbuf();
            text = oss.str();
        } else if (useStdin) {
            std::ostringstream oss;
            oss << std::cin.rdbuf();
            text = oss.str();
        } else {
            std::string cerr;
            if (!rpa::win::ReadClipboardUtf8(text, &cerr)) {
                std::cerr << "[RPA] Clipboard read failed: " << cerr << "\n";
                return 1;
            }
        }
        rpa::Json body = rpa::Json::MakeObject();
        body["raw_text"] = text;
        auto resp = rpa::win::SendLocalHttpRequest(ep.port, "POST", "/api/v1/turns/" + tid + "/reply", ep.token, body.dump());
        std::cout << resp.body << "\n";
        return resp.statusCode == 200 ? 0 : 1;
    }

    if (cmd == "validate") {
        std::string tid = ResolveActiveTurnId(ep, argc >= 3 ? argv[2] : "");
        if (tid.empty()) { std::cerr << "[RPA] No active turn.\n"; return 1; }
        auto resp = rpa::win::SendLocalHttpRequest(ep.port, "GET", "/api/v1/turns/" + tid, ep.token);
        std::cout << resp.body << "\n";
        return resp.statusCode == 200 ? 0 : 1;
    }

    if (cmd == "import") {
        if (argc < 4) {
            std::cerr << "Usage: rpa import <turn_id> <file_path>\n";
            return 1;
        }
        rpa::Json body = rpa::Json::MakeObject();
        body["source_path"] = argv[3];
        auto resp = rpa::win::SendLocalHttpRequest(ep.port, "POST", "/api/v1/turns/" + std::string(argv[2]) + "/import-file", ep.token, body.dump());
        std::cout << resp.body << "\n";
        return resp.statusCode == 200 ? 0 : 1;
    }

    if (cmd == "rescan") {
        std::string tid = ResolveActiveTurnId(ep, argc >= 3 ? argv[2] : "");
        if (tid.empty()) { std::cerr << "[RPA] No active turn.\n"; return 1; }
        auto resp = rpa::win::SendLocalHttpRequest(ep.port, "POST", "/api/v1/turns/" + tid + "/rescan", ep.token, "{}");
        std::cout << resp.body << "\n";
        return resp.statusCode == 200 ? 0 : 1;
    }

    if (cmd == "full" || cmd == "delta" || cmd == "checkpoint") {
        std::string sid = ResolveActiveSessionId(ep, argc >= 3 ? argv[2] : "");
        if (sid.empty()) { std::cerr << "[RPA] No session found.\n"; return 1; }
        rpa::Json body = rpa::Json::MakeObject();
        body["mode"] = cmd;
        auto resp = rpa::win::SendLocalHttpRequest(ep.port, "POST", "/api/v1/sessions/" + sid + "/context-mode", ep.token, body.dump());
        std::cout << resp.body << "\n";
        return resp.statusCode == 200 ? 0 : 1;
    }

    if (cmd == "new-chat") {
        std::string sid = ResolveActiveSessionId(ep, argc >= 3 ? argv[2] : "");
        if (sid.empty()) { std::cerr << "[RPA] No session found.\n"; return 1; }
        auto resp = rpa::win::SendLocalHttpRequest(ep.port, "POST", "/api/v1/sessions/" + sid + "/new-web-chat", ep.token, "{}");
        std::cout << resp.body << "\n";
        return resp.statusCode == 200 ? 0 : 1;
    }

    if (cmd == "cancel") {
        std::string tid = ResolveActiveTurnId(ep, argc >= 3 ? argv[2] : "");
        if (tid.empty()) { std::cerr << "[RPA] No active turn found.\n"; return 1; }
        rpa::Json body = rpa::Json::MakeObject();
        body["reason"] = "Cancelled via RPA CLI";
        auto resp = rpa::win::SendLocalHttpRequest(ep.port, "POST", "/api/v1/turns/" + tid + "/cancel", ep.token, body.dump());
        std::cout << resp.body << "\n";
        return resp.statusCode == 200 ? 0 : 1;
    }

    std::cerr << "[RPA] Unknown command: " << cmd << "\n";
    PrintUsage();
    return 1;
}
