#include "core/relay_engine.h"

#include "core/security_policy.h"
#include "core/sha256.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <set>

namespace rpa {

namespace {

bool IsTerminalOrReadyForHost(const std::string& status) {
    return status == "READY" || status == "DISPATCHING" || status == "HOST_EXECUTING"
           || status == "COMPLETED" || status == "CANCELLED" || status == "FAILED" || status == "DESYNCED";
}

bool IsWaitingForHuman(const std::string& status) {
    return status == "EXPORT_READY" || status == "WAITING_USER_REPLY"
           || status == "NEED_REPAIR" || status == "WAITING_ARTIFACTS" || status == "NEED_APPROVAL";
}

std::vector<std::string> CollectSafeTopLevelWorkspaceEntries(const std::filesystem::path& wsRoot) {
    std::vector<std::string> out;
    if (wsRoot.empty()) return out;
    std::error_code ec;
    if (!std::filesystem::exists(wsRoot, ec) || !std::filesystem::is_directory(wsRoot, ec)) return out;

    static const std::set<std::string> kSkipDirs = {
        ".git", "node_modules", "build", "dist", "out", "__pycache__", ".venv", "venv", ".idea", ".vscode"
    };

    std::error_code itEc;
    auto it = std::filesystem::directory_iterator(
        wsRoot, std::filesystem::directory_options::skip_permission_denied, itEc);
    const auto endIt = std::filesystem::directory_iterator();
    while (!itEc && it != endIt) {
        const auto& entry = *it;
        std::string name = entry.path().filename().u8string();
        if (!name.empty() && name[0] != '.') {
            std::error_code entryEc;
            bool isDir = entry.is_directory(entryEc);
            if (!entryEc && isDir) {
                if (kSkipDirs.count(name) == 0) {
                    out.push_back(name + "/");
                }
            } else if (!entryEc && entry.is_regular_file(entryEc) && !entryEc) {
                auto dec = SecurityPolicy::EvaluateExportPath(wsRoot, entry.path(), false, false);
                if (dec.allowed) {
                    out.push_back(name);
                }
            }
            if (out.size() >= 30) break;
        }
        it.increment(itEc);
        if (itEc) {
            itEc.clear();
            break;
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string NormalizeBuiltInProfileId(const std::string& id) {
    if (id == "web-ai-text") return "rpa-text";
    if (id == "web-ai-limited-files") return "rpa-files";
    if (id == "web-ai-zip-bundle") return "rpa-zip";
    return id;
}

ProtocolFormat ResolveProfileProtocolFormat(const WebProfile& prof, const std::string& globalDefault) {
    if (prof.protocolFormat == "md") return ProtocolFormat::Markdown;
    if (prof.protocolFormat == "json") return ProtocolFormat::Json;
    return ProtocolFormatFromString(globalDefault);
}

}  // namespace

bool HostTurnRequest::FromJson(const Json& j, HostTurnRequest& out, std::string* err) {
    if (!j.isObject()) {
        if (err) *err = "host turn request must be a JSON object";
        return false;
    }
    out = HostTurnRequest{};
    out.hostType = j.getString("host_type", "dsh");
    out.hostSessionId = j.getString("host_session_id");
    out.profileId = NormalizeBuiltInProfileId(j.getString("profile_id", "rpa-text"));
    out.workspaceRoot = j.getString("workspace_root");
    out.systemPrompt = j.getString("system_prompt");

    if (j.has("force_sync_mode") && j.get("force_sync_mode")->isString()) {
        bool ok = false;
        auto m = ContextSyncModeFromString(j.getString("force_sync_mode"), &ok);
        if (ok) out.forceSyncMode = m;
    }
    if (j.has("force_protocol_format") && j.get("force_protocol_format")->isString()) {
        bool ok = false;
        auto f = ProtocolFormatFromString(j.getString("force_protocol_format"), &ok);
        if (ok) out.forceProtocolFormat = f;
    }

    if (const Json* tools = j.get("tools"); tools && tools->isArray()) {
        for (const auto& tj : tools->asArray()) {
            if (!tj.isObject()) continue;
            HostToolDef td;
            td.name = tj.getString("name");
            if (td.name.empty()) continue;
            td.description = tj.getString("description");
            if (const Json* p = tj.get("parameters"); p && p->isObject()) {
                td.parametersSchema = *p;
            } else {
                td.parametersSchema = Json::MakeObject();
                td.parametersSchema["type"] = "object";
            }
            if (const Json* aliases = tj.get("aliases"); aliases && aliases->isArray()) {
                for (const auto& a : aliases->asArray()) {
                    if (a.isString() && !a.asString().empty()) td.aliases.push_back(a.asString());
                }
            }
            td.hasSideEffects = tj.getBool("has_side_effects", true);
            out.tools.push_back(std::move(td));
        }
    }

    if (const Json* msgs = j.get("messages"); msgs && msgs->isArray()) {
        for (const auto& mj : msgs->asArray()) {
            if (!mj.isObject()) continue;
            ConversationMessage m;
            m.role = mj.getString("role", "user");
            m.content = mj.getString("content");
            m.toolCallId = mj.getString("tool_call_id");
            m.toolName = mj.getString("tool_name");
            m.isError = mj.getBool("is_error", false);
            if (const Json* tc = mj.get("tool_calls"); tc && tc->isArray()) {
                m.toolCallsJson = *tc;
            }
            if (const Json* af = mj.get("attached_files"); af && af->isArray()) {
                for (const auto& f : af->asArray()) {
                    if (f.isString()) m.attachedFileRefs.push_back(f.asString());
                }
            }
            if (const Json* ai = mj.get("attached_images"); ai && ai->isArray()) {
                for (const auto& img : ai->asArray()) {
                    if (img.isString()) m.attachedImageRefs.push_back(img.asString());
                }
            }
            out.messages.push_back(std::move(m));
        }
    }

    if (const Json* ef = j.get("export_files"); ef && ef->isArray()) {
        for (const auto& fj : ef->asArray()) {
            if (!fj.isObject()) continue;
            CandidateExportFile c;
            std::string p = fj.getString("path");
            if (p.empty()) continue;
            c.sourcePath = std::filesystem::u8path(p);
            c.purpose = fj.getString("purpose", "context");
            c.priority = static_cast<int>(fj.getInt("priority", 0));
            c.explicitOutsideApproved = fj.getBool("explicit_outside_approved", false);
            c.explicitSensitiveApproved = fj.getBool("explicit_sensitive_approved", false);
            out.exportFiles.push_back(std::move(c));
        }
    }

    return true;
}

Json HostTurnRequest::toJson() const {
    Json j = Json::MakeObject();
    j["host_type"] = hostType;
    j["host_session_id"] = hostSessionId;
    j["profile_id"] = profileId;
    j["workspace_root"] = workspaceRoot;
    j["system_prompt"] = systemPrompt;

    Json tArr = Json::MakeArray();
    for (const auto& td : tools) {
        Json tj = Json::MakeObject();
        tj["name"] = td.name;
        tj["description"] = td.description;
        tj["parameters"] = td.parametersSchema;
        tj["has_side_effects"] = td.hasSideEffects;
        Json al = Json::MakeArray();
        for (const auto& a : td.aliases) al.push(a);
        tj["aliases"] = std::move(al);
        tArr.push(std::move(tj));
    }
    j["tools"] = std::move(tArr);

    Json mArr = Json::MakeArray();
    for (const auto& m : messages) {
        Json mj = Json::MakeObject();
        mj["role"] = m.role;
        mj["content"] = m.content;
        if (!m.toolCallId.empty()) mj["tool_call_id"] = m.toolCallId;
        if (!m.toolName.empty()) mj["tool_name"] = m.toolName;
        if (m.isError) mj["is_error"] = true;
        if (m.toolCallsJson.isArray()) mj["tool_calls"] = m.toolCallsJson;
        if (!m.attachedFileRefs.empty()) {
            Json a = Json::MakeArray();
            for (const auto& x : m.attachedFileRefs) a.push(x);
            mj["attached_files"] = std::move(a);
        }
        if (!m.attachedImageRefs.empty()) {
            Json a = Json::MakeArray();
            for (const auto& x : m.attachedImageRefs) a.push(x);
            mj["attached_images"] = std::move(a);
        }
        mArr.push(std::move(mj));
    }
    j["messages"] = std::move(mArr);

    Json eArr = Json::MakeArray();
    for (const auto& f : exportFiles) {
        Json fj = Json::MakeObject();
        fj["path"] = f.sourcePath.generic_u8string();
        fj["purpose"] = f.purpose;
        fj["priority"] = f.priority;
        fj["explicit_outside_approved"] = f.explicitOutsideApproved;
        fj["explicit_sensitive_approved"] = f.explicitSensitiveApproved;
        eArr.push(std::move(fj));
    }
    j["export_files"] = std::move(eArr);
    return j;
}

Json TurnSubmitResult::toJson() const {
    Json j = Json::MakeObject();
    j["ok"] = ok;
    j["error_code"] = errorCode;
    j["error_message"] = errorMessage;
    j["turn"] = turn.toJson(true);
    j["validation"] = validation.toJson();
    j["artifact_scan"] = artifactScan.toJson();
    return j;
}

RelayEngine::~RelayEngine() {
    shutdown();
}

bool RelayEngine::init(const std::filesystem::path& dataRoot, std::string* err) {
    std::lock_guard<std::mutex> lk(mu_);
    dataRoot_ = dataRoot;
    shuttingDown_ = false;
    std::error_code ec;
    std::filesystem::create_directories(dataRoot_ / "sessions", ec);

    if (!store_.open(dataRoot_ / "rpa_state.db", err)) {
        return false;
    }

    // Seed & auto-migrate built-in presets (`web-ai-*` -> `rpa-text` / `rpa-files` / `rpa-zip`).
    const std::vector<std::pair<std::string, std::string>> legacyMap = {
        {"web-ai-text", "rpa-text"},
        {"web-ai-limited-files", "rpa-files"},
        {"web-ai-zip-bundle", "rpa-zip"},
    };
    for (const auto& lm : legacyMap) {
        if (store_.getProfile(lm.first).has_value()) {
            store_.deleteProfile(lm.first);
        }
    }
    for (const auto& preset : WebProfile::DefaultPresets()) {
        if (!store_.getProfile(preset.id).has_value()) {
            store_.upsertProfile(preset);
        }
    }
    for (auto s : store_.listSessions(200)) {
        std::string norm = NormalizeBuiltInProfileId(s.profileId);
        if (norm != s.profileId) {
            s.profileId = norm;
            store_.upsertSession(s);
        }
    }

    // Seed default UI settings if absent.
    if (store_.getSetting("language").empty()) store_.setSetting("language", "zh");
    if (store_.getSetting("protocol_format").empty()) store_.setSetting("protocol_format", "json");
    if (store_.getSetting("theme_mode").empty()) store_.setSetting("theme_mode", "system");
    if (store_.getSetting("theme_seed").empty()) store_.setSetting("theme_seed", "#3f51b5");  // Indigo default (D5)
    if (store_.getSetting("auto_read_clipboard").empty()) store_.setSetting("auto_read_clipboard", "false");

    recoverPersistedState();
    return true;
}

void RelayEngine::shutdown() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        shuttingDown_ = true;
        store_.close();
    }
    cv_.notify_all();
}

void RelayEngine::recoverPersistedState() {
    // Safety invariant: NEVER auto-re-execute side-effecting turns that were mid-dispatch during a crash.
    auto active = store_.listActiveTurns();
    for (auto& t : active) {
        if (t.status == "DISPATCHING" || t.status == "HOST_EXECUTING") {
            t.status = "DESYNCED";
            t.errorCode = "INTERRUPTED_DISPATCH";
            t.errorMessage = "Process restarted while host was executing tool calls; inspect host state or trigger Full Sync before continuing.";
            t.updatedAt = CurrentIso8601Utc();
            store_.upsertTurn(t);
            Json det = Json::MakeObject();
            det["reason"] = "restart_recovery_marked_desynced";
            store_.appendAuditLog(t.sessionId, t.turnId, "RECOVERY_DESYNCED", det);
        }
    }
}

void RelayEngine::setStateChangedCallback(std::function<void()> cb) {
    std::lock_guard<std::mutex> lk(mu_);
    onStateChanged_ = std::move(cb);
}

void RelayEngine::notifyAll() {
    cv_.notify_all();
    std::function<void()> cb;
    {
        std::lock_guard<std::mutex> lk(mu_);
        cb = onStateChanged_;
    }
    if (cb) cb();
}

CheckpointSummary RelayEngine::buildLocalCheckpoint(const SessionRecord& session, const HostTurnRequest& req) {
    CheckpointSummary cp;
    // Derive strictly from local authoritative message/turn log, never model guesses.
    auto safeUtf8Prefix = [](const std::string& s, size_t maxBytes) -> std::string {
        if (s.size() <= maxBytes) return s;
        size_t len = maxBytes;
        while (len > 0 && (static_cast<unsigned char>(s[len]) & 0xC0) == 0x80) --len;
        return s.substr(0, len);
    };
    for (const auto& m : req.messages) {
        if (m.role == "user" && !m.content.empty()) {
            cp.originalGoal = m.content.size() > 600 ? (safeUtf8Prefix(m.content, 597) + "...") : m.content;
            break;
        }
    }
    auto turns = store_.listSessionTurns(session.sessionId);
    for (const auto& t : turns) {
        if (t.committed && t.parsedResponseJson.isObject()) {
            if (const Json* calls = t.parsedResponseJson.get("calls"); calls && calls->isArray()) {
                for (const auto& c : calls->asArray()) {
                    std::string cname = c.getString("name");
                    cp.completedActions.push_back("Turn " + std::to_string(t.turnNumber) + ": tool " + cname + " (" + c.getString("id") + ")");
                    if (const Json* args = c.get("arguments"); args && args->isObject()) {
                        std::string fp = args->getString("filePath", args->getString("path"));
                        if (!fp.empty() && (cname.find("write") != std::string::npos || cname.find("edit") != std::string::npos)) {
                            cp.modifiedFiles.push_back(fp);
                        }
                    }
                }
            }
        }
        if (!t.errorMessage.empty() && t.status != "COMPLETED" && t.status != "READY") {
            cp.unresolvedIssues.push_back("Turn " + std::to_string(t.turnNumber) + ": " + t.errorMessage);
        }
    }
    for (const auto& m : req.messages) {
        if (m.role == "tool" && m.isError) {
            cp.unresolvedIssues.push_back("Tool error (" + m.toolName + "): " + SummarizeLargeToolOutput(m.content, 400));
        }
    }
    cp.nextStepHint = "Continue from latest local tool outputs and verify before returning type=\"final\".";
    return cp;
}

bool RelayEngine::rebuildTurnPromptAndPackage(SessionRecord& session, TurnRecord& turn, const HostTurnRequest& req) {
    WebProfile prof = store_.getProfile(session.profileId).value_or(WebProfile::Default());
    std::string dirErr;
    ResponseImporter::EnsureTurnDirectories(dataRoot_, session.sessionId, turn.turnNumber, &dirErr);
    auto reqDir = ResponseImporter::TurnRequestDir(dataRoot_, session.sessionId, turn.turnNumber);

    ContextSyncMode effectiveSync = req.forceSyncMode.value_or(session.contextMode);
    bool isFirstInWebChat = (session.sentMessageCount == 0 || effectiveSync == ContextSyncMode::Full);
    if (isFirstInWebChat && effectiveSync == ContextSyncMode::Delta) {
        effectiveSync = ContextSyncMode::Full;
    }
    turn.syncMode = effectiveSync;
    ProtocolFormat effectiveProto = req.forceProtocolFormat.value_or(session.protocolFormat);
    turn.protocolFormat = effectiveProto;

    // Step 1: Package candidate export files (Mode A / B / C)
    PackageFilesRequest pkgReq;
    pkgReq.sessionId = session.sessionId;
    pkgReq.turnNumber = turn.turnNumber;
    pkgReq.syncMode = effectiveSync;
    pkgReq.profile = prof;
    std::error_code cwdEc;
    pkgReq.workspaceRoot = session.workspaceRoot.empty()
                               ? std::filesystem::current_path(cwdEc)
                               : std::filesystem::u8path(session.workspaceRoot);
    pkgReq.turnRequestDir = reqDir;
    pkgReq.sessionContextJson = session.toJson();
    pkgReq.candidates = req.exportFiles;
    pkgReq.previousSentHashes = store_.getSessionFileHashes(session.sessionId);

    // Build initial prompt first (without ZIP prompt circular dependency) to embed in ZIP if configured.
    PromptBuildInput pbi;
    pbi.sessionId = session.sessionId;
    pbi.turnNumber = turn.turnNumber;
    pbi.requestNonce = turn.requestNonce;
    pbi.toolManifestVersion = turn.toolManifestVersion;
    pbi.syncMode = effectiveSync;
    pbi.isFirstTurnInWebChat = isFirstInWebChat;
    pbi.profile = prof;
    pbi.hostSystemPrompt = req.systemPrompt;
    pbi.tools = req.tools;
    pbi.messages = req.messages;
    pbi.previouslySentMessageCount = static_cast<size_t>(std::max(0, session.sentMessageCount));
    pbi.checkpoint = buildLocalCheckpoint(session, req);
    pbi.language = store_.getSetting("language", "zh");
    pbi.protocolFormat = effectiveProto;
    if ((isFirstInWebChat || effectiveSync == ContextSyncMode::Full || effectiveSync == ContextSyncMode::Checkpoint)
        && !session.workspaceRoot.empty()) {
        pbi.workspaceTopEntries = CollectSafeTopLevelWorkspaceEntries(std::filesystem::u8path(session.workspaceRoot));
    }

    PackagedTurnFiles packaged;
    if (!req.exportFiles.empty()) {
        pkgReq.promptTextForZip = BuildWebPrompt(pbi);
        packaged = PackageTurnFiles(pkgReq);
        pbi.fileManifestJson = packaged.manifestJson;
        pbi.inlinedTextFilesBlock = packaged.inlinedTextBlock;
    }

    turn.promptText = BuildWebPrompt(pbi);
    turn.manifestJson = packaged.manifestJson;

    Json upArr = Json::MakeArray();
    for (const auto& p : packaged.uploadFilePaths) upArr.push(p.generic_u8string());
    turn.uploadFilesJson = std::move(upArr);

    Json warnArr = Json::MakeArray();
    for (const auto& w : packaged.warnings) warnArr.push(w);
    turn.warningsJson = std::move(warnArr);

    // Save prompt.txt into requests/turn-XXXX/prompt.txt
    std::ofstream pfs(reqDir / "prompt.txt", std::ios::binary | std::ios::trunc);
    if (pfs.is_open()) {
        pfs.write(turn.promptText.data(), static_cast<std::streamsize>(turn.promptText.size()));
    }

    // Export confirmation gate when files are exported and profile requires confirmation.
    if (!req.exportFiles.empty() && prof.requireExportConfirmation) {
        turn.status = "EXPORT_READY";
    } else {
        turn.status = "WAITING_USER_REPLY";
    }

    // NOTE: Do NOT commit session_file_hashes or session.sentMessageCount here!
    // Committing only when the turn reaches READY ensures live format/mode rebuilds
    // and turn cancellations stay 100% idempotent without duplicating history or dropping files.
    return packaged.ok;
}

TurnRecord RelayEngine::createHostTurn(const HostTurnRequest& req, std::string* err) {
    TurnRecord turn;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (shuttingDown_ || !store_.isOpen()) {
            if (err) *err = "relay engine store is not open";
            return turn;
        }
        std::string now = CurrentIso8601Utc();

        // 1. Find or create dedicated local Session bound 1-to-1 with host session.
        std::optional<SessionRecord> existing;
        if (!req.hostSessionId.empty()) {
            existing = store_.findSessionByHostId(req.hostType, req.hostSessionId);
        }

        SessionRecord session;
        std::string normalizedProfileId = NormalizeBuiltInProfileId(req.profileId);
        if (existing.has_value()) {
            session = *existing;
            if (!normalizedProfileId.empty() && store_.getProfile(normalizedProfileId).has_value()) {
                if (session.profileId != normalizedProfileId) {
                    // Switching web model/profile forces Full Sync so new model never assumes prior chat context!
                    session.profileId = normalizedProfileId;
                    WebProfile newProf = store_.getProfile(normalizedProfileId).value_or(WebProfile::Default());
                    session.protocolFormat = ResolveProfileProtocolFormat(newProf, store_.getSetting("protocol_format", "json"));
                    session.contextMode = ContextSyncMode::Full;
                    session.webChatEpoch += 1;
                    session.sentMessageCount = 0;
                    store_.clearSessionFileHashes(session.sessionId);
                }
            }
            if (!req.workspaceRoot.empty()) session.workspaceRoot = req.workspaceRoot;
        } else {
            session.sessionId = "s_" + GenerateRandomHex(4);
            session.hostType = req.hostType;
            session.hostSessionId = req.hostSessionId;
            session.profileId = store_.getProfile(normalizedProfileId).has_value()
                                    ? normalizedProfileId
                                    : (store_.listProfiles().empty() ? "rpa-text" : store_.listProfiles()[0].id);
            session.workspaceRoot = req.workspaceRoot;
            WebProfile prof = store_.getProfile(session.profileId).value_or(WebProfile::Default());
            session.contextMode = prof.defaultContextMode;
            session.protocolFormat = ResolveProfileProtocolFormat(prof, store_.getSetting("protocol_format", "json"));
            session.webChatEpoch = 1;
            session.sentMessageCount = 0;
            session.currentTurn = 0;
            session.status = "ACTIVE";
            session.createdAt = now;
        }

        session.currentTurn += 1;
        session.updatedAt = now;

        // Mark any previous dispatched/executing turns of this session as COMPLETED so they never linger in active_turns.
        for (auto prev : store_.listSessionTurns(session.sessionId)) {
            if (prev.status == "HOST_EXECUTING" || prev.status == "READY" || prev.status == "DISPATCHING") {
                prev.status = "COMPLETED";
                prev.updatedAt = now;
                store_.upsertTurn(prev);
            }
        }

        turn.turnId = session.sessionId + "_t" + std::to_string(session.currentTurn) + "_" + GenerateRandomHex(3);
        turn.sessionId = session.sessionId;
        turn.turnNumber = session.currentTurn;
        turn.requestNonce = "r_" + GenerateRandomHex(4);
        turn.toolManifestVersion = ComputeToolManifestVersion(req.tools);
        turn.status = "PREPARING";
        turn.requestJson = req.toJson();
        turn.createdAt = now;
        turn.updatedAt = now;

        rebuildTurnPromptAndPackage(session, turn, req);

        std::string sessErr, turnErr;
        if (!store_.upsertSession(session, &sessErr)) {
            if (err) *err = sessErr.empty() ? "failed persisting session" : sessErr;
            return turn;
        }
        if (!store_.upsertTurn(turn, &turnErr)) {
            if (err) *err = turnErr.empty() ? "failed persisting turn" : turnErr;
            return turn;
        }

        Json det = Json::MakeObject();
        det["turn_number"] = turn.turnNumber;
        det["sync_mode"] = ContextSyncModeToString(turn.syncMode);
        det["protocol_format"] = ProtocolFormatToString(turn.protocolFormat);
        det["status"] = turn.status;
        det["tools_count"] = static_cast<int>(req.tools.size());
        store_.appendAuditLog(session.sessionId, turn.turnId, "TURN_CREATED", det);
    }

