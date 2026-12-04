#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace rpa {

struct ZipEntryInput {
    std::string name;             // Forward-slash relative path inside ZIP
    std::vector<uint8_t> data;
};

struct ZipEntryMeta {
    std::string name;
    uint16_t method = 0;          // 0 = Store, 8 = Deflate
    uint32_t crc32 = 0;
    uint64_t compressedSize = 0;
    uint64_t uncompressedSize = 0;
    uint32_t externalAttrs = 0;
    uint16_t versionMadeBy = 0;
    uint64_t localHeaderOffset = 0;
    bool isDirectory = false;
    bool isSymlink = false;
    bool isExecutable = false;
};

struct ZipSecurityLimits {
    size_t maxEntries = 500;
    uint64_t maxSingleFileBytes = 20ULL * 1024 * 1024;   // 20 MB
    uint64_t maxTotalBytes = 100ULL * 1024 * 1024;       // 100 MB
    double maxCompressionRatio = 100.0;                  // Zip bomb ratio guard
    bool allowDeflateOnExtract = true;
};

struct ZipExtractResult {
    bool ok = false;
    std::string errorCode;
    std::string errorMessage;
    std::vector<std::string> extractedRelativePaths;
    std::vector<std::string> warnings;  // e.g. executable file warnings
    uint64_t totalExtractedBytes = 0;
};

uint32_t Crc32(const uint8_t* data, size_t len);

// Writes a standard PKZIP archive using STORE (method = 0, no compression).
bool WriteZipStoreFile(const std::filesystem::path& outPath,
                       const std::vector<ZipEntryInput>& entries,
                       std::string* err = nullptr);

bool WriteZipStoreBytes(std::vector<uint8_t>& outBytes,
                        const std::vector<ZipEntryInput>& entries,
                        std::string* err = nullptr);

// Validates a ZIP file strictly against security limits (Zip Slip, symlinks, duplicates, bombs, etc.).
bool InspectZipFile(const std::filesystem::path& zipPath,
                    const ZipSecurityLimits& limits,
                    std::vector<ZipEntryMeta>& outEntries,
                    std::vector<std::string>& outWarnings,
                    std::string* errCode = nullptr,
                    std::string* errMsg = nullptr);

// Safely extracts validated ZIP entries into an isolated destination directory.
ZipExtractResult SafeExtractZipFile(const std::filesystem::path& zipPath,
                                    const std::filesystem::path& destDir,
                                    const ZipSecurityLimits& limits = {});

}  // namespace rpa
