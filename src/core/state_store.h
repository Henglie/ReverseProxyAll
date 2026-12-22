#pragma once

#include "core/json.h"
#include "core/profile.h"

#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

struct sqlite3;

namespace rpa {

struct SessionRecord {
    std::string sessionId;
    std::string hostType = "dsh";
    std::string hostSessionId;
    std::string profileId = "rpa-text";
    std::string workspaceRoot;
    ContextSyncMode contextMode = ContextSyncMode::Delta;
    ProtocolFormat protocolFormat = ProtocolFormat::Json;
    int webChatEpoch = 1;
    int sentMessageCount = 0;
    int currentTurn = 0;
    std::string status = "ACTIVE";
    std::string createdAt;
    std::string updatedAt;
    Json checkpointJson = Json::MakeObject();

    Json toJson() const;
};

struct TurnRecord {
    std::string turnId;
    std::string sessionId;
    int turnNumber = 1;
    std::string requestNonce;
    std::string toolManifestVersion;
    std::string status = "PREPARING";
    ContextSyncMode syncMode = ContextSyncMode::Delta;
    ProtocolFormat protocolFormat = ProtocolFormat::Json;
    Json requestJson = Json::MakeObject();
    std::string promptText;
    Json manifestJson = Json::MakeObject();
    Json uploadFilesJson = Json::MakeArray();
    Json warningsJson = Json::MakeArray();
    std::string rawResponse;
    Json parsedResponseJson = Json::MakeObject();
    Json repairDiffJson = Json::MakeArray();
    std::string errorCode;
    std::string errorMessage;
    std::string retryPrompt;
    Json artifactsJson = Json::MakeObject();
    bool committed = false;
    std::string createdAt;
    std::string updatedAt;

    Json toJson(bool includeHeavy = true) const;
};

struct CommittedCallInsert {
    std::string callId;
    std::string sessionId;
    std::string turnId;
    std::string toolName;
    std::string argsJson;
    bool hasSideEffects = true;
};

struct AuditLogRecord {
    int64_t id = 0;
    std::string sessionId;
    std::string turnId;
    std::string eventType;
    std::string detailJson;
    std::string createdAt;

    Json toJson() const;
};

class StateStore {
public:
    StateStore() = default;
    ~StateStore();
    StateStore(const StateStore&) = delete;
    StateStore& operator=(const StateStore&) = delete;

    bool open(const std::filesystem::path& dbPath, std::string* err = nullptr);
    void close();
    bool isOpen() const { return db_ != nullptr; }

    // Profiles
    bool upsertProfile(const WebProfile& profile, std::string* err = nullptr);
    bool deleteProfile(const std::string& profileId, std::string* err = nullptr);
    std::vector<WebProfile> listProfiles();
    std::optional<WebProfile> getProfile(const std::string& profileId);

    // Sessions
    bool upsertSession(const SessionRecord& session, std::string* err = nullptr);
    std::optional<SessionRecord> getSession(const std::string& sessionId);
    std::optional<SessionRecord> findSessionByHostId(const std::string& hostType, const std::string& hostSessionId);
    std::vector<SessionRecord> listSessions(int limit = 100);

    // Turns
    bool upsertTurn(const TurnRecord& turn, std::string* err = nullptr);
    std::optional<TurnRecord> getTurn(const std::string& turnId);
    std::vector<TurnRecord> listSessionTurns(const std::string& sessionId);
    std::vector<TurnRecord> listActiveTurns();

    // Committed Call IDs (idempotency guard against replay & crash re-execution)
    bool recordCommittedCall(const std::string& callId,
                             const std::string& sessionId,
                             const std::string& turnId,
                             const std::string& toolName,
                             const std::string& argsJson,
                             bool hasSideEffects,
                             std::string* err = nullptr);
    bool commitTurnWithCalls(const TurnRecord& turn,
                             const std::vector<CommittedCallInsert>& calls,
                             std::string* failedCallId = nullptr,
                             std::string* err = nullptr);
    std::set<std::string> getSessionCommittedCallIds(const std::string& sessionId);
    bool isCallIdCommitted(const std::string& sessionId, const std::string& callId);

    // File hashes per session (SHA-256 delta dedup)
    bool setSessionFileHash(const std::string& sessionId,
                            const std::string& relativePath,
                            const std::string& sha256);
    std::map<std::string, std::string> getSessionFileHashes(const std::string& sessionId);
    bool clearSessionFileHashes(const std::string& sessionId);

    // Audit log (auto-redacts secrets)
    bool appendAuditLog(const std::string& sessionId,
                        const std::string& turnId,
                        const std::string& eventType,
                        const Json& detail);
    std::vector<AuditLogRecord> listAuditLogs(const std::string& sessionId = "", int limit = 100);

    // Settings
    bool setSetting(const std::string& key, const std::string& value);
    std::string getSetting(const std::string& key, const std::string& defaultVal = "");
    std::map<std::string, std::string> getAllSettings();

private:
    bool execSql(const std::string& sql, std::string* err = nullptr);
    bool migrateSchema(std::string* err = nullptr);
    bool upsertTurnLocked(const TurnRecord& turn, std::string* err = nullptr);

    sqlite3* db_ = nullptr;
    std::mutex mu_;
};

}  // namespace rpa