    notifyAll();
    return turn;
}

std::optional<TurnRecord> RelayEngine::pollTurn(const std::string& turnId, int waitMs) {
    std::unique_lock<std::mutex> lk(mu_);
    if (shuttingDown_) return std::nullopt;
    auto checkReady = [&]() -> bool {
        if (shuttingDown_) return true;
        auto t = store_.getTurn(turnId);
        if (!t.has_value()) return true;
        return IsTerminalOrReadyForHost(t->status);
    };
    if (!checkReady() && waitMs > 0) {
        cv_.wait_for(lk, std::chrono::milliseconds(waitMs), checkReady);
    }
    if (shuttingDown_) return std::nullopt;
    return store_.getTurn(turnId);
}

bool RelayEngine::markTurnDispatched(const std::string& turnId, bool isFinalStop) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto opt = store_.getTurn(turnId);
        if (!opt.has_value()) return false;
        auto t = *opt;
        t.status = isFinalStop ? "COMPLETED" : "HOST_EXECUTING";
        t.updatedAt = CurrentIso8601Utc();
        ok = store_.upsertTurn(t);
        Json det = Json::MakeObject();
        det["new_status"] = t.status;
        store_.appendAuditLog(t.sessionId, t.turnId, "HOST_DISPATCHED", det);
    }
    if (ok) notifyAll();
    return ok;
}

