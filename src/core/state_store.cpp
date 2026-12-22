#include "core/state_store.h"

#include "core/security_policy.h"
#include "core/sha256.h"
#include "sqlite3.h"

namespace rpa {

namespace {

std::string ColText(sqlite3_stmt* st, int col) {
    const unsigned char* t = sqlite3_column_text(st, col);
    return t ? reinterpret_cast<const char*>(t) : "";
}

Json ParseJsonOrEmptyObj(const std::string& s) {
    Json j;
    if (!s.empty() && Json::Parse(s, j)) return j;
    return Json::MakeObject();
}

Json ParseJsonOrEmptyArr(const std::string& s) {
    Json j;
    if (!s.empty() && Json::Parse(s, j)) return j;
    return Json::MakeArray();
}

}  // namespace

Json SessionRecord::toJson() const {
    Json j = Json::MakeObject();
    j["session_id"] = sessionId;
    j["host_type"] = hostType;
    j["host_session_id"] = hostSessionId;
    j["profile_id"] = profileId;
    j["workspace_root"] = workspaceRoot;
    j["context_mode"] = ContextSyncModeToString(contextMode);
    j["protocol_format"] = ProtocolFormatToString(protocolFormat);
    j["web_chat_epoch"] = webChatEpoch;
    j["sent_message_count"] = sentMessageCount;
    j["current_turn"] = currentTurn;
    j["status"] = status;
    j["created_at"] = createdAt;
    j["updated_at"] = updatedAt;
    j["checkpoint"] = checkpointJson;
    return j;
}

Json TurnRecord::toJson(bool includeHeavy) const {
    Json j = Json::MakeObject();
    j["turn_id"] = turnId;
    j["session_id"] = sessionId;
    j["turn_number"] = turnNumber;
    j["request_nonce"] = requestNonce;
    j["tool_manifest_version"] = toolManifestVersion;
    j["status"] = status;
    j["sync_mode"] = ContextSyncModeToString(syncMode);
    j["protocol_format"] = ProtocolFormatToString(protocolFormat);
    j["committed"] = committed;
    j["error_code"] = errorCode;
    j["error_message"] = errorMessage;
    j["created_at"] = createdAt;
    j["updated_at"] = updatedAt;
    j["upload_files"] = uploadFilesJson;
    j["warnings"] = warningsJson;
    j["repair_diff"] = repairDiffJson;
    j["artifacts"] = artifactsJson;
    if (includeHeavy) {
        j["prompt_text"] = promptText;
        j["manifest"] = manifestJson;
        j["raw_response"] = rawResponse;
        j["parsed_response"] = parsedResponseJson;
        j["retry_prompt"] = retryPrompt;
    }
    return j;
}

Json AuditLogRecord::toJson() const {
    Json j = Json::MakeObject();
    j["id"] = id;
    j["session_id"] = sessionId;
    j["turn_id"] = turnId;
    j["event_type"] = eventType;
    j["detail"] = ParseJsonOrEmptyObj(detailJson);
    j["created_at"] = createdAt;
    return j;
}

StateStore::~StateStore() {
    close();
}

bool StateStore::open(const std::filesystem::path& dbPath, std::string* err) {
    std::lock_guard<std::mutex> lk(mu_);
    if (db_) return true;

    std::error_code ec;
    if (dbPath.has_parent_path()) {
        std::filesystem::create_directories(dbPath.parent_path(), ec);
    }
    std::string pathUtf8 = dbPath.u8string();
    int rc = sqlite3_open_v2(pathUtf8.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (rc != SQLITE_OK) {
        if (err) *err = db_ ? sqlite3_errmsg(db_) : "sqlite3_open_v2 failed";
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        return false;
    }

    sqlite3_busy_timeout(db_, 5000);
    execSql("PRAGMA journal_mode=WAL;");
    execSql("PRAGMA synchronous=NORMAL;");
    execSql("PRAGMA foreign_keys=ON;");

    if (!migrateSchema(err)) {
        sqlite3_close(db_);
        db_ = nullptr;
        return false;
    }
    return true;
}

void StateStore::close() {
    std::lock_guard<std::mutex> lk(mu_);
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool StateStore::execSql(const std::string& sql, std::string* err) {
    char* emsg = nullptr;
    int rc = sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &emsg);
    if (rc != SQLITE_OK) {
        if (err) *err = emsg ? emsg : sqlite3_errmsg(db_);
        if (emsg) sqlite3_free(emsg);
        return false;
    }
    return true;
}

bool StateStore::migrateSchema(std::string* err) {
    const char* kSchema = R"SQL(
        CREATE TABLE IF NOT EXISTS profiles (
            id TEXT PRIMARY KEY,
            config_json TEXT NOT NULL,
            updated_at TEXT NOT NULL
        );

        CREATE TABLE IF NOT EXISTS sessions (
            session_id TEXT PRIMARY KEY,
            host_type TEXT NOT NULL,
            host_session_id TEXT,
            profile_id TEXT NOT NULL,
            workspace_root TEXT,
            context_mode TEXT NOT NULL,
            protocol_format TEXT NOT NULL DEFAULT 'json',
            web_chat_epoch INTEGER NOT NULL DEFAULT 1,
            sent_message_count INTEGER NOT NULL DEFAULT 0,
            current_turn INTEGER NOT NULL DEFAULT 0,
            status TEXT NOT NULL,
            created_at TEXT NOT NULL,
            updated_at TEXT NOT NULL,
            checkpoint_json TEXT
        );
        CREATE INDEX IF NOT EXISTS idx_sessions_host ON sessions(host_type, host_session_id);

        CREATE TABLE IF NOT EXISTS turns (
            turn_id TEXT PRIMARY KEY,
            session_id TEXT NOT NULL,
            turn_number INTEGER NOT NULL,
            request_nonce TEXT NOT NULL,
            tool_manifest_version TEXT,
            status TEXT NOT NULL,
            sync_mode TEXT NOT NULL,
            protocol_format TEXT NOT NULL DEFAULT 'json',
            request_json TEXT,
            prompt_text TEXT,
            manifest_json TEXT,
            upload_files_json TEXT,
            warnings_json TEXT,
            raw_response TEXT,
            parsed_response_json TEXT,
            repair_diff_json TEXT,
            error_code TEXT,
            error_message TEXT,
            retry_prompt TEXT,
            artifacts_json TEXT,
            committed INTEGER NOT NULL DEFAULT 0,
            created_at TEXT NOT NULL,
            updated_at TEXT NOT NULL
        );
        CREATE INDEX IF NOT EXISTS idx_turns_session ON turns(session_id, turn_number);

        CREATE TABLE IF NOT EXISTS committed_calls (
            session_id TEXT NOT NULL,
            call_id TEXT NOT NULL,
            turn_id TEXT NOT NULL,
            tool_name TEXT NOT NULL,
            arguments_json TEXT,
            has_side_effects INTEGER NOT NULL DEFAULT 1,
            committed_at TEXT NOT NULL,
            PRIMARY KEY(session_id, call_id)
        );
        CREATE INDEX IF NOT EXISTS idx_committed_calls_session ON committed_calls(session_id);

        CREATE TABLE IF NOT EXISTS session_file_hashes (
            session_id TEXT NOT NULL,
            relative_path TEXT NOT NULL,
            sha256 TEXT NOT NULL,
            updated_at TEXT NOT NULL,
            PRIMARY KEY(session_id, relative_path)
        );

        CREATE TABLE IF NOT EXISTS audit_logs (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            session_id TEXT,
            turn_id TEXT,
            event_type TEXT NOT NULL,
            detail_json TEXT,
            created_at TEXT NOT NULL
        );

        CREATE TABLE IF NOT EXISTS app_settings (
            key TEXT PRIMARY KEY,
            value TEXT NOT NULL
        );
    )SQL";
    if (!execSql(kSchema, err)) return false;

    // Auto-migrate legacy databases where committed_calls used global `call_id TEXT PRIMARY KEY`
    // instead of per-session composite `PRIMARY KEY(session_id, call_id)`.
    sqlite3_stmt* st = nullptr;
    std::string tableSql;
    if (sqlite3_prepare_v2(db_, "SELECT sql FROM sqlite_master WHERE type='table' AND name='committed_calls';", -1, &st, nullptr) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) tableSql = ColText(st, 0);
        sqlite3_finalize(st);
    }
    if (!tableSql.empty() && tableSql.find("PRIMARY KEY(session_id, call_id)") == std::string::npos
        && tableSql.find("PRIMARY KEY (session_id, call_id)") == std::string::npos) {
        const char* kMigrateCalls = R"SQL(
            BEGIN IMMEDIATE;
            CREATE TABLE committed_calls_v2 (
                session_id TEXT NOT NULL,
                call_id TEXT NOT NULL,
                turn_id TEXT NOT NULL,
                tool_name TEXT NOT NULL,
                arguments_json TEXT,
                has_side_effects INTEGER NOT NULL DEFAULT 1,
                committed_at TEXT NOT NULL,
                PRIMARY KEY(session_id, call_id)
            );
            INSERT OR IGNORE INTO committed_calls_v2 (session_id, call_id, turn_id, tool_name, arguments_json, has_side_effects, committed_at)
                SELECT session_id, call_id, turn_id, tool_name, arguments_json, has_side_effects, committed_at FROM committed_calls;
            DROP TABLE committed_calls;
            ALTER TABLE committed_calls_v2 RENAME TO committed_calls;
            CREATE INDEX IF NOT EXISTS idx_committed_calls_session ON committed_calls(session_id);
            COMMIT;
        )SQL";
        if (!execSql(kMigrateCalls, err)) {
            execSql("ROLLBACK;");
            return false;
        }
    }

    // Safely migrate existing databases to add `protocol_format` column on sessions and turns.
    auto ensureColumn = [&](const char* table, const char* column, const char* alterSql) -> bool {
        bool hasCol = false;
        sqlite3_stmt* cst = nullptr;
        std::string pragma = std::string("PRAGMA table_info(") + table + ");";
        if (sqlite3_prepare_v2(db_, pragma.c_str(), -1, &cst, nullptr) == SQLITE_OK) {
            while (sqlite3_step(cst) == SQLITE_ROW) {
                if (ColText(cst, 1) == column) {
                    hasCol = true;
                    break;
                }
            }
            sqlite3_finalize(cst);
        }
        if (!hasCol) {
            if (!execSql(alterSql, err)) return false;
        }
        return true;
    };
    if (!ensureColumn("sessions", "protocol_format",
                      "ALTER TABLE sessions ADD COLUMN protocol_format TEXT NOT NULL DEFAULT 'json';")) {
        return false;
    }
    if (!ensureColumn("turns", "protocol_format",
                      "ALTER TABLE turns ADD COLUMN protocol_format TEXT NOT NULL DEFAULT 'json';")) {
        return false;
    }
    return true;
}

