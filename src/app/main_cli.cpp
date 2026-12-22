#include "app/api_router.h"
#include "app/version.h"
#include "core/json.h"
#include "core/relay_engine.h"
#include "platform/windows/http_server.h"
#include "platform/windows/win_util.h"

#include <windows.h>
#include <fcntl.h>
#include <io.h>

#include <atomic>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::atomic<bool> gStopServe{false};
HANDLE gCleanupDoneEvent = nullptr;

BOOL WINAPI ConsoleCtrlHandler(DWORD ctrlType) {
    if (ctrlType == CTRL_C_EVENT || ctrlType == CTRL_BREAK_EVENT
        || ctrlType == CTRL_CLOSE_EVENT || ctrlType == CTRL_SHUTDOWN_EVENT) {
        gStopServe.store(true);
        if ((ctrlType == CTRL_CLOSE_EVENT || ctrlType == CTRL_SHUTDOWN_EVENT) && gCleanupDoneEvent) {
            // Wait up to 3s so main() can cleanly remove runtime.json and close SQLite before Windows kills process.
            ::WaitForSingleObject(gCleanupDoneEvent, 3000);
        }
        return TRUE;
    }
    return FALSE;
}

std::string UrlEncodeSegment(const std::string& seg) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(seg.size());
    for (unsigned char c : seg) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

bool IsHumanWaitingStatus(const std::string& st) {
    return st == "WAITING_USER_REPLY" || st == "EXPORT_READY" || st == "NEED_REPAIR"
           || st == "WAITING_ARTIFACTS" || st == "NEED_APPROVAL";
}

int EmitHttpResponseAndExitCode(const rpa::win::LocalHttpResponse& resp) {
    if (resp.statusCode == 0) {
        std::cerr << "[RPA] Request failed: " << (resp.error.empty() ? "connection error" : resp.error) << "\n";
        return 1;
    }
    std::cout << resp.body << "\n";
    return resp.statusCode == 200 ? 0 : 1;
}

void PrintUsage() {
    std::cout
        << "RPA CLI v" << rpa::kAppVersion << " (" << rpa::kProtocolVersion << ")\n"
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
        << "  format <json|md> [sid]     Switch session protocol format (json or md) & rebuild prompt\n"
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

std::string ResolveActiveTurnId(const rpa::win::RuntimeEndpointInfo& ep,
                                const std::string& explicitId,
                                std::string* connErrOut = nullptr) {
    if (!explicitId.empty()) return explicitId;
    auto resp = rpa::win::SendLocalHttpRequest(ep.port, "GET", "/api/v1/dashboard", ep.token);
    if (resp.statusCode == 0) {
        if (connErrOut) *connErrOut = resp.error;
        return "";
    }
    rpa::Json j;
    if (resp.statusCode == 200 && rpa::Json::Parse(resp.body, j)) {
        if (const auto* active = j.get("active_turns"); active && active->isArray() && !active->asArray().empty()) {
            // Prefer human-waiting turns over already-dispatched READY/HOST_EXECUTING turns.
            for (const auto& t : active->asArray()) {
                if (IsHumanWaitingStatus(t.getString("status"))) {
                    return t.getString("turn_id");
                }
            }
            return active->asArray()[0].getString("turn_id");
        }
    }
    return "";
}

std::string ResolveActiveSessionId(const rpa::win::RuntimeEndpointInfo& ep,
                                   const std::string& explicitId,
                                   std::string* connErrOut = nullptr) {
    if (!explicitId.empty()) return explicitId;
    auto resp = rpa::win::SendLocalHttpRequest(ep.port, "GET", "/api/v1/dashboard", ep.token);
    if (resp.statusCode == 0) {
        if (connErrOut) *connErrOut = resp.error;
        return "";
    }
    rpa::Json j;
    if (resp.statusCode == 200 && rpa::Json::Parse(resp.body, j)) {
        if (const auto* active = j.get("active_turns"); active && active->isArray() && !active->asArray().empty()) {
            for (const auto& t : active->asArray()) {
                if (IsHumanWaitingStatus(t.getString("status"))) {
                    return t.getString("session_id");
                }
            }
            return active->asArray()[0].getString("session_id");
        }
        if (const auto* sess = j.get("sessions"); sess && sess->isArray() && !sess->asArray().empty()) {
            return sess->asArray()[0].getString("session_id");
        }
    }
    return "";
}

}  // namespace

