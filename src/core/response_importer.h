#pragma once

#include "core/json.h"
#include "core/mime_detect.h"
#include "core/protocol.h"
#include "core/zip_store.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace rpa {

struct VerifiedArtifact {
    std::string id;
    std::string relativePath;
    std::filesystem::path isolatedAbsolutePath;
    std::string role;
    std::string mime;
    FileKind kind = FileKind::Binary;
    uint64_t sizeBytes = 0;
    std::string sha256;
    bool fromInlineFile = false;
    bool isZipArchive = false;
    std::vector<std::string> extractedZipEntries;
    std::vector<std::string> securityWarnings;

    Json toJson() const;
};

struct ArtifactScanResult {
    bool allDeclaredPresent = true;
    bool hasSecurityError = false;
    std::string errorCode;
    std::string errorMessage;
    std::vector<VerifiedArtifact> verifiedArtifacts;
    std::vector<std::string> missingDeclaredPaths;
    std::vector<std::string> incompleteDownloads;
    std::vector<std::string> warnings;

    Json toJson() const;
};

class ResponseImporter {
public:
    static std::filesystem::path TurnRequestDir(const std::filesystem::path& dataRoot,
                                                const std::string& sessionId,
                                                int turnNumber);
    static std::filesystem::path TurnResponseDir(const std::filesystem::path& dataRoot,
                                                 const std::string& sessionId,
                                                 int turnNumber);
    static std::filesystem::path TurnArtifactsDir(const std::filesystem::path& dataRoot,
                                                  const std::string& sessionId,
                                                  int turnNumber);

    static bool EnsureTurnDirectories(const std::filesystem::path& dataRoot,
                                      const std::string& sessionId,
                                      int turnNumber,
                                      std::string* err = nullptr);

    // Materializes explicit RPA/1 `inline_files` strictly inside the isolated turn artifacts directory.
    // NEVER writes to the real project workspace.
    static bool MaterializeInlineFiles(const std::filesystem::path& artifactsDir,
                                       const std::vector<InlineFileDecl>& inlineFiles,
                                       std::vector<VerifiedArtifact>& outCreated,
                                       std::string* err = nullptr);

    // Safely copies a manually imported file into turn artifactsDir (deduplicating colliding filenames).
    static bool ImportExternalFile(const std::filesystem::path& artifactsDir,
                                   const std::filesystem::path& sourceFile,
                                   std::filesystem::path& outSavedPath,
                                   std::string* err = nullptr);

    // Scans and validates turn artifacts against declared artifacts[], checks download stability,
    // computes SHA-256 & MIME, validates/extracts any ZIP archives securely, and writes receipt.json.
    static ArtifactScanResult ScanAndValidateArtifacts(
        const std::filesystem::path& responseDir,
        const std::vector<ArtifactDecl>& declaredArtifacts,
        const std::vector<InlineFileDecl>& inlineFiles = {},
        const ZipSecurityLimits& zipLimits = {});
};

}  // namespace rpa