bool StateStore::upsertProfile(const WebProfile& profile, std::string* err) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_) return false;
    const char* sql = "INSERT OR REPLACE INTO profiles (id, config_json, updated_at) VALUES (?, ?, ?);";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    std::string cfg = profile.toJson().dump();
    std::string now = CurrentIso8601Utc();
    sqlite3_bind_text(st, 1, profile.id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, cfg.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, now.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool StateStore::deleteProfile(const std::string& profileId, std::string* err) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_) return false;
    const char* sql = "DELETE FROM profiles WHERE id = ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    sqlite3_bind_text(st, 1, profileId.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

std::vector<WebProfile> StateStore::listProfiles() {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<WebProfile> out;
    if (!db_) return out;
    const char* sql = "SELECT config_json FROM profiles ORDER BY id ASC;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            Json j;
            WebProfile p;
            if (Json::Parse(ColText(st, 0), j) && WebProfile::FromJson(j, p)) {
                out.push_back(std::move(p));
            }
        }
        sqlite3_finalize(st);
    }
    return out;
}

std::optional<WebProfile> StateStore::getProfile(const std::string& profileId) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_) return std::nullopt;
    const char* sql = "SELECT config_json FROM profiles WHERE id = ?;";
    sqlite3_stmt* st = nullptr;
    std::optional<WebProfile> out;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, profileId.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW) {
            Json j;
            WebProfile p;
            if (Json::Parse(ColText(st, 0), j) && WebProfile::FromJson(j, p)) {
                out = std::move(p);
            }
        }
        sqlite3_finalize(st);
    }
    return out;
}