bool RelayEngine::cancelTurn(const std::string& turnId, const std::string& reason) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto opt = store_.getTurn(turnId);
        if (!opt.has_value()) return false;
        auto t = *opt;
        if (t.status == "COMPLETED" || t.status == "CANCELLED") return true;
        t.status = "CANCELLED";
        t.errorCode = "CANCELLED";
        t.errorMessage = reason.empty() ? "Cancelled by user or host" : reason;
        t.updatedAt = CurrentIso8601Utc();
        ok = store_.upsertTurn(t);
        if (ok && !t.committed) {
            if (auto sessOpt = store_.getSession(t.sessionId); sessOpt.has_value()) {
                auto sess = *sessOpt;
                if (t.syncMode == ContextSyncMode::Full) {
                    sess.contextMode = ContextSyncMode::Full;
                    sess.sentMessageCount = 0;
                } else {
                    if (t.syncMode == ContextSyncMode::Checkpoint) {
                        sess.contextMode = ContextSyncMode::Checkpoint;
                    }
                    int restoredCount = 0;
                    for (const auto& prev : store_.listSessionTurns(t.sessionId)) {
                        if (prev.turnId != t.turnId && prev.committed && prev.requestJson.isObject()) {
                            if (const Json* msgs = prev.requestJson.get("messages"); msgs && msgs->isArray()) {
                                restoredCount = static_cast<int>(msgs->asArray().size());
                            }
                        }
                    }
                    sess.sentMessageCount = restoredCount;
                }
                sess.updatedAt = t.updatedAt;
                store_.upsertSession(sess);
            }
        }
        Json det = Json::MakeObject();
        det["reason"] = t.errorMessage;
        store_.appendAuditLog(t.sessionId, t.turnId, "TURN_CANCELLED", det);
    }
    if (ok) notifyAll();
    return ok;
}

