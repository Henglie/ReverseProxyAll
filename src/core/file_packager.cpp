#include "core/file_packager.h"

#include "core/security_policy.h"
#include "core/sha256.h"
#include "core/zip_store.h"

#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>

namespace rpa {

namespace {

bool ReadAllBytes(const std::filesystem::path& p, std::vector<uint8_t>& out, uint64_t hardMaxBytes) {
    std::error_code ec;
    auto sz = std::filesystem::file_size(p, ec);
    if (ec || sz > hardMaxBytes) return false;
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs.is_open()) return false;
    out.resize(static_cast<size_t>(sz));
    if (sz > 0) {
        ifs.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz));
        if (!ifs) return false;
    }
    return true;
}

std::string EscapeCodeFencesInData(const std::string& raw, bool& escapedAny) {
    escapedAny = false;
    std::string out = raw;
    auto replaceAll = [&](const std::string& from, const std::string& to) {
        size_t pos = 0;
        while ((pos = out.find(from, pos)) != std::string::npos) {
            out.replace(pos, from.size(), to);
            pos += to.size();
            escapedAny = true;
        }
    };
    replaceAll("```", "` ` `");
    replaceAll("--- END FILE:", "- - - END FILE:");
    return out;
}

std::string MakeFileBlock(const std::string& relPath,
                          const std::string& sha256,
                          const std::string& mime,
                          const std::string& textContent) {
    bool escaped = false;
    std::string safeContent = EscapeCodeFencesInData(textContent, escaped);
    std::ostringstream oss;
    oss << "--- FILE: " << relPath << " (" << mime << ", sha256:" << sha256.substr(0, 12) << ") ---\n"
        << safeContent;
    if (!safeContent.empty() && safeContent.back() != '\n') oss << "\n";
    oss << "--- END FILE: " << relPath << " ---\n";
    return oss.str();
}

std::string SafeFlatFilename(const std::string& relPath, int idx) {
    std::string name = relPath;
    std::replace(name.begin(), name.end(), '/', '_');
    std::replace(name.begin(), name.end(), '\\', '_');
    if (name.size() > 100) {
        size_t start = name.size() - 100;
        while (start < name.size() && (static_cast<unsigned char>(name[start]) & 0xC0) == 0x80) {
            ++start;
        }
        name = name.substr(start);
    }
    return std::to_string(idx) + "_" + name;
}

}  // namespace

Json ManifestFileEntry::toJson() const {
    Json j = Json::MakeObject();
    j["id"] = id;
    j["relative_path"] = relativePath;
    j["mime"] = mime;
    j["file_kind"] = FileKindToString(kind);
    j["size_bytes"] = sizeBytes;
    j["sha256"] = sha256;
    j["purpose"] = purpose;
    j["transport"] = transport;
    j["aggregated"] = aggregated;
    j["updated_this_turn"] = updatedThisTurn;
    if (!note.empty()) j["note"] = note;
    return j;
}

