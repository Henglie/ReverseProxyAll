#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace rpa {

enum class FileKind {
    Text,
    Image,
    Archive,
    Binary
};

struct MimeInfo {
    std::string mime = "application/octet-stream";
    FileKind kind = FileKind::Binary;
    bool detectedByMagic = false;
    bool validUtf8 = false;
};

MimeInfo DetectMimeFromBytes(const uint8_t* data, size_t len, const std::string& filename);
MimeInfo DetectMimeFromFile(const std::filesystem::path& path);
std::string FileKindToString(FileKind kind);
bool IsValidUtf8(const uint8_t* data, size_t len);

}  // namespace rpa