bool RelayEngine::approveExport(const std::string& turnId) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto opt = store_.getTurn(turnId);
        if (!opt.has_value()) return false;
        auto t = *opt;
        if (t.status == "EXPORT_READY") {
            t.status = "WAITING_USER_REPLY";
            t.updatedAt = CurrentIso8601Utc();
            ok = store_.upsertTurn(t);
            store_.appendAuditLog(t.sessionId, t.turnId, "EXPORT_APPROVED", Json::MakeObject());
        } else {
            ok = true;
        }
    }
    if (ok) notifyAll();
    return ok;
}

TurnExpectation RelayEngine::buildTurnExpectation(const TurnRecord& turn) {
    TurnExpectation exp;
    exp.sessionId = turn.sessionId;
    exp.turnNumber = turn.turnNumber;
    exp.requestNonce = turn.requestNonce;
    exp.toolManifestVersion = turn.toolManifestVersion;
    exp.committedCallIds = store_.getSessionCommittedCallIds(turn.sessionId);
    exp.language = store_.getSetting("language", "zh");
    exp.protocolFormat = turn.protocolFormat;

    HostTurnRequest req;
    if (HostTurnRequest::FromJson(turn.requestJson, req)) {
        exp.tools = std::move(req.tools);
    }
    return exp;
}