bool StateStore::upsertSession(const SessionRecord& s, std::string* err) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_) return false;
    const char* sql = R"SQL(
        INSERT OR REPLACE INTO sessions
        (session_id, host_type, host_session_id, profile_id, workspace_root, context_mode, protocol_format,
         web_chat_epoch, sent_message_count, current_turn, status, created_at, updated_at, checkpoint_json)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);
    )SQL";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    std::string modeStr = ContextSyncModeToString(s.contextMode);
    std::string protoStr = ProtocolFormatToString(s.protocolFormat);
    std::string cpStr = s.checkpointJson.dump();
    sqlite3_bind_text(st, 1, s.sessionId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, s.hostType.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, s.hostSessionId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 4, s.profileId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 5, s.workspaceRoot.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 6, modeStr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 7, protoStr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 8, s.webChatEpoch);
    sqlite3_bind_int(st, 9, s.sentMessageCount);
    sqlite3_bind_int(st, 10, s.currentTurn);
    sqlite3_bind_text(st, 11, s.status.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 12, s.createdAt.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 13, s.updatedAt.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 14, cpStr.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

namespace {

SessionRecord ReadSessionRow(sqlite3_stmt* st) {
    SessionRecord s;
    s.sessionId = ColText(st, 0);
    s.hostType = ColText(st, 1);
    s.hostSessionId = ColText(st, 2);
    s.profileId = ColText(st, 3);
    s.workspaceRoot = ColText(st, 4);
    s.contextMode = ContextSyncModeFromString(ColText(st, 5));
    s.protocolFormat = ProtocolFormatFromString(ColText(st, 6));
    s.webChatEpoch = sqlite3_column_int(st, 7);
    s.sentMessageCount = sqlite3_column_int(st, 8);
    s.currentTurn = sqlite3_column_int(st, 9);
    s.status = ColText(st, 10);
    s.createdAt = ColText(st, 11);
    s.updatedAt = ColText(st, 12);
    s.checkpointJson = ParseJsonOrEmptyObj(ColText(st, 13));
    return s;
}

TurnRecord ReadTurnRow(sqlite3_stmt* st) {
    TurnRecord t;
    t.turnId = ColText(st, 0);
    t.sessionId = ColText(st, 1);
    t.turnNumber = sqlite3_column_int(st, 2);
    t.requestNonce = ColText(st, 3);
    t.toolManifestVersion = ColText(st, 4);
    t.status = ColText(st, 5);
    t.syncMode = ContextSyncModeFromString(ColText(st, 6));
    t.protocolFormat = ProtocolFormatFromString(ColText(st, 7));
    t.requestJson = ParseJsonOrEmptyObj(ColText(st, 8));
    t.promptText = ColText(st, 9);
    t.manifestJson = ParseJsonOrEmptyObj(ColText(st, 10));
    t.uploadFilesJson = ParseJsonOrEmptyArr(ColText(st, 11));
    t.warningsJson = ParseJsonOrEmptyArr(ColText(st, 12));
    t.rawResponse = ColText(st, 13);
    t.parsedResponseJson = ParseJsonOrEmptyObj(ColText(st, 14));
    t.repairDiffJson = ParseJsonOrEmptyArr(ColText(st, 15));
    t.errorCode = ColText(st, 16);
    t.errorMessage = ColText(st, 17);
    t.retryPrompt = ColText(st, 18);
    t.artifactsJson = ParseJsonOrEmptyObj(ColText(st, 19));
    t.committed = sqlite3_column_int(st, 20) != 0;
    t.createdAt = ColText(st, 21);
    t.updatedAt = ColText(st, 22);
    return t;
}

}  // namespace

std::optional<SessionRecord> StateStore::getSession(const std::string& sessionId) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_) return std::nullopt;
    const char* sql = "SELECT session_id, host_type, host_session_id, profile_id, workspace_root, context_mode, protocol_format,"
                      " web_chat_epoch, sent_message_count, current_turn, status, created_at, updated_at, checkpoint_json"
                      " FROM sessions WHERE session_id = ?;";
    sqlite3_stmt* st = nullptr;
    std::optional<SessionRecord> out;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, sessionId.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW) out = ReadSessionRow(st);
        sqlite3_finalize(st);
    }
    return out;
}