int wmain(int argc, wchar_t** wargv) {
    ::SetConsoleOutputCP(CP_UTF8);
    ::SetConsoleCP(CP_UTF8);

    std::vector<std::string> args;
    args.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        args.push_back(rpa::win::WideToUtf8(wargv[i] ? wargv[i] : L""));
    }

    if (argc < 2) {
        PrintUsage();
        return 0;
    }

    const std::string& cmd = args[1];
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
            const std::string& a = args[i];
            if (a == "--port") {
                if (i + 1 >= argc) {
                    std::cerr << "[RPA] Missing value after --port\n";
                    return 1;
                }
                const std::string& rawPort = args[++i];
                char* endp = nullptr;
                errno = 0;
                long long parsed = std::strtoll(rawPort.c_str(), &endp, 10);
                if (rawPort.empty() || errno != 0 || !endp || *endp != '\0' || parsed < 0 || parsed > 65535) {
                    std::cerr << "[RPA] Invalid --port value (expected 0..65535): " << rawPort << "\n";
                    return 1;
                }
                port = static_cast<uint16_t>(parsed);
            } else if (a == "--data-dir") {
                if (i + 1 >= argc) {
                    std::cerr << "[RPA] Missing path after --data-dir\n";
                    return 1;
                }
                dataDir = std::filesystem::path(wargv[++i]);
            } else {
                std::cerr << "[RPA] Unknown serve option: " << a << "\n";
                return 1;
            }
        }
        gCleanupDoneEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ::SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);

        rpa::RelayEngine engine;
        std::string err;
        if (!engine.init(dataDir, &err)) {
            std::cerr << "[RPA] Engine init failed: " << err << "\n";
            if (gCleanupDoneEvent) ::CloseHandle(gCleanupDoneEvent);
            return 1;
        }
        auto uiDir = rpa::win::GetExeDirectory() / L"ui";
        std::string token = rpa::win::GenerateCryptoRandomHex(32);
        rpa::app::ApiRouter router(engine);
        rpa::win::LoopbackHttpServer server;
        if (!server.start(port, token, uiDir,
                          [&router](const rpa::win::HttpRequest& req) { return router.handle(req); }, &err)) {
            std::cerr << "[RPA] Loopback server failed: " << err << "\n";
            if (gCleanupDoneEvent) ::CloseHandle(gCleanupDoneEvent);
            return 1;
        }
        uint32_t pid = ::GetCurrentProcessId();
        std::string epErr;
        if (!rpa::win::WriteRuntimeEndpoint(dataDir, {server.port(), token, pid, rpa::kAppVersion}, &epErr)) {
            std::cerr << "[RPA] Warning: failed writing runtime.json: " << epErr << "\n";
        }

        std::cout << "[RPA] Headless server listening on http://127.0.0.1:" << server.port() << "\n"
                  << "[RPA] Runtime endpoint written to: " << (dataDir / L"runtime.json").generic_u8string() << "\n"
                  << "[RPA] Press Ctrl+C to stop cleanly.\n" << std::flush;

        while (!gStopServe.load()) {
            ::Sleep(150);
        }
        rpa::win::RemoveRuntimeEndpointIfOwned(dataDir, pid);
        server.stop();
        router.stopWatcher();
        engine.shutdown();
        if (gCleanupDoneEvent) {
            ::SetEvent(gCleanupDoneEvent);
            ::CloseHandle(gCleanupDoneEvent);
            gCleanupDoneEvent = nullptr;
        }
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
                          << " proto=" << t.getString("protocol_format", "json")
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
                          << " mode=" << s.getString("context_mode")
                          << " proto=" << s.getString("protocol_format", "json") << "\n";
            }
        }
        return 0;
    }

    if (cmd == "profiles") {
        auto resp = rpa::win::SendLocalHttpRequest(ep.port, "GET", "/api/v1/profiles", ep.token);
        return EmitHttpResponseAndExitCode(resp);
    }

    if (cmd == "get" || cmd == "copy") {
        std::string connErr;
        std::string tid = ResolveActiveTurnId(ep, argc >= 3 ? args[2] : "", &connErr);
        if (tid.empty()) {
            std::cerr << "[RPA] " << (connErr.empty() ? "No active turn found." : ("Server unreachable: " + connErr)) << "\n";
            return 1;
        }
        auto resp = rpa::win::SendLocalHttpRequest(ep.port, "GET", "/api/v1/turns/" + UrlEncodeSegment(tid), ep.token);
        rpa::Json j;
        if (resp.statusCode != 200 || !rpa::Json::Parse(resp.body, j)) {
            std::cerr << "[RPA] Failed fetching turn: " << (resp.statusCode == 0 ? resp.error : resp.body) << "\n";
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
        std::filesystem::path filePath;
        bool hasFile = false;
        bool useStdin = false;
        for (int i = 2; i < argc; ++i) {
            const std::string& a = args[i];
            if (a == "--file") {
                if (i + 1 >= argc) {
                    std::cerr << "[RPA] Missing path after --file\n";
                    return 1;
                }
                filePath = std::filesystem::path(wargv[++i]);
                hasFile = true;
            } else if (a == "--stdin") {
                useStdin = true;
            } else if (!a.empty() && a[0] == '-') {
                std::cerr << "[RPA] Unknown paste option: " << a << "\n";
                return 1;
            } else if (explicitId.empty()) {
                explicitId = a;
            } else {
                std::cerr << "[RPA] Unexpected extra argument: " << a << "\n";
                return 1;
            }
        }
        std::string connErr;
        std::string tid = ResolveActiveTurnId(ep, explicitId, &connErr);
        if (tid.empty()) {
            std::cerr << "[RPA] " << (connErr.empty() ? "No active turn found." : ("Server unreachable: " + connErr)) << "\n";
            return 1;
        }
        std::string text;
        if (hasFile) {
            std::ifstream ifs(filePath, std::ios::binary);
            if (!ifs.is_open()) {
                std::cerr << "[RPA] Cannot open file: " << filePath.generic_u8string() << "\n";
                return 1;
            }
            std::ostringstream oss;
            oss << ifs.rdbuf();
            text = oss.str();
        } else if (useStdin) {
            ::_setmode(::_fileno(stdin), _O_BINARY);
            std::ostringstream oss;
            oss << std::cin.rdbuf();
            text = oss.str();
        } else {
            std::string cerr;
            if (!rpa::win::ReadClipboardUtf8(text, &cerr)) {
                std::cerr << "[RPA] Clipboard read failed: " << cerr << "\n";
                return 1;
            }
            if (text.empty()) {
                std::cerr << "[RPA] Clipboard has no text content; aborting paste to avoid corrupting active turn.\n";
                return 1;
            }
        }
        rpa::Json body = rpa::Json::MakeObject();
        body["raw_text"] = text;
        auto resp = rpa::win::SendLocalHttpRequest(
            ep.port, "POST", "/api/v1/turns/" + UrlEncodeSegment(tid) + "/reply", ep.token, body.dump());
        return EmitHttpResponseAndExitCode(resp);
    }

    if (cmd == "validate") {
        std::string connErr;
        std::string tid = ResolveActiveTurnId(ep, argc >= 3 ? args[2] : "", &connErr);
        if (tid.empty()) {
            std::cerr << "[RPA] " << (connErr.empty() ? "No active turn." : ("Server unreachable: " + connErr)) << "\n";
            return 1;
        }
        auto resp = rpa::win::SendLocalHttpRequest(ep.port, "GET", "/api/v1/turns/" + UrlEncodeSegment(tid), ep.token);
        return EmitHttpResponseAndExitCode(resp);
    }

    if (cmd == "import") {
        if (argc < 4) {
            std::cerr << "Usage: rpa import <turn_id> <file_path>\n";
            return 1;
        }
        rpa::Json body = rpa::Json::MakeObject();
        body["source_path"] = args[3];
        auto resp = rpa::win::SendLocalHttpRequest(
            ep.port, "POST", "/api/v1/turns/" + UrlEncodeSegment(args[2]) + "/import-file", ep.token, body.dump());
        return EmitHttpResponseAndExitCode(resp);
    }

    if (cmd == "rescan") {
        std::string connErr;
        std::string tid = ResolveActiveTurnId(ep, argc >= 3 ? args[2] : "", &connErr);
        if (tid.empty()) {
            std::cerr << "[RPA] " << (connErr.empty() ? "No active turn." : ("Server unreachable: " + connErr)) << "\n";
            return 1;
        }
        auto resp = rpa::win::SendLocalHttpRequest(
            ep.port, "POST", "/api/v1/turns/" + UrlEncodeSegment(tid) + "/rescan", ep.token, "{}");
        return EmitHttpResponseAndExitCode(resp);
    }

    if (cmd == "full" || cmd == "delta" || cmd == "checkpoint") {
        std::string connErr;
        std::string sid = ResolveActiveSessionId(ep, argc >= 3 ? args[2] : "", &connErr);
        if (sid.empty()) {
            std::cerr << "[RPA] " << (connErr.empty() ? "No session found." : ("Server unreachable: " + connErr)) << "\n";
            return 1;
        }
        rpa::Json body = rpa::Json::MakeObject();
        body["mode"] = cmd;
        auto resp = rpa::win::SendLocalHttpRequest(
            ep.port, "POST", "/api/v1/sessions/" + UrlEncodeSegment(sid) + "/context-mode", ep.token, body.dump());
        return EmitHttpResponseAndExitCode(resp);
    }

    if (cmd == "format") {
        if (argc < 3) {
            std::cerr << "Usage: rpa format <md|json> [session_id]\n";
            return 1;
        }
        const std::string& fmt = args[2];
        std::string connErr;
        std::string sid = ResolveActiveSessionId(ep, argc >= 4 ? args[3] : "", &connErr);
        if (sid.empty()) {
            std::cerr << "[RPA] " << (connErr.empty() ? "No session found." : ("Server unreachable: " + connErr)) << "\n";
            return 1;
        }
        rpa::Json body = rpa::Json::MakeObject();
        body["format"] = fmt;
        auto resp = rpa::win::SendLocalHttpRequest(
            ep.port, "POST", "/api/v1/sessions/" + UrlEncodeSegment(sid) + "/protocol-format", ep.token, body.dump());
        return EmitHttpResponseAndExitCode(resp);
    }

    if (cmd == "new-chat") {
        std::string connErr;
        std::string sid = ResolveActiveSessionId(ep, argc >= 3 ? args[2] : "", &connErr);
        if (sid.empty()) {
            std::cerr << "[RPA] " << (connErr.empty() ? "No session found." : ("Server unreachable: " + connErr)) << "\n";
            return 1;
        }
        auto resp = rpa::win::SendLocalHttpRequest(
            ep.port, "POST", "/api/v1/sessions/" + UrlEncodeSegment(sid) + "/new-web-chat", ep.token, "{}");
        return EmitHttpResponseAndExitCode(resp);
    }

    if (cmd == "cancel") {
        std::string connErr;
        std::string tid = ResolveActiveTurnId(ep, argc >= 3 ? args[2] : "", &connErr);
        if (tid.empty()) {
            std::cerr << "[RPA] " << (connErr.empty() ? "No active turn found." : ("Server unreachable: " + connErr)) << "\n";
            return 1;
        }
        rpa::Json body = rpa::Json::MakeObject();
        body["reason"] = "Cancelled via RPA CLI";
        auto resp = rpa::win::SendLocalHttpRequest(
            ep.port, "POST", "/api/v1/turns/" + UrlEncodeSegment(tid) + "/cancel", ep.token, body.dump());
        return EmitHttpResponseAndExitCode(resp);
    }

    std::cerr << "[RPA] Unknown command: " << cmd << "\n";
    PrintUsage();
    return 1;
}