TurnSubmitResult RelayEngine::submitUserReply(const std::string& turnId, const std::string& rawReplyText) {
    TurnSubmitResult res;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto opt = store_.getTurn(turnId);
        if (!opt.has_value()) {
            res.ok = false;
            res.errorCode = "TURN_NOT_FOUND";
            res.errorMessage = "Turn not found: " + turnId;
            return res;
        }
        TurnRecord t = *opt;
        res.turn = t;

        // Idempotency guard: never re-commit an already committed or terminated turn!
        if (t.committed || t.status == "READY" || t.status == "DISPATCHING" || t.status == "COMPLETED") {
            res.ok = false;
            res.errorCode = "DUPLICATE_SUBMISSION";
            res.errorMessage = "This turn has already been committed; duplicate submission blocked.";
            return res;
        }
        if (t.status == "CANCELLED") {
            res.ok = false;
            res.errorCode = "TURN_CANCELLED";
            res.errorMessage = "Cannot submit reply to a cancelled turn.";
            return res;
        }

        // Persist raw response text immediately for audit & recovery.
        auto respDir = ResponseImporter::TurnResponseDir(dataRoot_, t.sessionId, t.turnNumber);
        ResponseImporter::EnsureTurnDirectories(dataRoot_, t.sessionId, t.turnNumber);
        {
            std::ofstream rfs(respDir / "response.txt", std::ios::binary | std::ios::trunc);
            if (rfs.is_open()) {
                rfs.write(rawReplyText.data(), static_cast<std::streamsize>(rawReplyText.size()));
            }
        }

        t.rawResponse = rawReplyText;
        t.status = "VALIDATING";
        t.updatedAt = CurrentIso8601Utc();

        TurnExpectation exp = buildTurnExpectation(t);
        res.validation = ParseAndValidateRpaResponse(rawReplyText, exp);

        Json repArr = Json::MakeArray();
        for (const auto& rd : res.validation.repairs) {
            Json rj = Json::MakeObject();
            rj["rule"] = rd.rule;
            rj["detail"] = rd.detail;
            repArr.push(std::move(rj));
        }
        t.repairDiffJson = std::move(repArr);

        if (!res.validation.ok) {
            t.status = "NEED_REPAIR";
            t.errorCode = res.validation.errorCode;
            t.errorMessage = res.validation.errorMessage;
            t.retryPrompt = res.validation.retryPrompt;
            t.updatedAt = CurrentIso8601Utc();
            store_.upsertTurn(t);
            store_.appendAuditLog(t.sessionId, t.turnId, "VALIDATION_FAILED", res.validation.toJson());
            res.ok = false;
            res.errorCode = res.validation.errorCode;
            res.errorMessage = res.validation.errorMessage;
            res.turn = t;
            // Notify UI to display validation error & retry prompt.
            goto done;
        }

        // Protocol valid! Now verify declared artifacts & materialize inline_files in isolated dir.
        res.artifactScan = ResponseImporter::ScanAndValidateArtifacts(
            respDir, res.validation.envelope.artifacts, res.validation.envelope.inlineFiles);
        t.artifactsJson = res.artifactScan.toJson();
        t.parsedResponseJson = res.validation.envelope.toJson();

        if (res.artifactScan.hasSecurityError) {
            t.status = "NEED_REPAIR";
            t.errorCode = res.artifactScan.errorCode;
            t.errorMessage = res.artifactScan.errorMessage;
            t.retryPrompt = BuildValidationRetryPrompt(exp, res.artifactScan.errorCode, {res.artifactScan.errorMessage});
            t.updatedAt = CurrentIso8601Utc();
            store_.upsertTurn(t);
            store_.appendAuditLog(t.sessionId, t.turnId, "ARTIFACT_SECURITY_ERROR", res.artifactScan.toJson());
            res.ok = false;
            res.errorCode = res.artifactScan.errorCode;
            res.errorMessage = res.artifactScan.errorMessage;
            res.turn = t;
            goto done;
        }

        if (!res.artifactScan.allDeclaredPresent) {
            t.status = "WAITING_ARTIFACTS";
            t.errorCode = "MISSING_ARTIFACTS";
            t.errorMessage = "Waiting for declared response artifacts to be placed in turn artifacts directory.";
            t.retryPrompt.clear();
            t.updatedAt = CurrentIso8601Utc();
            store_.upsertTurn(t);
            store_.appendAuditLog(t.sessionId, t.turnId, "WAITING_ARTIFACTS", res.artifactScan.toJson());
            res.ok = false;
            res.errorCode = "MISSING_ARTIFACTS";
            res.errorMessage = t.errorMessage;
            res.turn = t;
            goto done;
        }

        // All checks passed! Record committed call IDs and READY turn atomically in one SQLite transaction.
        std::vector<CommittedCallInsert> callsToCommit;
        if (res.validation.envelope.type == EnvelopeType::ToolCalls) {
            std::map<std::string, bool> toolSideEffects;
            for (const auto& td : exp.tools) toolSideEffects[td.name] = td.hasSideEffects;
            for (const auto& c : res.validation.envelope.calls) {
                bool sideFx = toolSideEffects.count(c.name) ? toolSideEffects[c.name] : true;
                callsToCommit.push_back({c.id, t.sessionId, t.turnId, c.name, c.rawArgumentsJson, sideFx});
            }
        }

        t.committed = true;
        t.status = "READY";
        t.errorCode.clear();
        t.errorMessage.clear();
        t.retryPrompt.clear();
        t.updatedAt = CurrentIso8601Utc();

        std::string failedCallId;
        std::string commitErr;
        if (!store_.commitTurnWithCalls(t, callsToCommit, &failedCallId, &commitErr)) {
            t.committed = false;
            t.status = "NEED_REPAIR";
            t.errorCode = failedCallId.empty() ? "STORE_ERROR" : "DUPLICATE_CALL_ID";
            t.errorMessage = failedCallId.empty()
                                 ? ("Failed committing turn: " + commitErr)
                                 : ("Call ID already committed: " + failedCallId);
            t.updatedAt = CurrentIso8601Utc();
            store_.upsertTurn(t);
            Json dupDet = Json::MakeObject();
            if (!failedCallId.empty()) dupDet["call_id"] = failedCallId;
            dupDet["db_error"] = commitErr;
            store_.appendAuditLog(t.sessionId, t.turnId, t.errorCode, dupDet);
            res.ok = false;
            res.errorCode = t.errorCode;
            res.errorMessage = t.errorMessage;
            res.turn = t;
            goto done;
        }

        // Now that the turn is durably committed, advance session.sentMessageCount,
        // transition Full -> Delta when appropriate, and record delivered export file hashes!
        if (auto sessOpt = store_.getSession(t.sessionId); sessOpt.has_value()) {
            SessionRecord s = *sessOpt;
            if (t.requestJson.isObject()) {
                if (const Json* msgs = t.requestJson.get("messages"); msgs && msgs->isArray()) {
                    s.sentMessageCount = static_cast<int>(msgs->asArray().size());
                }
            }
            WebProfile prof = store_.getProfile(s.profileId).value_or(WebProfile::Default());
            if (s.contextMode == ContextSyncMode::Full && prof.defaultContextMode == ContextSyncMode::Delta) {
                s.contextMode = ContextSyncMode::Delta;
            }
            s.updatedAt = t.updatedAt;
            store_.upsertSession(s);
        }
        if (t.manifestJson.isObject()) {
            if (const Json* files = t.manifestJson.get("files"); files && files->isArray()) {
                for (const auto& f : files->asArray()) {
                    std::string tr = f.getString("transport");
                    std::string rp = f.getString("relative_path");
                    std::string sha = f.getString("sha256");
                    if (!rp.empty() && !sha.empty()
                        && (tr == "inline_text" || tr == "standalone_attachment"
                            || tr == "aggregated_text" || tr == "zip_store"
                            || tr == "skipped_unchanged")) {
                        store_.setSessionFileHash(t.sessionId, rp, sha);
                    }
                }
            }
        }

        Json det = Json::MakeObject();
        det["type"] = EnvelopeTypeToString(res.validation.envelope.type);
        det["calls_count"] = static_cast<int>(res.validation.envelope.calls.size());
        det["artifacts_count"] = static_cast<int>(res.artifactScan.verifiedArtifacts.size());
        det["repairs_count"] = static_cast<int>(res.validation.repairs.size());
        store_.appendAuditLog(t.sessionId, t.turnId, "TURN_READY", det);

        res.ok = true;
        res.turn = t;
    }