std::optional<SessionRecord> StateStore::findSessionByHostId(const std::string& hostType, const std::string& hostSessionId) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_ || hostSessionId.empty()) return std::nullopt;
    const char* sql = "SELECT session_id, host_type, host_session_id, profile_id, workspace_root, context_mode, protocol_format,"
                      " web_chat_epoch, sent_message_count, current_turn, status, created_at, updated_at, checkpoint_json"
                      " FROM sessions WHERE host_type = ? AND host_session_id = ? ORDER BY updated_at DESC LIMIT 1;";
    sqlite3_stmt* st = nullptr;
    std::optional<SessionRecord> out;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, hostType.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, hostSessionId.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW) out = ReadSessionRow(st);
        sqlite3_finalize(st);
    }
    return out;
}

std::vector<SessionRecord> StateStore::listSessions(int limit) {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<SessionRecord> out;
    if (!db_) return out;
    const char* sql = "SELECT session_id, host_type, host_session_id, profile_id, workspace_root, context_mode, protocol_format,"
                      " web_chat_epoch, sent_message_count, current_turn, status, created_at, updated_at, checkpoint_json"
                      " FROM sessions ORDER BY updated_at DESC LIMIT ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(st, 1, limit);
        while (sqlite3_step(st) == SQLITE_ROW) out.push_back(ReadSessionRow(st));
        sqlite3_finalize(st);
    }
    return out;
}

