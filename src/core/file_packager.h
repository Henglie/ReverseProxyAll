#pragma once

#include "core/json.h"
#include "core/mime_detect.h"
#include "core/profile.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace rpa {

struct CandidateExportFile {
    std::filesystem::path sourcePath;
    std::string purpose = "context";
    int priority = 0;  // Higher priority gets standalone slot first in Mode B
    bool explicitOutsideApproved = false;
    bool explicitSensitiveApproved = false;
};

struct ManifestFileEntry {
    std::string id;
    std::string relativePath;
    std::string mime;
    FileKind kind = FileKind::Binary;
    uint64_t sizeBytes = 0;
    std::string sha256;
    std::string purpose;
    std::string transport;  // inline_text | standalone_attachment | aggregated_text | zip_store | skipped_unchanged | skipped_unsupported | blocked_policy
    bool aggregated = false;
    bool updatedThisTurn = true;
    std::string note;

    Json toJson() const;
};

struct PackagedTurnFiles {
    bool ok = true;
    InputMode effectiveMode = InputMode::PlainText;
    Json manifestJson;
    std::vector<ManifestFileEntry> entries;
    std::string inlinedTextBlock;
    std::vector<std::string> textBatches;                  // Mode A batch splits when exceeding budget
    std::vector<std::filesystem::path> uploadFilePaths;    // Mode B / Mode C actual files for user to upload
    std::vector<std::string> warnings;
    std::vector<std::string> blockedFiles;
    std::map<std::string, std::string> sentHashes;         // relativePath -> sha256
    bool requiresUserConfirmation = false;
};

struct PackageFilesRequest {
    std::string sessionId;
    int turnNumber = 1;
    ContextSyncMode syncMode = ContextSyncMode::Delta;
    WebProfile profile;
    std::filesystem::path workspaceRoot;
    std::filesystem::path turnRequestDir;
    std::string promptTextForZip;
    Json sessionContextJson;
    std::vector<CandidateExportFile> candidates;
    std::map<std::string, std::string> previousSentHashes;  // For SHA-256 delta skip
};

// Packages candidate files according to Mode A (PlainText), Mode B (LimitedFiles), or Mode C (ZipStore)
// and generates a unified Manifest + deterministic delta filtering + sensitive file protection.
PackagedTurnFiles PackageTurnFiles(const PackageFilesRequest& req);

}  // namespace rpa