done:
    notifyAll();
    return res;
}

TurnSubmitResult RelayEngine::rescanTurnArtifacts(const std::string& turnId) {
    std::string rawResp;
    bool canRevalidate = false;
    bool didMutate = false;
    TurnSubmitResult directResult;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto opt = store_.getTurn(turnId);
        if (!opt.has_value()) {
            TurnSubmitResult r;
            r.ok = false;
            r.errorCode = "TURN_NOT_FOUND";
            r.errorMessage = "Turn not found";
            return r;
        }
        // Never rescan or overwrite already committed/terminal turns (preserves declared artifact metadata & stops ZIP loops).
        if (opt->committed || IsTerminalOrReadyForHost(opt->status)) {
            directResult.ok = true;
            directResult.turn = *opt;
            return directResult;
        }
        const bool artifactRepairPending =
            opt->status == "NEED_REPAIR"
            && (opt->errorCode == "ARTIFACT_HASH_MISMATCH"
                || opt->errorCode == "MISSING_ARTIFACTS"
                || opt->errorCode.rfind("ZIP_", 0) == 0);
        if ((opt->status == "WAITING_ARTIFACTS" || artifactRepairPending) && !opt->rawResponse.empty()) {
            rawResp = opt->rawResponse;
            canRevalidate = true;
        } else {
            auto respDir = ResponseImporter::TurnResponseDir(dataRoot_, opt->sessionId, opt->turnNumber);
            directResult.artifactScan = ResponseImporter::ScanAndValidateArtifacts(respDir, {});
            TurnRecord t = *opt;
            t.artifactsJson = directResult.artifactScan.toJson();
            t.updatedAt = CurrentIso8601Utc();
            store_.upsertTurn(t);
            directResult.ok = !directResult.artifactScan.hasSecurityError;
            directResult.errorCode = directResult.artifactScan.errorCode;
            directResult.errorMessage = directResult.artifactScan.errorMessage;
            directResult.turn = t;
            didMutate = true;
        }
    }
    if (canRevalidate) {
        return submitUserReply(turnId, rawResp);
    }
    if (didMutate) {
        notifyAll();
    }
    return directResult;
}