bool StateStore::upsertTurnLocked(const TurnRecord& t, std::string* err) {
    if (!db_) {
        if (err) *err = "database is not open";
        return false;
    }
    const char* sql = R"SQL(
        INSERT OR REPLACE INTO turns
        (turn_id, session_id, turn_number, request_nonce, tool_manifest_version, status, sync_mode, protocol_format,
         request_json, prompt_text, manifest_json, upload_files_json, warnings_json,
         raw_response, parsed_response_json, repair_diff_json, error_code, error_message,
         retry_prompt, artifacts_json, committed, created_at, updated_at)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);
    )SQL";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    std::string syncStr = ContextSyncModeToString(t.syncMode);
    std::string protoStr = ProtocolFormatToString(t.protocolFormat);
    std::string reqStr = t.requestJson.dump();
    std::string manStr = t.manifestJson.dump();
    std::string upStr = t.uploadFilesJson.dump();
    std::string warnStr = t.warningsJson.dump();
    std::string parsedStr = t.parsedResponseJson.dump();
    std::string repStr = t.repairDiffJson.dump();
    std::string artStr = t.artifactsJson.dump();

    sqlite3_bind_text(st, 1, t.turnId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, t.sessionId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 3, t.turnNumber);
    sqlite3_bind_text(st, 4, t.requestNonce.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 5, t.toolManifestVersion.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 6, t.status.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 7, syncStr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 8, protoStr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 9, reqStr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 10, t.promptText.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 11, manStr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 12, upStr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 13, warnStr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 14, t.rawResponse.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 15, parsedStr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 16, repStr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 17, t.errorCode.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 18, t.errorMessage.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 19, t.retryPrompt.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 20, artStr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 21, t.committed ? 1 : 0);
    sqlite3_bind_text(st, 22, t.createdAt.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 23, t.updatedAt.c_str(), -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool StateStore::upsertTurn(const TurnRecord& t, std::string* err) {
    std::lock_guard<std::mutex> lk(mu_);
    return upsertTurnLocked(t, err);
}

std::optional<TurnRecord> StateStore::getTurn(const std::string& turnId) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_) return std::nullopt;
    const char* sql = "SELECT turn_id, session_id, turn_number, request_nonce, tool_manifest_version, status, sync_mode, protocol_format,"
                      " request_json, prompt_text, manifest_json, upload_files_json, warnings_json,"
                      " raw_response, parsed_response_json, repair_diff_json, error_code, error_message,"
                      " retry_prompt, artifacts_json, committed, created_at, updated_at"
                      " FROM turns WHERE turn_id = ?;";
    sqlite3_stmt* st = nullptr;
    std::optional<TurnRecord> out;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, turnId.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW) out = ReadTurnRow(st);
        sqlite3_finalize(st);
    }
    return out;
}

std::vector<TurnRecord> StateStore::listSessionTurns(const std::string& sessionId) {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<TurnRecord> out;
    if (!db_) return out;
    const char* sql = "SELECT turn_id, session_id, turn_number, request_nonce, tool_manifest_version, status, sync_mode, protocol_format,"
                      " request_json, prompt_text, manifest_json, upload_files_json, warnings_json,"
                      " raw_response, parsed_response_json, repair_diff_json, error_code, error_message,"
                      " retry_prompt, artifacts_json, committed, created_at, updated_at"
                      " FROM turns WHERE session_id = ? ORDER BY turn_number ASC;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, sessionId.c_str(), -1, SQLITE_TRANSIENT);
        while (sqlite3_step(st) == SQLITE_ROW) out.push_back(ReadTurnRow(st));
        sqlite3_finalize(st);
    }
    return out;
}

