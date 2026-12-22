#include "core/response_importer.h"

#include "core/security_policy.h"
#include "core/sha256.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <set>

namespace rpa {

namespace {

std::string FormatTurnFolder(int turnNumber) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "turn-%04d", turnNumber);
    return buf;
}

bool IsIncompleteDownloadFile(const std::string& filename) {
    std::string low = filename;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    auto endsWith = [&](const char* suf) {
        size_t sl = std::char_traits<char>::length(suf);
        return low.size() >= sl && low.compare(low.size() - sl, sl, suf) == 0;
    };
    return endsWith(".crdownload") || endsWith(".part") || endsWith(".tmp") || endsWith(".download");
}

bool CanReadFileExclusiveSafe(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    return ifs.is_open() && ifs.good();
}

bool IsStrictlyInsideDir(const std::filesystem::path& canonBase, const std::filesystem::path& canonTarget) {
    std::string baseStr = canonBase.generic_u8string();
    std::string targetStr = canonTarget.generic_u8string();
    while (baseStr.size() > 1 && baseStr.back() == '/') baseStr.pop_back();
    if (targetStr.size() <= baseStr.size()) return false;
    if (targetStr.compare(0, baseStr.size(), baseStr) != 0) return false;
    return baseStr.back() == '/' || targetStr[baseStr.size()] == '/';
}

}  // namespace

Json VerifiedArtifact::toJson() const {
    Json j = Json::MakeObject();
    j["id"] = id;
    j["relative_path"] = relativePath;
    j["isolated_path"] = isolatedAbsolutePath.generic_u8string();
    j["role"] = role;
    j["mime"] = mime;
    j["file_kind"] = FileKindToString(kind);
    j["size_bytes"] = sizeBytes;
    j["sha256"] = sha256;
    j["from_inline_file"] = fromInlineFile;
    j["is_zip"] = isZipArchive;
    if (!extractedZipEntries.empty()) {
        Json arr = Json::MakeArray();
        for (const auto& e : extractedZipEntries) arr.push(e);
        j["extracted_zip_entries"] = std::move(arr);
    }
    if (!securityWarnings.empty()) {
        Json w = Json::MakeArray();
        for (const auto& s : securityWarnings) w.push(s);
        j["security_warnings"] = std::move(w);
    }
    return j;
}

Json ArtifactScanResult::toJson() const {
    Json j = Json::MakeObject();
    j["all_declared_present"] = allDeclaredPresent;
    j["has_security_error"] = hasSecurityError;
    if (!errorCode.empty()) j["error_code"] = errorCode;
    if (!errorMessage.empty()) j["error_message"] = errorMessage;

    Json arts = Json::MakeArray();
    for (const auto& a : verifiedArtifacts) arts.push(a.toJson());
    j["artifacts"] = std::move(arts);

    Json miss = Json::MakeArray();
    for (const auto& m : missingDeclaredPaths) miss.push(m);
    j["missing_declared"] = std::move(miss);

    Json inc = Json::MakeArray();
    for (const auto& f : incompleteDownloads) inc.push(f);
    j["incomplete_downloads"] = std::move(inc);

    Json warns = Json::MakeArray();
    for (const auto& w : warnings) warns.push(w);
    j["warnings"] = std::move(warns);
    return j;
}

std::filesystem::path ResponseImporter::TurnRequestDir(const std::filesystem::path& dataRoot,
                                                       const std::string& sessionId,
                                                       int turnNumber) {
    return dataRoot / "sessions" / std::filesystem::u8path(sessionId) / "requests" / FormatTurnFolder(turnNumber);
}

std::filesystem::path ResponseImporter::TurnResponseDir(const std::filesystem::path& dataRoot,
                                                        const std::string& sessionId,
                                                        int turnNumber) {
    return dataRoot / "sessions" / std::filesystem::u8path(sessionId) / "responses" / FormatTurnFolder(turnNumber);
}

std::filesystem::path ResponseImporter::TurnArtifactsDir(const std::filesystem::path& dataRoot,
                                                         const std::string& sessionId,
                                                         int turnNumber) {
    return TurnResponseDir(dataRoot, sessionId, turnNumber) / "artifacts";
}

bool ResponseImporter::EnsureTurnDirectories(const std::filesystem::path& dataRoot,
                                             const std::string& sessionId,
                                             int turnNumber,
                                             std::string* err) {
    std::error_code ec;
    std::filesystem::create_directories(TurnRequestDir(dataRoot, sessionId, turnNumber) / "attachments", ec);
    if (ec) {
        if (err) *err = "failed creating turn request directories";
        return false;
    }
    std::filesystem::create_directories(TurnArtifactsDir(dataRoot, sessionId, turnNumber), ec);
    if (ec) {
        if (err) *err = "failed creating turn response directories";
        return false;
    }
    return true;
}