bool RelayEngine::importTurnArtifactFile(const std::string& turnId,
                                         const std::filesystem::path& sourceFile,
                                         std::filesystem::path& outSavedPath,
                                         std::string* err) {
    std::filesystem::path artDir;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto opt = store_.getTurn(turnId);
        if (!opt.has_value()) {
            if (err) *err = "turn not found";
            return false;
        }
        artDir = ResponseImporter::TurnArtifactsDir(dataRoot_, opt->sessionId, opt->turnNumber);
    }
    if (!ResponseImporter::ImportExternalFile(artDir, sourceFile, outSavedPath, err)) {
        return false;
    }
    rescanTurnArtifacts(turnId);
    return true;
}

bool RelayEngine::switchSessionContextMode(const std::string& sessionId, ContextSyncMode mode, std::string* err) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto sOpt = store_.getSession(sessionId);
        if (!sOpt.has_value()) {
            if (err) *err = "session not found";
            return false;
        }
        SessionRecord s = *sOpt;
        s.contextMode = mode;
        s.updatedAt = CurrentIso8601Utc();
        if (mode == ContextSyncMode::Full) {
            s.sentMessageCount = 0;
            store_.clearSessionFileHashes(s.sessionId);
        }
        // Rebuild latest waiting turn prompt if any.
        auto turns = store_.listSessionTurns(sessionId);
        if (!turns.empty() && IsWaitingForHuman(turns.back().status)) {
            TurnRecord t = turns.back();
            HostTurnRequest req;
            if (HostTurnRequest::FromJson(t.requestJson, req)) {
                req.forceSyncMode = mode;
                rebuildTurnPromptAndPackage(s, t, req);
                t.errorCode.clear();
                t.errorMessage.clear();
                t.retryPrompt.clear();
                t.artifactsJson = Json::MakeObject();
                t.parsedResponseJson = Json::MakeObject();
                t.updatedAt = CurrentIso8601Utc();
                store_.upsertTurn(t);
            }
        }
        ok = store_.upsertSession(s, err);
        Json det = Json::MakeObject();
        det["context_mode"] = ContextSyncModeToString(mode);
        store_.appendAuditLog(sessionId, "", "CONTEXT_MODE_SWITCHED", det);
    }
    if (ok) notifyAll();
    return ok;
}

bool RelayEngine::switchSessionProtocolFormat(const std::string& sessionId, ProtocolFormat format, std::string* err) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto sOpt = store_.getSession(sessionId);
        if (!sOpt.has_value()) {
            if (err) *err = "session not found";
            return false;
        }
        SessionRecord s = *sOpt;
        s.protocolFormat = format;
        s.updatedAt = CurrentIso8601Utc();

        // Rebuild latest waiting turn prompt immediately in the newly selected protocol format.
        auto turns = store_.listSessionTurns(sessionId);
        if (!turns.empty() && IsWaitingForHuman(turns.back().status)) {
            TurnRecord t = turns.back();
            HostTurnRequest req;
            if (HostTurnRequest::FromJson(t.requestJson, req)) {
                req.forceSyncMode = t.syncMode;
                req.forceProtocolFormat = format;
                rebuildTurnPromptAndPackage(s, t, req);
                t.errorCode.clear();
                t.errorMessage.clear();
                t.retryPrompt.clear();
                t.artifactsJson = Json::MakeObject();
                t.parsedResponseJson = Json::MakeObject();
                t.updatedAt = CurrentIso8601Utc();
                store_.upsertTurn(t);
            }
        }
        ok = store_.upsertSession(s, err);
        Json det = Json::MakeObject();
        det["protocol_format"] = ProtocolFormatToString(format);
        store_.appendAuditLog(sessionId, "", "PROTOCOL_FORMAT_SWITCHED", det);
    }
    if (ok) notifyAll();
    return ok;
}

bool RelayEngine::switchSessionNewWebChat(const std::string& sessionId, std::string* err) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto sOpt = store_.getSession(sessionId);
        if (!sOpt.has_value()) {
            if (err) *err = "session not found";
            return false;
        }
        SessionRecord s = *sOpt;
        s.webChatEpoch += 1;
        s.sentMessageCount = 0;
        s.contextMode = ContextSyncMode::Full;
        s.updatedAt = CurrentIso8601Utc();
        store_.clearSessionFileHashes(s.sessionId);

        auto turns = store_.listSessionTurns(sessionId);
        if (!turns.empty() && IsWaitingForHuman(turns.back().status)) {
            TurnRecord t = turns.back();
            HostTurnRequest req;
            if (HostTurnRequest::FromJson(t.requestJson, req)) {
                req.forceSyncMode = ContextSyncMode::Full;
                rebuildTurnPromptAndPackage(s, t, req);
                t.errorCode.clear();
                t.errorMessage.clear();
                t.retryPrompt.clear();
                t.artifactsJson = Json::MakeObject();
                t.parsedResponseJson = Json::MakeObject();
                t.updatedAt = CurrentIso8601Utc();
                store_.upsertTurn(t);
            }
        }
        ok = store_.upsertSession(s, err);
        Json det = Json::MakeObject();
        det["web_chat_epoch"] = s.webChatEpoch;
        store_.appendAuditLog(sessionId, "", "NEW_WEB_CHAT_FULL_SYNC", det);
    }
    if (ok) notifyAll();
    return ok;
}

