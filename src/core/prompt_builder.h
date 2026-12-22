#pragma once

#include "core/json.h"
#include "core/profile.h"
#include "core/protocol.h"

#include <string>
#include <vector>

namespace rpa {

struct ConversationMessage {
    std::string role;       // system | developer | user | assistant | tool
    std::string content;
    std::string toolCallId;
    std::string toolName;
    Json toolCallsJson;     // Optional array of assistant tool calls
    bool isError = false;
    std::vector<std::string> attachedFileRefs;
    std::vector<std::string> attachedImageRefs;
};

struct CheckpointSummary {
    std::string originalGoal;
    std::vector<std::string> completedActions;
    std::vector<std::string> modifiedFiles;
    std::vector<std::string> recentToolResults;
    std::vector<std::string> unresolvedIssues;
    std::string nextStepHint;
};

struct PromptBuildInput {
    std::string sessionId;
    int turnNumber = 1;
    std::string requestNonce;
    std::string toolManifestVersion;
    ContextSyncMode syncMode = ContextSyncMode::Delta;
    bool isFirstTurnInWebChat = true;
    WebProfile profile;
    std::string hostSystemPrompt;
    std::vector<HostToolDef> tools;
    std::vector<ConversationMessage> messages;
    size_t previouslySentMessageCount = 0;
    Json fileManifestJson;
    std::string inlinedTextFilesBlock;
    std::vector<std::string> workspaceTopEntries;
    CheckpointSummary checkpoint;
    std::string language = "zh";
    ProtocolFormat protocolFormat = ProtocolFormat::Json;
};

// Deterministic summary for very large terminal/test outputs while preserving errors & stack traces.
std::string SummarizeLargeToolOutput(const std::string& rawOutput,
                                     size_t maxChars = 6000,
                                     const std::string& localSavedPath = "");

// Builds compact, anti-ban Init, Delta, Full Sync, or Checkpoint prompt.
std::string BuildWebPrompt(const PromptBuildInput& input);

}  // namespace rpa