PackagedTurnFiles PackageTurnFiles(const PackageFilesRequest& req) {
    PackagedTurnFiles res;
    res.effectiveMode = req.profile.inputMode;
    res.requiresUserConfirmation = req.profile.requireExportConfirmation;

    // ZIP mode requires explicit supportsZip opt-in; downgrade safely if disabled.
    if (res.effectiveMode == InputMode::ZipStore && !req.profile.supportsZip) {
        res.warnings.push_back("Profile has supports_zip=false; downgraded from zip_store to limited_files.");
        res.effectiveMode = InputMode::LimitedFiles;
    }

    const uint64_t maxSingleBytes = static_cast<uint64_t>(req.profile.maxFileSizeMb) * 1024ULL * 1024ULL;
    const uint64_t maxZipBytes = static_cast<uint64_t>(req.profile.maxZipTotalMb) * 1024ULL * 1024ULL;

    struct LoadedFile {
        CandidateExportFile cand;
        ManifestFileEntry meta;
        std::vector<uint8_t> bytes;
        bool eligible = false;
    };

    std::vector<LoadedFile> loaded;
    std::set<std::string> seenLowerRelPaths;
    int fileCounter = 0;

    auto deduplicateRelPath = [&](const std::string& rawRel) -> std::string {
        auto toLower = [](std::string s) {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            return s;
        };
        if (seenLowerRelPaths.insert(toLower(rawRel)).second) return rawRel;
        auto slash = rawRel.find_last_of('/');
        auto dot = rawRel.find_last_of('.');
        std::string stem = rawRel;
        std::string ext;
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
            stem = rawRel.substr(0, dot);
            ext = rawRel.substr(dot);
        }
        for (int n = 2; n < 10000; ++n) {
            std::string candidate = stem + "_" + std::to_string(n) + ext;
            if (seenLowerRelPaths.insert(toLower(candidate)).second) return candidate;
        }
        return rawRel;
    };

    for (const auto& cand : req.candidates) {
        ++fileCounter;
        LoadedFile lf;
        lf.cand = cand;
        lf.meta.id = "f_" + std::to_string(fileCounter);
        lf.meta.purpose = cand.purpose;

        auto decision = SecurityPolicy::EvaluateExportPath(
            req.workspaceRoot, cand.sourcePath, cand.explicitOutsideApproved, cand.explicitSensitiveApproved);
        std::string baseRel = decision.relativePath.empty() ? cand.sourcePath.filename().u8string() : decision.relativePath;
        lf.meta.relativePath = decision.allowed ? deduplicateRelPath(baseRel) : baseRel;

        if (!decision.allowed) {
            lf.meta.transport = "blocked_policy";
            lf.meta.note = decision.reasonCode + ": " + decision.reasonMessage;
            res.blockedFiles.push_back(lf.meta.relativePath + " (" + decision.reasonCode + ")");
            res.warnings.push_back("Blocked sensitive/restricted file: " + lf.meta.relativePath + " [" + decision.reasonCode + "]");
            res.entries.push_back(lf.meta);
            continue;
        }

        std::error_code ec;
        std::filesystem::path absPath = cand.sourcePath.is_absolute()
                                            ? cand.sourcePath
                                            : (req.workspaceRoot / cand.sourcePath);
        if (!std::filesystem::exists(absPath, ec) || !std::filesystem::is_regular_file(absPath, ec)) {
            lf.meta.transport = "skipped_missing";
            lf.meta.note = "file does not exist or is not a regular file";
            res.warnings.push_back("Missing file skipped: " + lf.meta.relativePath);
            res.entries.push_back(lf.meta);
            continue;
        }

        lf.meta.sizeBytes = std::filesystem::file_size(absPath, ec);
        if (lf.meta.sizeBytes > maxSingleBytes) {
            lf.meta.transport = "skipped_oversize";
            lf.meta.note = "exceeds max_file_size_mb (" + std::to_string(req.profile.maxFileSizeMb) + " MB)";
            res.warnings.push_back("Oversized file skipped (choose batching or raise budget): " + lf.meta.relativePath);
            res.entries.push_back(lf.meta);
            continue;
        }

        if (!ReadAllBytes(absPath, lf.bytes, maxSingleBytes)) {
            lf.meta.transport = "skipped_read_error";
            lf.meta.note = "failed reading file bytes";
            res.warnings.push_back("Failed reading file: " + lf.meta.relativePath);
            res.entries.push_back(lf.meta);
            continue;
        }

        MimeInfo mi = DetectMimeFromBytes(lf.bytes.data(), lf.bytes.size(), lf.meta.relativePath);
        lf.meta.mime = mi.mime;
        lf.meta.kind = mi.kind;
        lf.meta.sha256 = Sha256::Hex(lf.bytes.data(), lf.bytes.size());

        // Scan text content for leaked secrets.
        if (mi.kind == FileKind::Text && !cand.explicitSensitiveApproved) {
            std::string txt(reinterpret_cast<const char*>(lf.bytes.data()), lf.bytes.size());
            auto secrets = SecurityPolicy::ScanContentSecrets(txt);
            if (!secrets.empty()) {
                lf.meta.transport = "blocked_policy";
                lf.meta.note = "CONTENT_SECRET_DETECTED: " + secrets[0].ruleId;
                res.blockedFiles.push_back(lf.meta.relativePath + " (" + secrets[0].ruleId + ")");
                res.warnings.push_back("Blocked file containing detected secret (" + secrets[0].ruleId + "): " + lf.meta.relativePath);
                res.entries.push_back(lf.meta);
                continue;
            }
        }

        // SHA-256 delta deduplication (only in Delta mode).
        if (req.syncMode == ContextSyncMode::Delta) {
            auto prevIt = req.previousSentHashes.find(lf.meta.relativePath);
            if (prevIt != req.previousSentHashes.end() && prevIt->second == lf.meta.sha256) {
                lf.meta.updatedThisTurn = false;
                lf.meta.transport = "skipped_unchanged";
                lf.meta.note = "unchanged SHA-256 in delta mode; omitted from redundant upload";
                res.entries.push_back(lf.meta);
                res.sentHashes[lf.meta.relativePath] = lf.meta.sha256;
                continue;
            }
        }

        lf.eligible = true;
        loaded.push_back(std::move(lf));
    }

    std::filesystem::path attachDir = req.turnRequestDir / "attachments";
    std::error_code ec;
    if (!req.turnRequestDir.empty()) {
        std::filesystem::remove_all(attachDir, ec);
        ec.clear();
        std::filesystem::create_directories(attachDir, ec);
    }

    // ─── MODE A: Plain Text ─────────────────────────────────────────────
    if (res.effectiveMode == InputMode::PlainText) {
        const size_t maxBatchChars = static_cast<size_t>(std::max(4000, req.profile.textBatchMaxChars));
        std::string currentBatch;

        for (auto& lf : loaded) {
            if (lf.meta.kind != FileKind::Text) {
                lf.meta.transport = "skipped_unsupported";
                lf.meta.note = "binary/image file cannot be faithfully sent in plain_text mode";
                res.warnings.push_back("Multimodal/binary file '" + lf.meta.relativePath
                                       + "' skipped in plain_text mode; switch profile to limited_files or zip_store.");
                res.entries.push_back(lf.meta);
                continue;
            }

            std::string txt(reinterpret_cast<const char*>(lf.bytes.data()), lf.bytes.size());
            std::string block = MakeFileBlock(lf.meta.relativePath, lf.meta.sha256, lf.meta.mime, txt);

            if (block.size() > maxBatchChars) {
                // Never silently truncate! Split into explicit numbered chunks or warn user.
                lf.meta.transport = "inline_text";
                lf.meta.note = "exceeds single batch budget; split into explicit parts";
                res.warnings.push_back("Large text file '" + lf.meta.relativePath
                                       + "' split across multiple copy batches (no silent truncation).");
                if (!currentBatch.empty()) {
                    res.textBatches.push_back(currentBatch);
                    currentBatch.clear();
                }
                const size_t chunkBudget = (maxBatchChars > 512) ? (maxBatchChars - 256) : maxBatchChars;
                std::vector<std::string> chunks;
                size_t offset = 0;
                while (offset < txt.size()) {
                    size_t take = std::min(chunkBudget, txt.size() - offset);
                    if (offset + take < txt.size()) {
                        // Back up to a valid UTF-8 codepoint boundary so multibyte chars are never split.
                        size_t endPos = offset + take;
                        while (endPos > offset && (static_cast<unsigned char>(txt[endPos]) & 0xC0) == 0x80) {
                            --endPos;
                        }
                        if (endPos > offset) take = endPos - offset;
                    }
                    chunks.push_back(txt.substr(offset, take));
                    offset += take;
                }
                const size_t totalParts = chunks.size();
                for (size_t pi = 0; pi < totalParts; ++pi) {
                    std::string partHeader = lf.meta.relativePath + "#part" + std::to_string(pi + 1)
                                             + "/" + std::to_string(totalParts);
                    res.textBatches.push_back(MakeFileBlock(partHeader, lf.meta.sha256, lf.meta.mime, chunks[pi]));
                }
            } else {
                if (!currentBatch.empty() && currentBatch.size() + block.size() > maxBatchChars) {
                    res.textBatches.push_back(currentBatch);
                    currentBatch.clear();
                }
                currentBatch += block;
                lf.meta.transport = "inline_text";
            }
            res.sentHashes[lf.meta.relativePath] = lf.meta.sha256;
            res.entries.push_back(lf.meta);
        }
        if (!currentBatch.empty()) {
            res.textBatches.push_back(currentBatch);
        }
        if (!res.textBatches.empty()) {
            res.inlinedTextBlock = res.textBatches[0];
            if (res.textBatches.size() > 1) {
                res.warnings.push_back("Plain-text payload split into " + std::to_string(res.textBatches.size())
                                       + " batches to respect text_batch_max_chars without truncation.");
                // Persist overflow batches (2..N) in attachments/ so no batch is ever silently lost.
                if (!req.turnRequestDir.empty()) {
                    for (size_t bi = 1; bi < res.textBatches.size(); ++bi) {
                        std::string fname = "batch_" + std::to_string(bi + 1) + "_of_" + std::to_string(res.textBatches.size()) + ".txt";
                        std::filesystem::path bp = attachDir / fname;
                        std::ofstream bfs(bp, std::ios::binary | std::ios::trunc);
                        bfs.write(res.textBatches[bi].data(), static_cast<std::streamsize>(res.textBatches[bi].size()));
                        if (bfs.good()) {
                            res.uploadFilePaths.push_back(bp);
                        } else {
                            res.ok = false;
                            res.warnings.push_back("Failed writing overflow text batch file: " + fname);
                        }
                    }
                }
            }
        }
    }
    // ─── MODE B: Limited Files (n-1 standalone + 1 aggregate slot) ──────
    else if (res.effectiveMode == InputMode::LimitedFiles) {
        const size_t maxFiles = static_cast<size_t>(std::max(1, req.profile.maxFiles));

        // Deterministic priority sort: images/binaries & high-priority files first.
        std::stable_sort(loaded.begin(), loaded.end(), [](const LoadedFile& a, const LoadedFile& b) {
            if (a.cand.priority != b.cand.priority) return a.cand.priority > b.cand.priority;
            bool aNonText = (a.meta.kind != FileKind::Text);
            bool bNonText = (b.meta.kind != FileKind::Text);
            if (aNonText != bNonText) return aNonText > bNonText;
            return a.meta.sizeBytes > b.meta.sizeBytes;
        });

        // Filter images if profile says supports_images = false.
        std::vector<LoadedFile*> sendable;
        for (auto& lf : loaded) {
            if (lf.meta.kind == FileKind::Image && !req.profile.supportsImages) {
                lf.meta.transport = "skipped_unsupported";
                lf.meta.note = "profile does not support image attachments";
                res.warnings.push_back("Image '" + lf.meta.relativePath + "' skipped because supports_images=false.");
                res.entries.push_back(lf.meta);
                continue;
            }
            sendable.push_back(&lf);
        }

        // Case 1: All files fit in maxFiles -> no need to fabricate a useless aggregate file!
        if (sendable.size() <= maxFiles) {
            int idx = 0;
            for (auto* lf : sendable) {
                ++idx;
                std::filesystem::path dst = attachDir / SafeFlatFilename(lf->meta.relativePath, idx);
                std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
                if (!lf->bytes.empty()) {
                    ofs.write(reinterpret_cast<const char*>(lf->bytes.data()), static_cast<std::streamsize>(lf->bytes.size()));
                }
                if (!ofs.good()) {
                    res.ok = false;
                    res.warnings.push_back("Failed writing attachment file: " + dst.filename().u8string());
                    lf->meta.transport = "skipped_write_error";
                    res.entries.push_back(lf->meta);
                    continue;
                }
                lf->meta.transport = "standalone_attachment";
                lf->meta.aggregated = false;
                res.uploadFilePaths.push_back(dst);
                res.sentHashes[lf->meta.relativePath] = lf->meta.sha256;
                res.entries.push_back(lf->meta);
            }
        } else {
            // Case 2: Need slot budgeting (n-1 standalone + 1 aggregate text slot; handles n=1 cleanly).
            size_t standaloneSlots = req.profile.reserveAggregateSlot ? (maxFiles > 1 ? maxFiles - 1 : 0) : maxFiles;

            std::vector<LoadedFile*> standaloneList;
            std::vector<LoadedFile*> textOverflow;
            std::vector<LoadedFile*> binaryOverflow;

            for (auto* lf : sendable) {
                if (standaloneList.size() < standaloneSlots) {
                    standaloneList.push_back(lf);
                } else if (lf->meta.kind == FileKind::Text) {
                    textOverflow.push_back(lf);
                } else {
                    // Never concatenate binary files into aggregate text!
                    binaryOverflow.push_back(lf);
                }
            }

            // If n=1 and reserveAggregateSlot=true, and there are NO text files to aggregate,
            // give the single slot to the highest-priority binary file instead of wasting the slot.
            if (standaloneList.empty() && textOverflow.empty() && !binaryOverflow.empty()) {
                standaloneList.push_back(binaryOverflow.front());
                binaryOverflow.erase(binaryOverflow.begin());
            }

            int idx = 0;
            for (auto* lf : standaloneList) {
                ++idx;
                std::filesystem::path dst = attachDir / SafeFlatFilename(lf->meta.relativePath, idx);
                std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
                if (!lf->bytes.empty()) {
                    ofs.write(reinterpret_cast<const char*>(lf->bytes.data()), static_cast<std::streamsize>(lf->bytes.size()));
                }
                if (!ofs.good()) {
                    res.ok = false;
                    res.warnings.push_back("Failed writing attachment file: " + dst.filename().u8string());
                    lf->meta.transport = "skipped_write_error";
                    res.entries.push_back(lf->meta);
                    continue;
                }
                lf->meta.transport = "standalone_attachment";
                lf->meta.aggregated = false;
                res.uploadFilePaths.push_back(dst);
                res.sentHashes[lf->meta.relativePath] = lf->meta.sha256;
                res.entries.push_back(lf->meta);
            }

            // Aggregate remaining text files into the reserved final slot (respecting maxSingleBytes!).
            if (!textOverflow.empty() && res.uploadFilePaths.size() < maxFiles) {
                std::string aggContent;
                bool anyAggregated = false;
                for (auto* lf : textOverflow) {
                    std::string txt(reinterpret_cast<const char*>(lf->bytes.data()), lf->bytes.size());
                    std::string block = MakeFileBlock(lf->meta.relativePath, lf->meta.sha256, lf->meta.mime, txt);
                    if (aggContent.size() + block.size() > maxSingleBytes) {
                        lf->meta.transport = "skipped_oversize";
                        lf->meta.note = "aggregate slot reached max_file_size_mb; requires next batch";
                        res.warnings.push_back("Aggregate text file budget reached; deferred: " + lf->meta.relativePath);
                        res.entries.push_back(lf->meta);
                        continue;
                    }
                    aggContent += block;
                    lf->meta.transport = "aggregated_text";
                    lf->meta.aggregated = true;
                    res.sentHashes[lf->meta.relativePath] = lf->meta.sha256;
                    res.entries.push_back(lf->meta);
                    anyAggregated = true;
                }
                if (anyAggregated) {
                    std::filesystem::path aggPath = attachDir / "aggregate_texts.txt";
                    std::ofstream ofs(aggPath, std::ios::binary | std::ios::trunc);
                    ofs.write(aggContent.data(), static_cast<std::streamsize>(aggContent.size()));
                    if (ofs.good()) {
                        res.uploadFilePaths.push_back(aggPath);
                    } else {
                        res.ok = false;
                        res.warnings.push_back("Failed writing aggregate_texts.txt");
                    }
                }
            } else {
                for (auto* lf : textOverflow) {
                    lf->meta.transport = "skipped_slot_limit";
                    lf->meta.note = "exceeded max_files slot budget";
                    res.warnings.push_back("File slot limit reached; deferred: " + lf->meta.relativePath);
                    res.entries.push_back(lf->meta);
                }
            }

            for (auto* lf : binaryOverflow) {
                lf->meta.transport = "skipped_slot_limit";
                lf->meta.note = "binary file cannot be text-aggregated and exceeded standalone attachment slots";
                res.warnings.push_back("Binary file '" + lf->meta.relativePath
                                       + "' exceeded standalone slots (cannot be concatenated into text).");
                res.entries.push_back(lf->meta);
            }
        }
    }
    // ─── MODE C: ZIP Store Bundle (method = 0, uncompressed) ────────────
    else if (res.effectiveMode == InputMode::ZipStore) {
        std::vector<ZipEntryInput> zipEntries;
        uint64_t runningZipBytes = 0;
        size_t maxZipFiles = static_cast<size_t>(std::max(1, req.profile.maxZipFiles));

        for (auto& lf : loaded) {
            if (zipEntries.size() >= maxZipFiles) {
                lf.meta.transport = "skipped_zip_limit";
                lf.meta.note = "exceeded max_zip_files limit";
                res.warnings.push_back("ZIP file count limit reached; skipped: " + lf.meta.relativePath);
                res.entries.push_back(lf.meta);
                continue;
            }
            if (runningZipBytes + lf.bytes.size() > maxZipBytes) {
                lf.meta.transport = "skipped_oversize";
                lf.meta.note = "exceeded max_zip_total_mb limit";
                res.warnings.push_back("ZIP total byte budget reached; skipped: " + lf.meta.relativePath);
                res.entries.push_back(lf.meta);
                continue;
            }
            std::string subdir = (lf.meta.kind == FileKind::Image) ? "media/" : "files/";
            zipEntries.push_back({subdir + lf.meta.relativePath, lf.bytes});
            runningZipBytes += lf.bytes.size();
            lf.meta.transport = "zip_store";
            lf.meta.aggregated = false;
            res.sentHashes[lf.meta.relativePath] = lf.meta.sha256;
            res.entries.push_back(lf.meta);
        }

        // Build manifest before finalizing ZIP so manifest.json inside ZIP matches actual contents!
        Json manifest = Json::MakeObject();
        manifest["schema"] = "bundle/1";
        manifest["session"] = req.sessionId;
        manifest["turn"] = req.turnNumber;
        manifest["input_mode"] = "zip_store";
        manifest["zip_compression"] = "STORE";
        manifest["prompt_placement"] = ZipPromptPlacementToString(req.profile.zipPromptPlacement);
        Json filesArr = Json::MakeArray();
        for (const auto& e : res.entries) filesArr.push(e.toJson());
        manifest["files"] = std::move(filesArr);
        Json warnsArr = Json::MakeArray();
        for (const auto& w : res.warnings) warnsArr.push(w);
        manifest["warnings"] = std::move(warnsArr);
        res.manifestJson = manifest;

        auto strToBytes = [](const std::string& s) {
            return std::vector<uint8_t>(s.begin(), s.end());
        };
        zipEntries.push_back({"manifest.json", strToBytes(manifest.dump(2))});
        if (req.sessionContextJson.isObject()) {
            zipEntries.push_back({"context/session.json", strToBytes(req.sessionContextJson.dump(2))});
        }
        if ((req.profile.zipPromptPlacement == ZipPromptPlacement::ZipOnly
             || req.profile.zipPromptPlacement == ZipPromptPlacement::Both)
            && !req.promptTextForZip.empty()) {
            zipEntries.push_back({"prompt.txt", strToBytes(req.promptTextForZip)});
        }

        std::filesystem::path zipPath = attachDir / "request.zip";
        std::string zipErr;
        if (WriteZipStoreFile(zipPath, zipEntries, &zipErr)) {
            res.uploadFilePaths.push_back(zipPath);
        } else {
            res.ok = false;
            res.warnings.push_back("Failed writing request.zip: " + zipErr);
        }
    }

    // Build unified manifest for Mode A / Mode B (Mode C already built it above).
    if (!res.manifestJson.isObject()) {
        Json manifest = Json::MakeObject();
        manifest["schema"] = "bundle/1";
        manifest["session"] = req.sessionId;
        manifest["turn"] = req.turnNumber;
        manifest["input_mode"] = InputModeToString(res.effectiveMode);
        Json filesArr = Json::MakeArray();
        for (const auto& e : res.entries) filesArr.push(e.toJson());
        manifest["files"] = std::move(filesArr);
        Json warns = Json::MakeArray();
        for (const auto& w : res.warnings) warns.push(w);
        manifest["warnings"] = std::move(warns);
        res.manifestJson = std::move(manifest);
    }

    // Persist manifest.json into turnRequestDir when provided.
    if (!req.turnRequestDir.empty()) {
        std::filesystem::create_directories(req.turnRequestDir, ec);
        std::ofstream mfs(req.turnRequestDir / "manifest.json", std::ios::binary | std::ios::trunc);
        if (mfs.is_open()) {
            std::string dumped = res.manifestJson.dump(2);
            mfs.write(dumped.data(), static_cast<std::streamsize>(dumped.size()));
        }
    }

    return res;
}

}  // namespace rpa