bool RelayEngine::switchSessionProfile(const std::string& sessionId, const std::string& profileId, std::string* err) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto sOpt = store_.getSession(sessionId);
        if (!sOpt.has_value()) {
            if (err) *err = "session not found";
            return false;
        }
        if (!store_.getProfile(profileId).has_value()) {
            if (err) *err = "profile not found";
            return false;
        }
        SessionRecord s = *sOpt;
        s.profileId = profileId;
        WebProfile nextProf = store_.getProfile(profileId).value_or(WebProfile::Default());
        s.protocolFormat = ResolveProfileProtocolFormat(nextProf, store_.getSetting("protocol_format", "json"));
        // Switching web AI model/profile automatically triggers Full Sync!
        s.webChatEpoch += 1;
        s.sentMessageCount = 0;
        s.contextMode = ContextSyncMode::Full;
        s.updatedAt = CurrentIso8601Utc();
        store_.clearSessionFileHashes(s.sessionId);

        auto turns = store_.listSessionTurns(sessionId);
        if (!turns.empty() && IsWaitingForHuman(turns.back().status)) {
            TurnRecord t = turns.back();
            HostTurnRequest req;
            if (HostTurnRequest::FromJson(t.requestJson, req)) {
                req.profileId = profileId;
                req.forceSyncMode = ContextSyncMode::Full;
                rebuildTurnPromptAndPackage(s, t, req);
                t.errorCode.clear();
                t.errorMessage.clear();
                t.retryPrompt.clear();
                t.artifactsJson = Json::MakeObject();
                t.parsedResponseJson = Json::MakeObject();
                t.updatedAt = CurrentIso8601Utc();
                store_.upsertTurn(t);
            }
        }
        ok = store_.upsertSession(s, err);
        Json det = Json::MakeObject();
        det["profile_id"] = profileId;
        store_.appendAuditLog(sessionId, "", "PROFILE_SWITCHED_FULL_SYNC", det);
    }
    if (ok) notifyAll();
    return ok;
}

Json RelayEngine::getDashboardState() {
    std::lock_guard<std::mutex> lk(mu_);
    Json j = Json::MakeObject();
    j["protocol"] = "RPA/1";
    j["data_root"] = dataRoot_.generic_u8string();

    Json profArr = Json::MakeArray();
    for (const auto& p : store_.listProfiles()) profArr.push(p.toJson());
    j["profiles"] = std::move(profArr);

    Json sessArr = Json::MakeArray();
    for (const auto& s : store_.listSessions(50)) sessArr.push(s.toJson());
    j["sessions"] = std::move(sessArr);

    Json activeArr = Json::MakeArray();
    for (const auto& t : store_.listActiveTurns()) activeArr.push(t.toJson(true));
    j["active_turns"] = std::move(activeArr);

    Json sets = Json::MakeObject();
    for (const auto& kv : store_.getAllSettings()) sets[kv.first] = kv.second;
    j["settings"] = std::move(sets);

    return j;
}

std::vector<SessionRecord> RelayEngine::listSessions(int limit) {
    std::lock_guard<std::mutex> lk(mu_);
    return store_.listSessions(limit);
}

std::optional<SessionRecord> RelayEngine::getSession(const std::string& sessionId) {
    std::lock_guard<std::mutex> lk(mu_);
    return store_.getSession(sessionId);
}

std::vector<TurnRecord> RelayEngine::listSessionTurns(const std::string& sessionId) {
    std::lock_guard<std::mutex> lk(mu_);
    return store_.listSessionTurns(sessionId);
}

std::optional<TurnRecord> RelayEngine::getTurn(const std::string& turnId) {
    std::lock_guard<std::mutex> lk(mu_);
    return store_.getTurn(turnId);
}

std::vector<TurnRecord> RelayEngine::listActiveTurns() {
    std::lock_guard<std::mutex> lk(mu_);
    return store_.listActiveTurns();
}

std::vector<AuditLogRecord> RelayEngine::listAuditLogs(const std::string& sessionId, int limit) {
    std::lock_guard<std::mutex> lk(mu_);
    return store_.listAuditLogs(sessionId, limit);
}

std::vector<WebProfile> RelayEngine::listProfiles() {
    std::lock_guard<std::mutex> lk(mu_);
    return store_.listProfiles();
}

std::optional<WebProfile> RelayEngine::getProfile(const std::string& profileId) {
    std::lock_guard<std::mutex> lk(mu_);
    return store_.getProfile(profileId);
}

bool RelayEngine::upsertProfile(const WebProfile& profile, std::string* err) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        ok = store_.upsertProfile(profile, err);
    }
    if (ok) notifyAll();
    return ok;
}

bool RelayEngine::deleteProfile(const std::string& profileId, std::string* err) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (profileId == "rpa-text" || profileId == "rpa-files" || profileId == "rpa-zip" || profileId == "rpa-smart") {
            if (err) *err = "cannot delete built-in preset profile";
            return false;
        }
        if (store_.listProfiles().size() <= 1) {
            if (err) *err = "cannot delete the last remaining web profile";
            return false;
        }
        ok = store_.deleteProfile(profileId, err);
    }
    if (ok) notifyAll();
    return ok;
}

Json RelayEngine::getSettings() {
    std::lock_guard<std::mutex> lk(mu_);
    Json j = Json::MakeObject();
    for (const auto& kv : store_.getAllSettings()) j[kv.first] = kv.second;
    return j;
}

bool RelayEngine::updateSettings(const Json& patch) {
    if (!patch.isObject()) return false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (const auto& kv : patch.asObject()) {
            if (kv.first == "protocol_format") {
                if (!kv.second.isString()) continue;
                bool ok = false;
                ProtocolFormat f = ProtocolFormatFromString(kv.second.asString(), &ok);
                if (ok) store_.setSetting("protocol_format", ProtocolFormatToString(f));
                continue;
            }
            if (kv.second.isString()) store_.setSetting(kv.first, kv.second.asString());
            else if (kv.second.isBool()) store_.setSetting(kv.first, kv.second.asBool() ? "true" : "false");
            else if (kv.second.isNumber()) store_.setSetting(kv.first, std::to_string(kv.second.asInt()));
        }
    }
    notifyAll();
    return true;
}

std::filesystem::path RelayEngine::getTurnRequestDir(const std::string& turnId) {
    std::lock_guard<std::mutex> lk(mu_);
    auto t = store_.getTurn(turnId);
    if (!t.has_value()) return {};
    return ResponseImporter::TurnRequestDir(dataRoot_, t->sessionId, t->turnNumber);
}

std::filesystem::path RelayEngine::getTurnArtifactsDir(const std::string& turnId) {
    std::lock_guard<std::mutex> lk(mu_);
    auto t = store_.getTurn(turnId);
    if (!t.has_value()) return {};
    return ResponseImporter::TurnArtifactsDir(dataRoot_, t->sessionId, t->turnNumber);
}

}  // namespace rpa
