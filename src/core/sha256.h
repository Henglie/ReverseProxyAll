#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace rpa {

class Sha256 {
public:
    Sha256();
    void update(const void* data, size_t len);
    void update(const std::string& s);
    std::string finalHex();

    static std::string Hex(const void* data, size_t len);
    static std::string Hex(const std::string& s);
    static bool FileHex(const std::filesystem::path& path, std::string& outHex, std::string* err = nullptr);

private:
    void transform(const uint8_t block[64]);
    uint32_t state_[8];
    uint64_t bitLen_ = 0;
    uint8_t buf_[64];
    size_t bufLen_ = 0;
};

// Generates lowercase hex random token (byteCount * 2 hex chars).
std::string GenerateRandomHex(size_t byteCount);
std::string CurrentIso8601Utc();
int64_t CurrentUnixMs();

}  // namespace rpa