bool ResponseImporter::MaterializeInlineFiles(const std::filesystem::path& artifactsDir,
                                              const std::vector<InlineFileDecl>& inlineFiles,
                                              std::vector<VerifiedArtifact>& outCreated,
                                              std::string* err) {
    std::error_code ec;
    std::filesystem::create_directories(artifactsDir, ec);
    auto canonBase = std::filesystem::weakly_canonical(artifactsDir, ec);
    if (ec) {
        if (err) *err = "failed canonicalizing isolated artifacts directory";
        return false;
    }

    int idx = 0;
    for (const auto& f : inlineFiles) {
        ++idx;
        std::string normPath, reason;
        if (!SecurityPolicy::ValidateArtifactRelativePath(f.path, normPath, reason)) {
            if (err) *err = "unsafe inline_file path: " + reason;
            return false;
        }
        auto target = std::filesystem::weakly_canonical(canonBase / std::filesystem::u8path(normPath), ec);
        if (ec || !IsStrictlyInsideDir(canonBase, target)) {
            if (err) *err = "inline_file target escapes isolated artifacts directory";
            return false;
        }
        std::filesystem::create_directories(target.parent_path(), ec);
        std::ofstream ofs(target, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            if (err) *err = "failed writing inline_file: " + normPath;
            return false;
        }
        ofs.write(f.content.data(), static_cast<std::streamsize>(f.content.size()));
        ofs.close();

        VerifiedArtifact va;
        va.id = "inline_" + std::to_string(idx);
        va.relativePath = normPath;
        va.isolatedAbsolutePath = target;
        va.role = "code";
        MimeInfo mi = DetectMimeFromBytes(reinterpret_cast<const uint8_t*>(f.content.data()), f.content.size(), normPath);
        va.mime = mi.mime;
        va.kind = mi.kind;
        va.sizeBytes = f.content.size();
        va.sha256 = Sha256::Hex(f.content);
        va.fromInlineFile = true;
        outCreated.push_back(std::move(va));
    }
    return true;
}

bool ResponseImporter::ImportExternalFile(const std::filesystem::path& artifactsDir,
                                          const std::filesystem::path& sourceFile,
                                          std::filesystem::path& outSavedPath,
                                          std::string* err) {
    std::error_code ec;
    if (!std::filesystem::exists(sourceFile, ec) || !std::filesystem::is_regular_file(sourceFile, ec)) {
        if (err) *err = "source file does not exist";
        return false;
    }
    std::filesystem::create_directories(artifactsDir, ec);

    std::string rawName = sourceFile.filename().u8string();
    std::string normName, reason;
    if (!SecurityPolicy::ValidateArtifactRelativePath(rawName, normName, reason)) {
        if (err) *err = "unsafe filename: " + reason;
        return false;
    }

    // Check if an identical file (by SHA-256) already exists at destination to handle duplicate imports cleanly.
    std::filesystem::path candidate = artifactsDir / std::filesystem::u8path(normName);
    if (std::filesystem::exists(candidate, ec)) {
        std::string srcHash, dstHash;
        if (Sha256::FileHex(sourceFile, srcHash) && Sha256::FileHex(candidate, dstHash) && srcHash == dstHash) {
            outSavedPath = candidate;
            return true;  // Idempotent duplicate import
        }
        // Handle filename collision without silent overwrite by appending _1, _2...
        std::string stem = candidate.stem().u8string();
        std::string ext = candidate.extension().u8string();
        int n = 1;
        do {
            candidate = artifactsDir / std::filesystem::u8path(stem + "_" + std::to_string(n) + ext);
            ++n;
        } while (std::filesystem::exists(candidate, ec) && n < 10000);
    }

    std::filesystem::copy_file(sourceFile, candidate, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        if (err) *err = "failed copying imported file into isolated artifacts directory";
        return false;
    }
    outSavedPath = candidate;
    return true;
}

