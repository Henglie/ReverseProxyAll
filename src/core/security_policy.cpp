#include "core/security_policy.h"

#include <algorithm>
#include <cctype>
#include <regex>
#include <set>

namespace rpa {

namespace {

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool EndsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool StartsWith(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

std::vector<std::string> SplitPathSegments(const std::string& rel) {
    std::vector<std::string> segs;
    size_t pos = 0;
    while (pos < rel.size()) {
        size_t next = rel.find('/', pos);
        if (next == std::string::npos) {
            segs.push_back(rel.substr(pos));
            break;
        }
        if (next > pos) segs.push_back(rel.substr(pos, next - pos));
        pos = next + 1;
    }
    return segs;
}

bool IsAllowedHiddenFile(const std::string& lowerName) {
    static const std::set<std::string> kAllow = {
        ".gitignore", ".gitattributes", ".editorconfig", ".prettierrc",
        ".eslintrc", ".eslintrc.json", ".eslintrc.js", ".clang-format",
        ".env.example", ".env.sample", ".env.template"
    };
    return kAllow.count(lowerName) > 0;
}

bool IsWindowsReservedName(const std::string& seg) {
    auto dot = seg.find('.');
    std::string base = Lower(dot == std::string::npos ? seg : seg.substr(0, dot));
    while (!base.empty() && (base.back() == ' ' || base.back() == '\t')) {
        base.pop_back();
    }
    if (base == "con" || base == "prn" || base == "aux" || base == "nul"
        || base == "conin$" || base == "conout$") {
        return true;
    }
    if (base.size() == 4 && (StartsWith(base, "com") || StartsWith(base, "lpt"))
        && base[3] >= '0' && base[3] <= '9') {
        return true;
    }
    return false;
}

void RedactPemBlocksLinear(std::string& s) {
    constexpr const char* kBegin = "-----BEGIN ";
    constexpr const char* kKeyEnd = "PRIVATE KEY-----";
    constexpr const char* kEnd = "-----END ";
    static constexpr const char* kReplacement = "[REDACTED_PRIVATE_KEY]";
    size_t pos = 0;
    while ((pos = s.find(kBegin, pos)) != std::string::npos) {
        size_t lineEnd = s.find('\n', pos);
        size_t keyTag = s.find(kKeyEnd, pos + 11);
        if (keyTag == std::string::npos || (lineEnd != std::string::npos && keyTag > lineEnd) || keyTag - pos > 80) {
            pos += 11;
            continue;
        }
        size_t headerDone = keyTag + 16;
        size_t endStart = s.find(kEnd, headerDone);
        if (endStart == std::string::npos) {
            // Truncated PEM private key (e.g. cut off by log truncation): still redact key body.
            size_t replaceEnd = headerDone;
            while (replaceEnd < s.size()) {
                char c = s[replaceEnd];
                if (c == '"' || c == '}') break;
                ++replaceEnd;
            }
            s.replace(pos, replaceEnd - pos, kReplacement);
            pos += std::char_traits<char>::length(kReplacement);
            continue;
        }
        size_t endLineEnd = s.find('\n', endStart);
        size_t endKeyTag = s.find(kKeyEnd, endStart + 9);
        if (endKeyTag == std::string::npos || (endLineEnd != std::string::npos && endKeyTag > endLineEnd)
            || endKeyTag - endStart > 80) {
            pos = headerDone;
            continue;
        }
        size_t replaceEnd = endKeyTag + 16;
        s.replace(pos, replaceEnd - pos, kReplacement);
        pos += std::char_traits<char>::length(kReplacement);
    }
}

}  // namespace

ExportPolicyDecision SecurityPolicy::EvaluateExportPath(
    const std::filesystem::path& workspaceRoot,
    const std::filesystem::path& candidatePath,
    bool allowExplicitOutsideWorkspace,
    bool allowSensitiveOverride) {
    ExportPolicyDecision d;
    std::error_code ec;

    if (workspaceRoot.empty()) {
        d.reasonCode = "NO_WORKSPACE";
        d.reasonMessage = "workspace root is not configured";
        return d;
    }

    auto canonRoot = std::filesystem::weakly_canonical(workspaceRoot, ec);
    if (ec) {
        d.reasonCode = "INVALID_WORKSPACE";
        d.reasonMessage = "failed to resolve workspace root";
        return d;
    }

    std::filesystem::path resolved = candidatePath.is_absolute()
                                         ? std::filesystem::weakly_canonical(candidatePath, ec)
                                         : std::filesystem::weakly_canonical(canonRoot / candidatePath, ec);
    if (ec) {
        d.reasonCode = "INVALID_PATH";
        d.reasonMessage = "failed to resolve candidate path";
        return d;
    }

    auto relPath = std::filesystem::relative(resolved, canonRoot, ec);
    std::string relStr = ec ? "" : relPath.generic_u8string();
    bool outsideWorkspace = ec || relStr.empty() || relStr == ".." || StartsWith(relStr, "../")
                            || resolved.root_name() != canonRoot.root_name();

    if (outsideWorkspace) {
        if (!allowExplicitOutsideWorkspace) {
            d.allowed = false;
            d.requiresExplicitOverride = true;
            d.reasonCode = "OUTSIDE_WORKSPACE";
            d.reasonMessage = "path is outside workspace root; explicit user approval is required";
            return d;
        }
        d.relativePath = resolved.filename().u8string();
    } else {
        d.relativePath = relStr;
    }

    auto segs = SplitPathSegments(d.relativePath);
    std::string fileName = segs.empty() ? resolved.filename().u8string() : segs.back();
    std::string lowerFile = Lower(fileName);

    // 1. Sensitive directories
    for (size_t i = 0; i + 1 < segs.size(); ++i) {
        std::string ls = Lower(segs[i]);
        if (ls == ".ssh" || ls == ".aws" || ls == ".gnupg" || ls == ".kube" || ls == ".git" || ls == ".rpa") {
            d.allowed = allowSensitiveOverride;
            d.requiresExplicitOverride = true;
            d.reasonCode = "SENSITIVE_DIR";
            d.reasonMessage = "sensitive directory blocked from external export: " + segs[i];
            return d;
        }
    }

    // Also inspect full resolved path segments for sensitive/hidden dirs even on explicit outside paths.
    const auto resolvedParent = resolved.parent_path();
    for (const auto& part : resolvedParent) {
        std::string lp = Lower(part.u8string());
        if (lp == ".ssh" || lp == ".aws" || lp == ".gnupg" || lp == ".kube"
            || (outsideWorkspace && (lp == ".git" || lp == ".rpa"))) {
            d.allowed = allowSensitiveOverride;
            d.requiresExplicitOverride = true;
            d.reasonCode = "SENSITIVE_HOME_DIR";
            d.reasonMessage = "user sensitive config directory blocked: " + part.u8string();
            return d;
        }
        if (outsideWorkspace && lp.size() > 1 && lp[0] == '.' && lp != ".." && !IsAllowedHiddenFile(lp)) {
            d.allowed = allowSensitiveOverride;
            d.requiresExplicitOverride = true;
            d.reasonCode = "HIDDEN_FILE_BLOCKED";
            d.reasonMessage = "hidden directory outside workspace blocked: " + part.u8string();
            return d;
        }
    }

    // 2. .env files (allow .env.example / .env.sample / .env.template)
    if (lowerFile == ".env" || (StartsWith(lowerFile, ".env.") && !IsAllowedHiddenFile(lowerFile))) {
        d.allowed = allowSensitiveOverride;
        d.requiresExplicitOverride = true;
        d.reasonCode = "SENSITIVE_ENV_FILE";
        d.reasonMessage = "environment secrets file blocked from external export: " + fileName;
        return d;
    }

    // 3. Private keys & keystores
    static const std::set<std::string> kKeyExts = {
        ".pem", ".key", ".p12", ".pfx", ".jks", ".keystore", ".kdbx", ".ppk", ".ovpn"
    };
    auto dotPos = lowerFile.find_last_of('.');
    std::string ext = (dotPos != std::string::npos) ? lowerFile.substr(dotPos) : "";
    if (kKeyExts.count(ext) > 0 || lowerFile == "id_rsa" || lowerFile == "id_ed25519"
        || lowerFile == "id_ecdsa" || lowerFile == "id_dsa" || EndsWith(lowerFile, "_rsa")
        || lowerFile == "private_key.enc") {
        d.allowed = allowSensitiveOverride;
        d.requiresExplicitOverride = true;
        d.reasonCode = "SENSITIVE_KEY_FILE";
        d.reasonMessage = "private key or certificate store blocked from external export: " + fileName;
        return d;
    }

    // 4. Credential / token / secret files
    if (lowerFile == ".npmrc" || lowerFile == ".pypirc" || lowerFile == ".netrc"
        || lowerFile == ".credentials.yaml" || lowerFile == "credentials.json"
        || lowerFile == "auth.json" || lowerFile == "secrets.json" || lowerFile == "secrets.yaml"
        || lowerFile == "secrets.yml" || lowerFile.find("credential") != std::string::npos
        || lowerFile.find("secret") != std::string::npos || lowerFile.find("api_key") != std::string::npos
        || lowerFile.find("apikey") != std::string::npos || lowerFile == "token.json") {
        d.allowed = allowSensitiveOverride;
        d.requiresExplicitOverride = true;
        d.reasonCode = "SENSITIVE_CREDENTIAL_FILE";
        d.reasonMessage = "credential or secret file blocked from external export: " + fileName;
        return d;
    }

    // 5. Non-allowlisted hidden files / directories
    for (const auto& seg : segs) {
        if (!seg.empty() && seg[0] == '.' && !IsAllowedHiddenFile(Lower(seg))) {
            d.allowed = allowSensitiveOverride;
            d.requiresExplicitOverride = true;
            d.reasonCode = "HIDDEN_FILE_BLOCKED";
            d.reasonMessage = "hidden file or directory outside allowlist: " + seg;
            return d;
        }
    }

    d.allowed = true;
    d.reasonCode = "OK";
    d.reasonMessage = "export allowed";
    return d;
}

bool SecurityPolicy::ValidateArtifactRelativePath(const std::string& rawPath,
                                                  std::string& normalizedOut,
                                                  std::string& reasonOut) {
    if (rawPath.empty() || rawPath.size() > 260) {
        reasonOut = "artifact path empty or too long";
        return false;
    }
    for (unsigned char c : rawPath) {
        if (c < 0x20 || c == 0x7F) {
            reasonOut = "artifact path contains control character";
            return false;
        }
        if (c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*') {
            reasonOut = "artifact path contains illegal filename character";
            return false;
        }
    }
    if (rawPath[0] == '/' || rawPath[0] == '\\') {
        reasonOut = "absolute artifact path forbidden";
        return false;
    }
    if (rawPath.find(':') != std::string::npos) {
        reasonOut = "drive letter or stream specifier forbidden in artifact path";
        return false;
    }

    std::string norm = rawPath;
    std::replace(norm.begin(), norm.end(), '\\', '/');
    if (norm.back() == '/' || norm.find("//") != std::string::npos) {
        reasonOut = "malformed artifact path";
        return false;
    }
    auto segs = SplitPathSegments(norm);
    if (segs.empty()) {
        reasonOut = "empty artifact path segments";
        return false;
    }
    for (const auto& seg : segs) {
        if (seg == "." || seg == "..") {
            reasonOut = "path traversal forbidden in artifact path";
            return false;
        }
        if (seg.back() == '.' || seg.back() == ' ') {
            reasonOut = "trailing dot or space forbidden in artifact path segment";
            return false;
        }
        if (IsWindowsReservedName(seg)) {
            reasonOut = "Windows reserved device name forbidden in artifact path: " + seg;
            return false;
        }
    }
    normalizedOut = norm;
    return true;
}

std::vector<SecretFinding> SecurityPolicy::ScanContentSecrets(const std::string& content) {
    std::vector<SecretFinding> findings;
    if (content.find("-----BEGIN ") != std::string::npos && content.find("PRIVATE KEY-----") != std::string::npos) {
        findings.push_back({"PEM_PRIVATE_KEY", "Detected PEM private key block"});
    }
    static const std::regex kOpenAiKey(R"(\bsk-(?:proj-)?[A-Za-z0-9_-]{20,}\b)");
    static const std::regex kGhToken(R"(\b(?:(?:ghp|gho|ghu|ghs|ghr)_[A-Za-z0-9]{20,}|github_pat_[A-Za-z0-9_]{20,})\b)");
    static const std::regex kAwsKey(R"(\bAKIA[0-9A-Z]{16}\b)");
    static const std::regex kGoogleKey(R"(\bAIza[0-9A-Za-z_-]{35}\b)");
    static const std::regex kSlackToken(R"(\bxox[baprs]-[A-Za-z0-9-]{10,}\b)");
    try {
        if (std::regex_search(content, kOpenAiKey)) {
            findings.push_back({"API_KEY_SK", "Detected sk-* API key pattern"});
        }
        if (std::regex_search(content, kGhToken)) {
            findings.push_back({"GITHUB_TOKEN", "Detected GitHub access token pattern"});
        }
        if (std::regex_search(content, kAwsKey)) {
            findings.push_back({"AWS_ACCESS_KEY", "Detected AWS access key ID pattern"});
        }
        if (std::regex_search(content, kGoogleKey)) {
            findings.push_back({"GOOGLE_API_KEY", "Detected Google API key pattern"});
        }
        if (std::regex_search(content, kSlackToken)) {
            findings.push_back({"SLACK_TOKEN", "Detected Slack token pattern"});
        }
    } catch (const std::regex_error&) {
        // Defensive guard against regex engine complexity limits on adversarial input
    }
    return findings;
}

std::string SecurityPolicy::RedactSecretsForLog(const std::string& text) {
    std::string out = text;
    // Linear O(N) PEM redaction avoids std::regex backtracking stack overflow on large keys/logs.
    RedactPemBlocksLinear(out);
    static const std::regex kBearer(R"((Bearer\s+)[A-Za-z0-9._\-]{8,})", std::regex::icase);
    static const std::regex kSk(R"(\bsk-(?:proj-)?[A-Za-z0-9_-]{16,}\b)");
    static const std::regex kGh(R"(\b(?:(?:ghp|gho|ghu|ghs|ghr)_[A-Za-z0-9]{16,}|github_pat_[A-Za-z0-9_]{16,})\b)");
    static const std::regex kGoogle(R"(\bAIza[0-9A-Za-z_-]{35}\b)");
    static const std::regex kSlack(R"(\bxox[baprs]-[A-Za-z0-9-]{10,}\b)");
    static const std::regex kKv(R"(((?:api[_-]?key|password|passwd|secret|access[_-]?token|x-rpa-token)["']?\s*[:=]\s*["']?)[^\s"',;}{\\]{6,})", std::regex::icase);

    try {
        out = std::regex_replace(out, kBearer, "$1[REDACTED]");
        out = std::regex_replace(out, kSk, "[REDACTED_API_KEY]");
        out = std::regex_replace(out, kGh, "[REDACTED_GH_TOKEN]");
        out = std::regex_replace(out, kGoogle, "[REDACTED_GOOGLE_KEY]");
        out = std::regex_replace(out, kSlack, "[REDACTED_SLACK_TOKEN]");
        out = std::regex_replace(out, kKv, "$1[REDACTED]");
    } catch (const std::regex_error&) {
        // Keep already-redacted output rather than crashing the host process
    }
    return out;
}

}  // namespace rpa
