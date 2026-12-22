#pragma once

#include "core/json.h"
#include "core/profile.h"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace rpa {

struct HostToolDef {
    std::string name;
    std::string description;
    Json parametersSchema;          // JSON Schema object
    std::vector<std::string> aliases;
    bool hasSideEffects = true;     // Conservative default; read-only tools mark false
};

struct ToolCallRequest {
    std::string id;
    std::string name;               // Resolved canonical host tool name
    std::string originalName;       // Name emitted by web AI (may be alias)
    Json arguments;                 // Always a JSON object
    std::string rawArgumentsJson;   // Compact JSON string for host adapters
};

struct ArtifactDecl {
    std::string id;
    std::string path;               // Normalized relative path inside turn artifacts dir
    std::string role = "output";
    std::string sha256;
};

struct InlineFileDecl {
    std::string path;               // Normalized relative path inside turn artifacts dir
    std::string content;
};

enum class EnvelopeType {
    ToolCalls,
    Final,
    Question,
    Error
};

struct RpaEnvelope {
    std::string protocol = "RPA/1";
    std::string session;
    int turn = 0;
    std::string requestNonce;
    std::string toolManifestVersion;
    EnvelopeType type = EnvelopeType::Final;
    std::string message;
    std::string errorCode;
    bool needFullSync = false;
    std::vector<ToolCallRequest> calls;
    std::vector<ArtifactDecl> artifacts;
    std::vector<InlineFileDecl> inlineFiles;
    bool naturalLanguageFallback = false;

    Json toJson() const;
};

struct RepairDiff {
    std::string rule;
    std::string detail;
};

struct TurnExpectation {
    std::string sessionId;
    int turnNumber = 1;
    std::string requestNonce;
    std::string toolManifestVersion;
    std::vector<HostToolDef> tools;
    std::set<std::string> committedCallIds;
    std::string language = "zh";
    ProtocolFormat protocolFormat = ProtocolFormat::Json;
};

struct ParseValidationResult {
    bool ok = false;
    std::string errorCode;
    std::string errorMessage;
    std::vector<std::string> validationErrors;
    std::string rawResponse;
    std::string repairedJson;
    std::vector<RepairDiff> repairs;
    RpaEnvelope envelope;
    std::string retryPrompt;

    Json toJson() const;
};

std::string EnvelopeTypeToString(EnvelopeType t);
std::string ComputeToolManifestVersion(const std::vector<HostToolDef>& tools);

// Pure deterministic Level-1 protocol parser, repairer, and strict validator.
// Never uses eval; preserves rawResponse and records all repairs.
ParseValidationResult ParseAndValidateRpaResponse(const std::string& rawResponse,
                                                  const TurnExpectation& expected);

// Generates a structured retry prompt for the web AI when validation fails.
std::string BuildValidationRetryPrompt(const TurnExpectation& expected,
                                       const std::string& errorCode,
                                       const std::vector<std::string>& errors);

}  // namespace rpa