ArtifactScanResult ResponseImporter::ScanAndValidateArtifacts(
    const std::filesystem::path& responseDir,
    const std::vector<ArtifactDecl>& declaredArtifacts,
    const std::vector<InlineFileDecl>& inlineFiles,
    const ZipSecurityLimits& zipLimits) {
    ArtifactScanResult res;
    std::filesystem::path artifactsDir = responseDir / "artifacts";
    std::error_code ec;
    std::filesystem::create_directories(artifactsDir, ec);
    auto canonBase = std::filesystem::weakly_canonical(artifactsDir, ec);

    // 1. Materialize inline_files first (isolated only).
    if (!inlineFiles.empty()) {
        std::string matErr;
        if (!MaterializeInlineFiles(artifactsDir, inlineFiles, res.verifiedArtifacts, &matErr)) {
            res.hasSecurityError = true;
            res.errorCode = "INLINE_FILE_ERROR";
            res.errorMessage = matErr;
            res.allDeclaredPresent = false;
            return res;
        }
    }

    // Track already-materialized relative paths so we don't duplicate.
    std::set<std::string> alreadyRecorded;
    for (const auto& va : res.verifiedArtifacts) alreadyRecorded.insert(va.relativePath);

    // 2. Scan for incomplete downloads inside artifactsDir (never throw on unreadable dirs).
    {
        std::error_code itEc;
        auto it = std::filesystem::recursive_directory_iterator(
            artifactsDir, std::filesystem::directory_options::skip_permission_denied, itEc);
        const auto endIt = std::filesystem::recursive_directory_iterator();
        while (!itEc && it != endIt) {
            std::error_code relEc;
            auto rel = std::filesystem::relative(it->path(), artifactsDir, relEc).generic_u8string();
            if (!relEc && !(rel.rfind("_extracted/", 0) == 0 || rel == "_extracted")) {
                std::error_code fileEc;
                if (it->is_regular_file(fileEc) && !fileEc) {
                    if (IsIncompleteDownloadFile(it->path().filename().u8string())) {
                        res.incompleteDownloads.push_back(rel);
                        res.warnings.push_back("Incomplete browser download detected: " + rel);
                    }
                }
            }
            it.increment(itEc);
            if (itEc) {
                itEc.clear();
                break;
            }
        }
    }

    auto makeUniqueExtractSubdir = [](const std::string& normRelPath) -> std::string {
        std::string s = normRelPath;
        auto dot = s.find_last_of('.');
        auto slash = s.find_last_of('/');
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
            s = s.substr(0, dot);
        }
        std::string out;
        out.reserve(s.size());
        for (unsigned char c : s) {
            if (c == '/' || c == '\\') {
                out += "__";
            } else if (std::isalnum(c) || c == '_' || c == '-' || c == '.') {
                out.push_back(static_cast<char>(c));
            } else {
                out.push_back('_');
            }
        }
        while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
        return out.empty() ? "archive" : out;
    };

    auto processArtifactFile = [&](const std::string& id,
                                   const std::string& normRelPath,
                                   const std::string& role,
                                   const std::string& expectedSha256,
                                   bool isDeclared) -> bool {
        auto fullPath = std::filesystem::weakly_canonical(canonBase / std::filesystem::u8path(normRelPath), ec);
        if (ec || !IsStrictlyInsideDir(canonBase, fullPath)) {
            res.hasSecurityError = true;
            res.errorCode = "ARTIFACT_PATH_ESCAPE";
            res.errorMessage = "artifact path escapes isolated turn directory: " + normRelPath;
            return false;
        }
        if (!std::filesystem::exists(fullPath, ec) || !std::filesystem::is_regular_file(fullPath, ec)) {
            if (isDeclared) {
                res.missingDeclaredPaths.push_back(normRelPath);
                res.allDeclaredPresent = false;
            }
            return true;
        }
        if (!CanReadFileExclusiveSafe(fullPath)) {
            res.incompleteDownloads.push_back(normRelPath);
            res.allDeclaredPresent = false;
            res.warnings.push_back("Artifact file is currently locked or still writing: " + normRelPath);
            return true;
        }

        VerifiedArtifact va;
        va.id = id;
        va.relativePath = normRelPath;
        va.isolatedAbsolutePath = fullPath;
        va.role = role;
        va.sizeBytes = std::filesystem::file_size(fullPath, ec);
        MimeInfo mi = DetectMimeFromFile(fullPath);
        va.mime = mi.mime;
        va.kind = mi.kind;
        std::string hashErr;
        if (!Sha256::FileHex(fullPath, va.sha256, &hashErr)) {
            res.warnings.push_back("Failed hashing artifact " + normRelPath + ": " + hashErr);
            res.allDeclaredPresent = false;
            return true;
        }
        if (!expectedSha256.empty()) {
            std::string expLow = expectedSha256;
            std::transform(expLow.begin(), expLow.end(), expLow.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            if (expLow != va.sha256) {
                res.hasSecurityError = true;
                res.errorCode = "ARTIFACT_HASH_MISMATCH";
                res.errorMessage = "SHA-256 mismatch on declared artifact: " + normRelPath;
                return false;
            }
        }

        // If artifact is a ZIP archive, inspect & safely extract into isolated _extracted/<unique_key>/!
        if (mi.mime == "application/zip") {
            va.isZipArchive = true;
            auto extractDir = artifactsDir / "_extracted" / std::filesystem::u8path(makeUniqueExtractSubdir(normRelPath));
            ZipExtractResult zres = SafeExtractZipFile(fullPath, extractDir, zipLimits);
            if (!zres.ok) {
                res.hasSecurityError = true;
                res.errorCode = zres.errorCode;
                res.errorMessage = "Malicious or unsafe response ZIP (" + normRelPath + "): " + zres.errorMessage;
                return false;
            }
            va.extractedZipEntries = zres.extractedRelativePaths;
            va.securityWarnings = zres.warnings;
            for (const auto& w : zres.warnings) {
                res.warnings.push_back("ZIP security warning [" + normRelPath + "]: " + w);
            }
        }

        alreadyRecorded.insert(normRelPath);
        res.verifiedArtifacts.push_back(std::move(va));
        return true;
    };

    // 3. Validate all declared artifacts strictly.
    for (const auto& decl : declaredArtifacts) {
        std::string normPath, reason;
        if (!SecurityPolicy::ValidateArtifactRelativePath(decl.path, normPath, reason)) {
            res.hasSecurityError = true;
            res.errorCode = "INVALID_ARTIFACT_PATH";
            res.errorMessage = reason;
            res.allDeclaredPresent = false;
            return res;
        }
        if (alreadyRecorded.count(normPath) > 0) {
            // Declared artifact overlaps a materialized inline_file: still enforce sha256, metadata & ZIP inspection!
            for (auto& existing : res.verifiedArtifacts) {
                if (existing.relativePath != normPath) continue;
                if (!decl.id.empty()) existing.id = decl.id;
                if (!decl.role.empty()) existing.role = decl.role;
                if (!decl.sha256.empty()) {
                    std::string expLow = decl.sha256;
                    std::transform(expLow.begin(), expLow.end(), expLow.begin(), [](unsigned char c) {
                        return static_cast<char>(std::tolower(c));
                    });
                    if (expLow != existing.sha256) {
                        res.hasSecurityError = true;
                        res.errorCode = "ARTIFACT_HASH_MISMATCH";
                        res.errorMessage = "SHA-256 mismatch on declared artifact: " + normPath;
                        res.allDeclaredPresent = false;
                        return res;
                    }
                }
                if (existing.mime == "application/zip" && !existing.isZipArchive) {
                    existing.isZipArchive = true;
                    auto extractDir = artifactsDir / "_extracted"
                                      / std::filesystem::u8path(makeUniqueExtractSubdir(normPath));
                    ZipExtractResult zres = SafeExtractZipFile(existing.isolatedAbsolutePath, extractDir, zipLimits);
                    if (!zres.ok) {
                        res.hasSecurityError = true;
                        res.errorCode = zres.errorCode;
                        res.errorMessage = "Malicious or unsafe response ZIP (" + normPath + "): " + zres.errorMessage;
                        res.allDeclaredPresent = false;
                        return res;
                    }
                    existing.extractedZipEntries = zres.extractedRelativePaths;
                    existing.securityWarnings = zres.warnings;
                    for (const auto& w : zres.warnings) {
                        res.warnings.push_back("ZIP security warning [" + normPath + "]: " + w);
                    }
                }
                break;
            }
            continue;
        }
        if (!processArtifactFile(decl.id, normPath, decl.role, decl.sha256, true)) {
            res.allDeclaredPresent = false;
            return res;
        }
    }

    // 4. Also register any extra user-dropped files in artifactsDir as undeclared verified artifacts.
    int extraIdx = 0;
    {
        std::error_code itEc;
        auto it = std::filesystem::recursive_directory_iterator(
            artifactsDir, std::filesystem::directory_options::skip_permission_denied, itEc);
        const auto endIt = std::filesystem::recursive_directory_iterator();
        while (!itEc && it != endIt) {
            std::error_code fileEc;
            if (it->is_regular_file(fileEc) && !fileEc) {
                std::error_code relEc;
                auto rel = std::filesystem::relative(it->path(), artifactsDir, relEc).generic_u8string();
                if (!relEc && !(rel.rfind("_extracted/", 0) == 0 || rel == "_extracted")
                    && !IsIncompleteDownloadFile(it->path().filename().u8string())
                    && alreadyRecorded.count(rel) == 0) {
                    ++extraIdx;
                    if (!processArtifactFile("dropped_" + std::to_string(extraIdx), rel, "output", "", false)) {
                        return res;
                    }
                }
            }
            it.increment(itEc);
            if (itEc) {
                itEc.clear();
                break;
            }
        }
    }

    if (!res.incompleteDownloads.empty()) {
        res.allDeclaredPresent = false;
    }

    // Write receipt.json for audit & recovery.
    std::ofstream rfs(responseDir / "receipt.json", std::ios::binary | std::ios::trunc);
    if (rfs.is_open()) {
        std::string dumped = res.toJson().dump(2);
        rfs.write(dumped.data(), static_cast<std::streamsize>(dumped.size()));
    }

    return res;
}

}  // namespace rpa
