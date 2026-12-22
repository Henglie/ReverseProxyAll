#include "app/api_router.h"

#include "app/version.h"
#include "core/json.h"
#include "platform/windows/win_util.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>

namespace rpa::app {

namespace {

win::HttpResponse JsonOk(const Json& payload, int code = 200) {
    return {code, "application/json; charset=utf-8", payload.dump(), {}};
}

win::HttpResponse JsonErr(int code, const std::string& errCode, const std::string& msg) {
    Json j = Json::MakeObject();
    j["ok"] = false;
    j["error_code"] = errCode;
    j["error"] = msg;
    return {code, "application/json; charset=utf-8", j.dump(), {}};
}

bool UrlDecodeSegment(const std::string& raw, std::string& out) {
    out.clear();
    out.reserve(raw.size());
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < raw.size(); ++i) {
        char ch = raw[i];
        if (ch == '%') {
            if (i + 2 >= raw.size()) return false;
            int h1 = hex(raw[i + 1]), h2 = hex(raw[i + 2]);
            if (h1 < 0 || h2 < 0) return false;
            ch = static_cast<char>((h1 << 4) | h2);
            i += 2;
        }
        if (static_cast<unsigned char>(ch) < 0x20 || ch == 0x7F) return false;
        out.push_back(ch);
    }
    return true;
}

bool SplitAndDecodePath(const std::string& p, std::vector<std::string>& out) {
    out.clear();
    size_t i = 0;
    while (i < p.size()) {
        while (i < p.size() && p[i] == '/') ++i;
        if (i >= p.size()) break;
        size_t j = p.find('/', i);
        std::string rawSeg = (j == std::string::npos) ? p.substr(i) : p.substr(i, j - i);
        std::string decoded;
        if (!UrlDecodeSegment(rawSeg, decoded)) return false;
        out.push_back(std::move(decoded));
        if (j == std::string::npos) break;
        i = j + 1;
    }
    return true;
}

}  // namespace

ApiRouter::ApiRouter(RelayEngine& engine) : engine_(engine) {}

ApiRouter::~ApiRouter() {
    stopWatcher();
}

void ApiRouter::stopWatcher() {
    std::lock_guard<std::mutex> lk(watchMu_);
    watcher_.stop();
    watchedTurnId_.clear();
}

void ApiRouter::stopWatchingTurnIfMatched(const std::string& turnId) {
    if (turnId.empty()) return;
    std::lock_guard<std::mutex> lk(watchMu_);
    if (watchedTurnId_ == turnId) {
        watcher_.stop();
        watchedTurnId_.clear();
    }
}

void ApiRouter::watchActiveTurnArtifacts(const std::string& turnId) {
    if (turnId.empty()) return;
    std::lock_guard<std::mutex> lk(watchMu_);
    if (turnId == watchedTurnId_ && watcher_.isActive()) return;
    auto artDir = engine_.getTurnArtifactsDir(turnId);
    if (artDir.empty()) return;
    watchedTurnId_ = turnId;
    watcher_.watch(artDir, [this, turnId]() {
        auto r = engine_.rescanTurnArtifacts(turnId);
        if (r.turn.status != "WAITING_ARTIFACTS") {
            // Do not call stopWatcher() synchronously from the watcher's own thread (would deadlock join);
            // rescanTurnArtifacts is a no-op once committed/terminal, and watcher stops on next turn/shutdown.
        }
    });
}