std::vector<TurnRecord> StateStore::listActiveTurns() {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<TurnRecord> out;
    if (!db_) return out;
    const char* sql = "SELECT turn_id, session_id, turn_number, request_nonce, tool_manifest_version, status, sync_mode, protocol_format,"
                      " request_json, prompt_text, manifest_json, upload_files_json, warnings_json,"
                      " raw_response, parsed_response_json, repair_diff_json, error_code, error_message,"
                      " retry_prompt, artifacts_json, committed, created_at, updated_at"
                      " FROM turns WHERE status IN ('PREPARING','EXPORT_READY','WAITING_USER_REPLY','VALIDATING',"
                      " 'NEED_REPAIR','WAITING_ARTIFACTS','NEED_APPROVAL','READY','DISPATCHING','HOST_EXECUTING')"
                      " ORDER BY updated_at DESC;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) out.push_back(ReadTurnRow(st));
        sqlite3_finalize(st);
    }
    return out;
}

bool StateStore::recordCommittedCall(const std::string& callId,
                                     const std::string& sessionId,
                                     const std::string& turnId,
                                     const std::string& toolName,
                                     const std::string& argsJson,
                                     bool hasSideEffects,
                                     std::string* err) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_) return false;
    const char* sql = "INSERT INTO committed_calls (call_id, session_id, turn_id, tool_name, arguments_json, has_side_effects, committed_at)"
                      " VALUES (?, ?, ?, ?, ?, ?, ?);";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    std::string now = CurrentIso8601Utc();
    sqlite3_bind_text(st, 1, callId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, sessionId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, turnId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 4, toolName.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 5, argsJson.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 6, hasSideEffects ? 1 : 0);
    sqlite3_bind_text(st, 7, now.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        if (err) *err = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool StateStore::commitTurnWithCalls(const TurnRecord& turn,
                                     const std::vector<CommittedCallInsert>& calls,
                                     std::string* failedCallId,
                                     std::string* err) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_) {
        if (err) *err = "database is not open";
        return false;
    }
    char* errmsg = nullptr;
    if (sqlite3_exec(db_, "BEGIN IMMEDIATE;", nullptr, nullptr, &errmsg) != SQLITE_OK) {
        if (err) *err = errmsg ? errmsg : sqlite3_errmsg(db_);
        if (errmsg) sqlite3_free(errmsg);
        return false;
    }

    auto rollback = [&]() {
        sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
    };

    if (!calls.empty()) {
        const char* sql = "INSERT INTO committed_calls (call_id, session_id, turn_id, tool_name, arguments_json, has_side_effects, committed_at)"
                          " VALUES (?, ?, ?, ?, ?, ?, ?);";
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) {
            if (err) *err = sqlite3_errmsg(db_);
            rollback();
            return false;
        }
        std::string now = CurrentIso8601Utc();
        for (const auto& c : calls) {
            sqlite3_reset(st);
            sqlite3_clear_bindings(st);
            sqlite3_bind_text(st, 1, c.callId.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 2, c.sessionId.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 3, c.turnId.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 4, c.toolName.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 5, c.argsJson.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(st, 6, c.hasSideEffects ? 1 : 0);
            sqlite3_bind_text(st, 7, now.c_str(), -1, SQLITE_TRANSIENT);
            int rc = sqlite3_step(st);
            if (rc != SQLITE_DONE) {
                if (failedCallId) *failedCallId = c.callId;
                if (err) *err = sqlite3_errmsg(db_);
                sqlite3_finalize(st);
                rollback();
                return false;
            }
        }
        sqlite3_finalize(st);
    }

    if (!upsertTurnLocked(turn, err)) {
        rollback();
        return false;
    }

    if (sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, &errmsg) != SQLITE_OK) {
        if (err) *err = errmsg ? errmsg : sqlite3_errmsg(db_);
        if (errmsg) sqlite3_free(errmsg);
        rollback();
        return false;
    }
    return true;
}

std::set<std::string> StateStore::getSessionCommittedCallIds(const std::string& sessionId) {
    std::lock_guard<std::mutex> lk(mu_);
    std::set<std::string> out;
    if (!db_) return out;
    const char* sql = "SELECT call_id FROM committed_calls WHERE session_id = ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, sessionId.c_str(), -1, SQLITE_TRANSIENT);
        while (sqlite3_step(st) == SQLITE_ROW) out.insert(ColText(st, 0));
        sqlite3_finalize(st);
    }
    return out;
}

