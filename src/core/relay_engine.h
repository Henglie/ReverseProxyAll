#pragma once

#include "core/file_packager.h"
#include "core/json.h"
#include "core/profile.h"
#include "core/prompt_builder.h"
#include "core/protocol.h"
#include "core/response_importer.h"
#include "core/state_store.h"

#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace rpa {

struct HostTurnRequest {
    std::string hostType = "dsh";
    std::string hostSessionId;
    std::string profileId = "rpa-text";
    std::string workspaceRoot;
    std::string systemPrompt;
    std::vector<HostToolDef> tools;
    std::vector<ConversationMessage> messages;
    std::vector<CandidateExportFile> exportFiles;
    std::optional<ContextSyncMode> forceSyncMode;
    std::optional<ProtocolFormat> forceProtocolFormat;

    static bool FromJson(const Json& j, HostTurnRequest& out, std::string* err = nullptr);
    Json toJson() const;
};

struct TurnSubmitResult {
    bool ok = false;
    std::string errorCode;
    std::string errorMessage;
    TurnRecord turn;
    ParseValidationResult validation;
    ArtifactScanResult artifactScan;

    Json toJson() const;
};

class RelayEngine {
public:
    RelayEngine() = default;
    ~RelayEngine();
    RelayEngine(const RelayEngine&) = delete;
    RelayEngine& operator=(const RelayEngine&) = delete;

    bool init(const std::filesystem::path& dataRoot, std::string* err = nullptr);
    void shutdown();

    const std::filesystem::path& dataRoot() const { return dataRoot_; }

    // ─── Host Adapter Operations ────────────────────────────────────────
    TurnRecord createHostTurn(const HostTurnRequest& req, std::string* err = nullptr);

    // Blocks up to waitMs waiting for turn to reach READY / CANCELLED / FAILED / COMPLETED.
    // Returns immediately on state change or shutdown. Zero fake tokens emitted.
    std::optional<TurnRecord> pollTurn(const std::string& turnId, int waitMs);

    // Host acknowledges it has received a READY response and dispatched tool calls.
    bool markTurnDispatched(const std::string& turnId, bool isFinalStop);

    // Cancels an active turn (either from Host AbortSignal or User UI/CLI).
    bool cancelTurn(const std::string& turnId, const std::string& reason);

    // ─── User / UI / CLI Operations ─────────────────────────────────────
    bool approveExport(const std::string& turnId);
    TurnSubmitResult submitUserReply(const std::string& turnId, const std::string& rawReplyText);
    TurnSubmitResult rescanTurnArtifacts(const std::string& turnId);
    bool importTurnArtifactFile(const std::string& turnId,
                                const std::filesystem::path& sourceFile,
                                std::filesystem::path& outSavedPath,
                                std::string* err = nullptr);

    // Context synchronization & protocol controls
    bool switchSessionContextMode(const std::string& sessionId, ContextSyncMode mode, std::string* err = nullptr);
    bool switchSessionProtocolFormat(const std::string& sessionId, ProtocolFormat format, std::string* err = nullptr);
    bool switchSessionNewWebChat(const std::string& sessionId, std::string* err = nullptr);
    bool switchSessionProfile(const std::string& sessionId, const std::string& profileId, std::string* err = nullptr);

    // Queries
    Json getDashboardState();
    std::vector<SessionRecord> listSessions(int limit = 100);
    std::optional<SessionRecord> getSession(const std::string& sessionId);
    std::vector<TurnRecord> listSessionTurns(const std::string& sessionId);
    std::optional<TurnRecord> getTurn(const std::string& turnId);
    std::vector<TurnRecord> listActiveTurns();
    std::vector<AuditLogRecord> listAuditLogs(const std::string& sessionId = "", int limit = 100);

    // Profiles & Settings
    std::vector<WebProfile> listProfiles();
    std::optional<WebProfile> getProfile(const std::string& profileId);
    bool upsertProfile(const WebProfile& profile, std::string* err = nullptr);
    bool deleteProfile(const std::string& profileId, std::string* err = nullptr);
    Json getSettings();
    bool updateSettings(const Json& patch);

    // Directory paths for UI "Open Folder" buttons
    std::filesystem::path getTurnRequestDir(const std::string& turnId);
    std::filesystem::path getTurnArtifactsDir(const std::string& turnId);

    // Optional observer invoked when state changes (used by GUI/WebView to push live refresh)
    void setStateChangedCallback(std::function<void()> cb);

private:
    void recoverPersistedState();
    bool rebuildTurnPromptAndPackage(SessionRecord& session, TurnRecord& turn, const HostTurnRequest& req);
    TurnExpectation buildTurnExpectation(const TurnRecord& turn);
    CheckpointSummary buildLocalCheckpoint(const SessionRecord& session, const HostTurnRequest& req);
    void notifyAll();

    std::filesystem::path dataRoot_;
    StateStore store_;
    std::mutex mu_;
    std::condition_variable cv_;
    bool shuttingDown_ = false;
    std::function<void()> onStateChanged_;
};

}  // namespace rpa