win::HttpResponse ApiRouter::handle(const win::HttpRequest& req) {
    std::vector<std::string> segs;
    if (!SplitAndDecodePath(req.path, segs)) {
        return JsonErr(400, "INVALID_PATH", "Malformed percent-encoding or control byte in API path");
    }
    if (segs.size() < 3 || segs[0] != "api" || segs[1] != "v1") {
        return JsonErr(404, "NOT_FOUND", "Unknown API route: " + req.path);
    }

    // GET /api/v1/health
    if (req.method == "GET" && segs.size() == 3 && segs[2] == "health") {
        Json j = Json::MakeObject();
        j["ok"] = true;
        j["app"] = kAppName;
        j["version"] = kAppVersion;
        j["protocol"] = kProtocolVersion;
        return JsonOk(j);
    }

    // GET /api/v1/models (for DSH / host adapter listModels())
    if (req.method == "GET" && segs.size() == 3 && segs[2] == "models") {
        Json j = Json::MakeObject();
        j["ok"] = true;
        Json arr = Json::MakeArray();
        for (const auto& p : engine_.listProfiles()) {
            Json m = Json::MakeObject();
            m["id"] = p.id;
            m["name"] = p.displayName;
            if (p.id == "rpa-smart" || p.repairMode == "smart") {
                m["description"] = "反代一切 · 智能路由模式（小模型负责只读侦察、协议转译与指令落地，核心决策交网页端大模型）";
            } else if (p.inputMode == InputMode::PlainText) {
                m["description"] = "反代一切 · 纯文本复制粘贴模式，兼容任意网页版 AI";
            } else if (p.inputMode == InputMode::LimitedFiles) {
                m["description"] = "反代一切 · 有限多文件模式（最多 " + std::to_string(p.maxFiles) + " 附件，自动聚合溢出文本）";
            } else {
                m["description"] = "反代一切 · 无压缩 ZIP Store 整包上传模式";
            }
            m["context_window"] = p.contextWindowEstimate;
            m["max_output_tokens"] = p.maxOutputTokens;
            Json mods = Json::MakeArray();
            mods.push("text");
            if (p.supportsImages) mods.push("image");
            m["input_modalities"] = std::move(mods);
            arr.push(std::move(m));
        }
        j["models"] = std::move(arr);
        return JsonOk(j);
    }

    // GET /api/v1/dashboard
    if (req.method == "GET" && segs.size() == 3 && segs[2] == "dashboard") {
        Json j = engine_.getDashboardState();
        j["ok"] = true;
        j["version"] = kAppVersion;
        j["app_name"] = kAppName;
        return JsonOk(j);
    }

    // POST /api/v1/host/turns
    if (req.method == "POST" && segs.size() == 4 && segs[2] == "host" && segs[3] == "turns") {
        Json body;
        std::string parseErr;
        if (!Json::Parse(req.body, body, &parseErr)) {
            return JsonErr(400, "INVALID_JSON", parseErr);
        }
        HostTurnRequest hreq;
        std::string reqErr;
        if (!HostTurnRequest::FromJson(body, hreq, &reqErr)) {
            return JsonErr(400, "INVALID_REQUEST", reqErr);
        }
        std::string createErr;
        TurnRecord turn = engine_.createHostTurn(hreq, &createErr);
        if (!createErr.empty() || turn.turnId.empty()) {
            return JsonErr(500, "STORE_ERROR", createErr.empty() ? "Failed creating host turn" : createErr);
        }
        Json out = Json::MakeObject();
        out["ok"] = true;
        out["turn"] = turn.toJson(true);
        return JsonOk(out, 201);
    }

    // GET /api/v1/host/turns/<turnId>/poll?waitMs=20000
    if (req.method == "GET" && segs.size() == 6 && segs[2] == "host" && segs[3] == "turns" && segs[5] == "poll") {
        int waitMs = 20000;
        if (auto it = req.query.find("waitMs"); it != req.query.end()) {
            const std::string& rawW = it->second;
            if (rawW.empty()) {
                return JsonErr(400, "INVALID_QUERY", "waitMs must be a non-negative integer");
            }
            char* endp = nullptr;
            errno = 0;
            long long parsed = std::strtoll(rawW.c_str(), &endp, 10);
            if (errno != 0 || !endp || *endp != '\0') {
                return JsonErr(400, "INVALID_QUERY", "waitMs must be a valid integer");
            }
            waitMs = static_cast<int>(std::clamp<long long>(parsed, 0, 25000));
        }
        auto turnOpt = engine_.pollTurn(segs[4], waitMs);
        if (!turnOpt.has_value()) {
            return JsonErr(404, "TURN_NOT_FOUND", "Turn not found");
        }
        Json out = Json::MakeObject();
        out["ok"] = true;
        out["turn"] = turnOpt->toJson(true);
        return JsonOk(out);
    }

    // POST /api/v1/host/turns/<turnId>/dispatched
    if (req.method == "POST" && segs.size() == 6 && segs[2] == "host" && segs[3] == "turns" && segs[5] == "dispatched") {
        Json body;
        bool isFinal = false;
        if (Json::Parse(req.body, body) && body.isObject()) {
            isFinal = body.getBool("is_final", false);
        }
        bool ok = engine_.markTurnDispatched(segs[4], isFinal);
        if (!ok) return JsonErr(404, "TURN_NOT_FOUND", "Turn not found");
        stopWatchingTurnIfMatched(segs[4]);
        Json out = Json::MakeObject();
        out["ok"] = true;
        return JsonOk(out);
    }

    // POST /api/v1/host/turns/<turnId>/cancel  OR  POST /api/v1/turns/<turnId>/cancel
    if (req.method == "POST"
        && ((segs.size() == 6 && segs[2] == "host" && segs[3] == "turns" && segs[5] == "cancel")
            || (segs.size() == 5 && segs[2] == "turns" && segs[4] == "cancel"))) {
        std::string turnId = (segs[2] == "host") ? segs[4] : segs[3];
        std::string reason = "Cancelled";
        Json body;
        if (Json::Parse(req.body, body) && body.isObject()) {
            reason = body.getString("reason", reason);
        }
        if (!engine_.cancelTurn(turnId, reason)) {
            return JsonErr(404, "TURN_NOT_FOUND", "Turn not found");
        }
        stopWatchingTurnIfMatched(turnId);
        Json out = Json::MakeObject();
        out["ok"] = true;
        return JsonOk(out);
    }

    // GET /api/v1/sessions
    if (req.method == "GET" && segs.size() == 3 && segs[2] == "sessions") {
        Json out = Json::MakeObject();
        out["ok"] = true;
        Json arr = Json::MakeArray();
        for (const auto& s : engine_.listSessions(100)) arr.push(s.toJson());
        out["sessions"] = std::move(arr);
        return JsonOk(out);
    }

    // GET /api/v1/sessions/<sid>/turns
    if (req.method == "GET" && segs.size() == 5 && segs[2] == "sessions" && segs[4] == "turns") {
        auto sOpt = engine_.getSession(segs[3]);
        if (!sOpt.has_value()) return JsonErr(404, "SESSION_NOT_FOUND", "Session not found");
        Json out = Json::MakeObject();
        out["ok"] = true;
        out["session"] = sOpt->toJson();
        Json arr = Json::MakeArray();
        for (const auto& t : engine_.listSessionTurns(segs[3])) arr.push(t.toJson(true));
        out["turns"] = std::move(arr);
        return JsonOk(out);
    }

    // POST /api/v1/sessions/<sid>/context-mode
    if (req.method == "POST" && segs.size() == 5 && segs[2] == "sessions" && segs[4] == "context-mode") {
        Json body;
        if (!Json::Parse(req.body, body) || !body.isObject()) {
            return JsonErr(400, "INVALID_JSON", "Expected JSON object with 'mode'");
        }
        bool modeOk = false;
        ContextSyncMode mode = ContextSyncModeFromString(body.getString("mode"), &modeOk);
        if (!modeOk) return JsonErr(400, "INVALID_MODE", "Mode must be delta | full | checkpoint");
        std::string err;
        if (!engine_.switchSessionContextMode(segs[3], mode, &err)) {
            return JsonErr(404, "SESSION_ERROR", err);
        }
        Json out = Json::MakeObject();
        out["ok"] = true;
        return JsonOk(out);
    }

    // POST /api/v1/sessions/<sid>/protocol-format
    if (req.method == "POST" && segs.size() == 5 && segs[2] == "sessions" && segs[4] == "protocol-format") {
        Json body;
        if (!Json::Parse(req.body, body) || !body.isObject()) {
            return JsonErr(400, "INVALID_JSON", "Expected JSON object with 'format'");
        }
        bool fmtOk = false;
        ProtocolFormat fmt = ProtocolFormatFromString(body.getString("format"), &fmtOk);
        if (!fmtOk) return JsonErr(400, "INVALID_PROTOCOL_FORMAT", "Format must be md | json");
        std::string err;
        if (!engine_.switchSessionProtocolFormat(segs[3], fmt, &err)) {
            return JsonErr(404, "SESSION_ERROR", err);
        }
        Json out = Json::MakeObject();
        out["ok"] = true;
        out["protocol_format"] = ProtocolFormatToString(fmt);
        return JsonOk(out);
    }

    // POST /api/v1/sessions/<sid>/new-web-chat
    if (req.method == "POST" && segs.size() == 5 && segs[2] == "sessions" && segs[4] == "new-web-chat") {
        std::string err;
        if (!engine_.switchSessionNewWebChat(segs[3], &err)) {
            return JsonErr(404, "SESSION_ERROR", err);
        }
        Json out = Json::MakeObject();
        out["ok"] = true;
        return JsonOk(out);
    }

    // POST /api/v1/sessions/<sid>/profile
    if (req.method == "POST" && segs.size() == 5 && segs[2] == "sessions" && segs[4] == "profile") {
        Json body;
        if (!Json::Parse(req.body, body) || !body.isObject()) {
            return JsonErr(400, "INVALID_JSON", "Expected JSON object with 'profile_id'");
        }
        std::string err;
        if (!engine_.switchSessionProfile(segs[3], body.getString("profile_id"), &err)) {
            return JsonErr(400, "SWITCH_PROFILE_FAILED", err);
        }
        Json out = Json::MakeObject();
        out["ok"] = true;
        return JsonOk(out);
    }

    // GET /api/v1/turns/<turnId>
    if (req.method == "GET" && segs.size() == 4 && segs[2] == "turns") {
        auto tOpt = engine_.getTurn(segs[3]);
        if (!tOpt.has_value()) return JsonErr(404, "TURN_NOT_FOUND", "Turn not found");
        Json out = Json::MakeObject();
        out["ok"] = true;
        out["turn"] = tOpt->toJson(true);
        return JsonOk(out);
    }

    // POST /api/v1/turns/<turnId>/approve-export
    if (req.method == "POST" && segs.size() == 5 && segs[2] == "turns" && segs[4] == "approve-export") {
        if (!engine_.approveExport(segs[3])) return JsonErr(404, "TURN_NOT_FOUND", "Turn not found");
        Json out = Json::MakeObject();
        out["ok"] = true;
        return JsonOk(out);
    }

    // POST /api/v1/turns/<turnId>/reply
    if (req.method == "POST" && segs.size() == 5 && segs[2] == "turns" && segs[4] == "reply") {
        Json body;
        if (!Json::Parse(req.body, body) || !body.isObject()) {
            return JsonErr(400, "INVALID_JSON", "Expected JSON object with 'raw_text'");
        }
        const Json* rawField = body.get("raw_text");
        if (!rawField || !rawField->isString()) {
            return JsonErr(400, "INVALID_REQUEST", "Expected string field 'raw_text'");
        }
        auto res = engine_.submitUserReply(segs[3], rawField->asString());
        if (res.turn.status == "WAITING_ARTIFACTS") {
            watchActiveTurnArtifacts(segs[3]);
        } else {
            stopWatchingTurnIfMatched(segs[3]);
        }
        int statusCode = 200;
        if (!res.ok) {
            if (res.errorCode == "TURN_NOT_FOUND") statusCode = 404;
            else if (res.errorCode == "DUPLICATE_SUBMISSION" || res.errorCode == "TURN_CANCELLED") statusCode = 409;
            else statusCode = 422;
        }
        return JsonOk(res.toJson(), statusCode);
    }

    // POST /api/v1/turns/<turnId>/rescan
    if (req.method == "POST" && segs.size() == 5 && segs[2] == "turns" && segs[4] == "rescan") {
        auto res = engine_.rescanTurnArtifacts(segs[3]);
        if (res.turn.status == "WAITING_ARTIFACTS") {
            watchActiveTurnArtifacts(segs[3]);
        } else {
            stopWatchingTurnIfMatched(segs[3]);
        }
        int statusCode = res.ok ? 200 : (res.errorCode == "TURN_NOT_FOUND" ? 404 : 422);
        return JsonOk(res.toJson(), statusCode);
    }

    // POST /api/v1/turns/<turnId>/import-file
    if (req.method == "POST" && segs.size() == 5 && segs[2] == "turns" && segs[4] == "import-file") {
        Json body;
        if (!Json::Parse(req.body, body) || !body.isObject()) {
            return JsonErr(400, "INVALID_JSON", "Expected JSON object with 'source_path'");
        }
        std::filesystem::path saved;
        std::string err;
        if (!engine_.importTurnArtifactFile(segs[3], std::filesystem::u8path(body.getString("source_path")), saved, &err)) {
            return JsonErr(400, "IMPORT_FAILED", err);
        }
        Json out = Json::MakeObject();
        out["ok"] = true;
        out["saved_path"] = saved.generic_u8string();
        return JsonOk(out);
    }

    // POST /api/v1/turns/<turnId>/open-request-dir
    if (req.method == "POST" && segs.size() == 5 && segs[2] == "turns" && segs[4] == "open-request-dir") {
        auto dir = engine_.getTurnRequestDir(segs[3]);
        if (dir.empty()) return JsonErr(404, "TURN_NOT_FOUND", "Turn not found");
        bool ok = win::OpenFolderInExplorer(dir);
        Json out = Json::MakeObject();
        out["ok"] = ok;
        out["path"] = dir.generic_u8string();
        return JsonOk(out);
    }

    // POST /api/v1/turns/<turnId>/open-artifacts-dir
    if (req.method == "POST" && segs.size() == 5 && segs[2] == "turns" && segs[4] == "open-artifacts-dir") {
        auto dir = engine_.getTurnArtifactsDir(segs[3]);
        if (dir.empty()) return JsonErr(404, "TURN_NOT_FOUND", "Turn not found");
        bool ok = win::OpenFolderInExplorer(dir);
        Json out = Json::MakeObject();
        out["ok"] = ok;
        out["path"] = dir.generic_u8string();
        return JsonOk(out);
    }

    // GET / POST / DELETE /api/v1/profiles
    if (segs.size() == 3 && segs[2] == "profiles") {
        if (req.method == "GET") {
            Json out = Json::MakeObject();
            out["ok"] = true;
            Json arr = Json::MakeArray();
            for (const auto& p : engine_.listProfiles()) arr.push(p.toJson());
            out["profiles"] = std::move(arr);
            return JsonOk(out);
        }
        if (req.method == "POST") {
            Json body;
            std::string parseErr;
            if (!Json::Parse(req.body, body, &parseErr)) return JsonErr(400, "INVALID_JSON", parseErr);
            WebProfile prof;
            std::string err;
            if (!WebProfile::FromJson(body, prof, &err)) return JsonErr(400, "INVALID_PROFILE", err);
            if (!engine_.upsertProfile(prof, &err)) return JsonErr(500, "STORE_ERROR", err);
            Json out = Json::MakeObject();
            out["ok"] = true;
            out["profile"] = prof.toJson();
            return JsonOk(out);
        }
    }
    if (req.method == "DELETE" && segs.size() == 4 && segs[2] == "profiles") {
        std::string err;
        if (!engine_.deleteProfile(segs[3], &err)) return JsonErr(400, "DELETE_FAILED", err);
        Json out = Json::MakeObject();
        out["ok"] = true;
        return JsonOk(out);
    }

    // GET / POST /api/v1/settings
    if (segs.size() == 3 && segs[2] == "settings") {
        if (req.method == "GET") {
            Json out = Json::MakeObject();
            out["ok"] = true;
            out["settings"] = engine_.getSettings();
            return JsonOk(out);
        }
        if (req.method == "POST") {
            Json body;
            std::string parseErr;
            if (!Json::Parse(req.body, body, &parseErr) || !body.isObject()) {
                return JsonErr(400, "INVALID_JSON", "Expected settings JSON object");
            }
            for (const auto& kv : body.asObject()) {
                if (kv.first == "protocol_format") {
                    bool fmtOk = false;
                    if (!kv.second.isString() || (ProtocolFormatFromString(kv.second.asString(), &fmtOk), !fmtOk)) {
                        return JsonErr(400, "INVALID_SETTING", "protocol_format must be 'md' or 'json'");
                    }
                } else if (kv.first == "language") {
                    if (!kv.second.isString() || (kv.second.asString() != "zh" && kv.second.asString() != "en")) {
                        return JsonErr(400, "INVALID_SETTING", "language must be 'zh' or 'en'");
                    }
                } else if (kv.first == "theme_mode") {
                    if (!kv.second.isString()
                        || (kv.second.asString() != "system" && kv.second.asString() != "light" && kv.second.asString() != "dark")) {
                        return JsonErr(400, "INVALID_SETTING", "theme_mode must be 'system', 'light', or 'dark'");
                    }
                } else if (kv.first == "auto_read_clipboard") {
                    const bool okBool = kv.second.isBool()
                                        || (kv.second.isString()
                                            && (kv.second.asString() == "true" || kv.second.asString() == "false"));
                    if (!okBool) {
                        return JsonErr(400, "INVALID_SETTING", "auto_read_clipboard must be boolean");
                    }
                }
            }
            engine_.updateSettings(body);
            Json out = Json::MakeObject();
            out["ok"] = true;
            out["settings"] = engine_.getSettings();
            return JsonOk(out);
        }
    }

    // GET /api/v1/audit
    if (req.method == "GET" && segs.size() == 3 && segs[2] == "audit") {
        std::string sid;
        if (auto it = req.query.find("sessionId"); it != req.query.end()) sid = it->second;
        Json out = Json::MakeObject();
        out["ok"] = true;
        Json arr = Json::MakeArray();
        for (const auto& a : engine_.listAuditLogs(sid, 100)) arr.push(a.toJson());
        out["logs"] = std::move(arr);
        return JsonOk(out);
    }

    // POST /api/v1/clipboard/copy
    if (req.method == "POST" && segs.size() == 4 && segs[2] == "clipboard" && segs[3] == "copy") {
        Json body;
        if (!Json::Parse(req.body, body) || !body.isObject()) {
            return JsonErr(400, "INVALID_JSON", "Expected JSON object with 'text'");
        }
        const Json* textField = body.get("text");
        if (!textField || !textField->isString()) {
            return JsonErr(400, "INVALID_REQUEST", "Expected string field 'text'");
        }
        std::string err;
        if (!win::WriteClipboardUtf8(textField->asString(), &err)) {
            return JsonErr(500, "CLIPBOARD_ERROR", err);
        }
        Json out = Json::MakeObject();
        out["ok"] = true;
        return JsonOk(out);
    }

    // GET /api/v1/clipboard/read (explicit user click; never auto-submits!)
    if (req.method == "GET" && segs.size() == 4 && segs[2] == "clipboard" && segs[3] == "read") {
        bool isAuto = (req.query.count("auto") && req.query.at("auto") == "1");
        if (isAuto) {
            auto settings = engine_.getSettings();
            if (settings.getString("auto_read_clipboard", "false") != "true") {
                return JsonErr(403, "CLIPBOARD_AUTO_DISABLED", "Automatic clipboard reading is disabled by security policy.");
            }
        }
        std::string text, err;
        if (!win::ReadClipboardUtf8(text, &err)) {
            return JsonErr(500, "CLIPBOARD_ERROR", err);
        }
        Json out = Json::MakeObject();
        out["ok"] = true;
        out["text"] = text;
        return JsonOk(out);
    }

    return JsonErr(404, "NOT_FOUND", "Unknown API route: " + req.path);
}

}  // namespace rpa::app