bool StateStore::isCallIdCommitted(const std::string& sessionId, const std::string& callId) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_) return false;
    const char* sql = "SELECT 1 FROM committed_calls WHERE session_id = ? AND call_id = ? LIMIT 1;";
    sqlite3_stmt* st = nullptr;
    bool found = false;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, sessionId.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, callId.c_str(), -1, SQLITE_TRANSIENT);
        found = (sqlite3_step(st) == SQLITE_ROW);
        sqlite3_finalize(st);
    }
    return found;
}

bool StateStore::setSessionFileHash(const std::string& sessionId,
                                    const std::string& relativePath,
                                    const std::string& sha256) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_) return false;
    const char* sql = "INSERT OR REPLACE INTO session_file_hashes (session_id, relative_path, sha256, updated_at) VALUES (?, ?, ?, ?);";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    std::string now = CurrentIso8601Utc();
    sqlite3_bind_text(st, 1, sessionId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, relativePath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, sha256.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 4, now.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

std::map<std::string, std::string> StateStore::getSessionFileHashes(const std::string& sessionId) {
    std::lock_guard<std::mutex> lk(mu_);
    std::map<std::string, std::string> out;
    if (!db_) return out;
    const char* sql = "SELECT relative_path, sha256 FROM session_file_hashes WHERE session_id = ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, sessionId.c_str(), -1, SQLITE_TRANSIENT);
        while (sqlite3_step(st) == SQLITE_ROW) {
            out[ColText(st, 0)] = ColText(st, 1);
        }
        sqlite3_finalize(st);
    }
    return out;
}

bool StateStore::clearSessionFileHashes(const std::string& sessionId) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_) return false;
    const char* sql = "DELETE FROM session_file_hashes WHERE session_id = ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, sessionId.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

bool StateStore::appendAuditLog(const std::string& sessionId,
                                const std::string& turnId,
                                const std::string& eventType,
                                const Json& detail) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_) return false;
    const char* sql = "INSERT INTO audit_logs (session_id, turn_id, event_type, detail_json, created_at) VALUES (?, ?, ?, ?, ?);";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    std::string safeDetail = SecurityPolicy::RedactSecretsForLog(detail.dump());
    std::string now = CurrentIso8601Utc();
    sqlite3_bind_text(st, 1, sessionId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, turnId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, eventType.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 4, safeDetail.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 5, now.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

std::vector<AuditLogRecord> StateStore::listAuditLogs(const std::string& sessionId, int limit) {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<AuditLogRecord> out;
    if (!db_) return out;
    const char* sql = sessionId.empty()
                          ? "SELECT id, session_id, turn_id, event_type, detail_json, created_at FROM audit_logs ORDER BY id DESC LIMIT ?;"
                          : "SELECT id, session_id, turn_id, event_type, detail_json, created_at FROM audit_logs WHERE session_id = ? ORDER BY id DESC LIMIT ?;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        if (sessionId.empty()) {
            sqlite3_bind_int(st, 1, limit);
        } else {
            sqlite3_bind_text(st, 1, sessionId.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(st, 2, limit);
        }
        while (sqlite3_step(st) == SQLITE_ROW) {
            AuditLogRecord r;
            r.id = sqlite3_column_int64(st, 0);
            r.sessionId = ColText(st, 1);
            r.turnId = ColText(st, 2);
            r.eventType = ColText(st, 3);
            r.detailJson = ColText(st, 4);
            r.createdAt = ColText(st, 5);
            out.push_back(std::move(r));
        }
        sqlite3_finalize(st);
    }
    return out;
}

bool StateStore::setSetting(const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_) return false;
    const char* sql = "INSERT OR REPLACE INTO app_settings (key, value) VALUES (?, ?);";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, value.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

std::string StateStore::getSetting(const std::string& key, const std::string& defaultVal) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!db_) return defaultVal;
    const char* sql = "SELECT value FROM app_settings WHERE key = ?;";
    sqlite3_stmt* st = nullptr;
    std::string out = defaultVal;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, key.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW) out = ColText(st, 0);
        sqlite3_finalize(st);
    }
    return out;
}

std::map<std::string, std::string> StateStore::getAllSettings() {
    std::lock_guard<std::mutex> lk(mu_);
    std::map<std::string, std::string> out;
    if (!db_) return out;
    const char* sql = "SELECT key, value FROM app_settings;";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            out[ColText(st, 0)] = ColText(st, 1);
        }
        sqlite3_finalize(st);
    }
    return out;
}

}  // namespace rpa
