#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace rpa {

struct ExportPolicyDecision {
    bool allowed = false;
    bool requiresExplicitOverride = false;
    std::string reasonCode;
    std::string reasonMessage;
    std::string relativePath;  // Normalized forward-slash relative path within workspace
};

struct SecretFinding {
    std::string ruleId;
    std::string description;
};

class SecurityPolicy {
public:
    // Checks if a file is allowed for external export to a web AI.
    // Local tool execution permission does NOT imply external export permission.
    static ExportPolicyDecision EvaluateExportPath(
        const std::filesystem::path& workspaceRoot,
        const std::filesystem::path& candidatePath,
        bool allowExplicitOutsideWorkspace = false,
        bool allowSensitiveOverride = false);

    // Validates a relative artifact path declared by web AI (must stay strictly within turn artifacts dir).
    static bool ValidateArtifactRelativePath(const std::string& rawPath,
                                             std::string& normalizedOut,
                                             std::string& reasonOut);

    // Scans text content for high-risk secrets (private keys, API keys, tokens).
    static std::vector<SecretFinding> ScanContentSecrets(const std::string& content);

    // Redacts recognized credentials/tokens from logs and audit strings.
    static std::string RedactSecretsForLog(const std::string& text);
};

}  // namespace rpa
