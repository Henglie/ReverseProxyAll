#include "core/zip_store.h"

#include "core/mime_detect.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <set>

namespace rpa {

namespace {

uint16_t ReadLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}
uint32_t ReadLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0])
         | (static_cast<uint32_t>(p[1]) << 8)
         | (static_cast<uint32_t>(p[2]) << 16)
         | (static_cast<uint32_t>(p[3]) << 24);
}
void WriteLe16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}
void WriteLe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool IsExecutableName(const std::string& name) {
    auto dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = ToLowerAscii(name.substr(dot));
    static const std::set<std::string> kExecExts = {
        ".exe", ".dll", ".bat", ".cmd", ".ps1", ".vbs", ".vbe", ".js",
        ".jse", ".msi", ".msp", ".com", ".scr", ".pif", ".sh", ".hta", ".reg"
    };
    return kExecExts.count(ext) > 0;
}

bool ValidateZipEntryPath(const std::string& rawName, std::string& normOut, std::string& reason) {
    if (rawName.empty()) {
        reason = "empty entry path";
        return false;
    }
    if (!IsValidUtf8(reinterpret_cast<const uint8_t*>(rawName.data()), rawName.size())) {
        reason = "invalid UTF-8 encoding in entry path";
        return false;
    }
    for (unsigned char c : rawName) {
        if (c < 0x20 || c == 0x7F) {
            reason = "control character in entry path";
            return false;
        }
        if (c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*') {
            reason = "illegal filename character in entry path: " + rawName;
            return false;
        }
    }
    // Reject absolute POSIX/UNC/Windows drive paths.
    if (rawName[0] == '/' || rawName[0] == '\\') {
        reason = "absolute path is forbidden: " + rawName;
        return false;
    }
    if (rawName.size() >= 2 && std::isalpha(static_cast<unsigned char>(rawName[0])) && rawName[1] == ':') {
        reason = "Windows drive path is forbidden: " + rawName;
        return false;
    }
    if (rawName.find(':') != std::string::npos) {
        reason = "colon / ADS stream is forbidden in ZIP entry path: " + rawName;
        return false;
    }

    std::string normalized = rawName;
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    if (normalized.find("//") != std::string::npos) {
        reason = "malformed double slash in path: " + rawName;
        return false;
    }

    // Split and inspect every segment.
    size_t start = 0;
    while (start < normalized.size()) {
        size_t slash = normalized.find('/', start);
        std::string seg = (slash == std::string::npos)
                              ? normalized.substr(start)
                              : normalized.substr(start, slash - start);
        if (seg == ".." || seg == ".") {
            reason = "path traversal segment forbidden: " + rawName;
            return false;
        }
        if (!seg.empty() && (seg.back() == '.' || seg.back() == ' ')) {
            reason = "trailing dot or space forbidden in ZIP entry path: " + rawName;
            return false;
        }
        // Windows reserved device names check (strip trailing spaces before dot).
        std::string up = seg;
        std::transform(up.begin(), up.end(), up.begin(), [](unsigned char c) {
            return static_cast<char>(std::toupper(c));
        });
        auto dot = up.find('.');
        std::string stem = (dot == std::string::npos) ? up : up.substr(0, dot);
        while (!stem.empty() && (stem.back() == ' ' || stem.back() == '\t')) {
            stem.pop_back();
        }
        static const std::set<std::string> kReserved = {
            "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$",
            "COM0", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
            "LPT0", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"
        };
        if (kReserved.count(stem) > 0) {
            reason = "Windows reserved filename forbidden: " + rawName;
            return false;
        }
        if (slash == std::string::npos) break;
        start = slash + 1;
    }

    normOut = normalized;
    return true;
}

// Bounded RFC 1951 raw Deflate decompressor (zero external deps, strict output cap).
class BitReader {
public:
    BitReader(const uint8_t* data, size_t len) : data_(data), len_(len) {}

    bool readBits(int count, uint32_t& out) {
        while (bitCount_ < count) {
            if (pos_ >= len_) return false;
            bitBuf_ |= static_cast<uint64_t>(data_[pos_++]) << bitCount_;
            bitCount_ += 8;
        }
        out = static_cast<uint32_t>(bitBuf_ & ((1ULL << count) - 1ULL));
        bitBuf_ >>= count;
        bitCount_ -= count;
        return true;
    }

    void alignByte() {
        int drop = bitCount_ & 7;
        bitBuf_ >>= drop;
        bitCount_ -= drop;
    }

    bool readBytes(uint8_t* dst, size_t n) {
        alignByte();
        while (n > 0 && bitCount_ >= 8) {
            *dst++ = static_cast<uint8_t>(bitBuf_ & 0xFF);
            bitBuf_ >>= 8;
            bitCount_ -= 8;
            --n;
        }
        if (pos_ + n > len_) return false;
        if (n > 0) {
            std::memcpy(dst, data_ + pos_, n);
            pos_ += n;
        }
        return true;
    }

private:
    const uint8_t* data_;
    size_t len_;
    size_t pos_ = 0;
    uint64_t bitBuf_ = 0;
    int bitCount_ = 0;
};

struct HuffTable {
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::vector<int> symbols;

    bool build(const int* lengths, int numSymbols) {
        count.fill(0);
        for (int i = 0; i < numSymbols; ++i) {
            if (lengths[i] < 0 || lengths[i] > kMaxBits) return false;
            count[lengths[i]]++;
        }
        if (count[0] == numSymbols) {
            symbols.clear();
            return true;
        }
        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= count[len];
            if (left < 0) return false;
        }
        std::array<int, kMaxBits + 1> offs{};
        for (int len = 1; len < kMaxBits; ++len) {
            offs[len + 1] = offs[len] + count[len];
        }
        symbols.assign(numSymbols, 0);
        for (int sym = 0; sym < numSymbols; ++sym) {
            if (lengths[sym] != 0) {
                symbols[offs[lengths[sym]]++] = sym;
            }
        }
        return true;
    }

    bool decode(BitReader& br, int& symOut) const {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            uint32_t bit = 0;
            if (!br.readBits(1, bit)) return false;
            code |= static_cast<int>(bit);
            int c = count[len];
            if (code - c < first) {
                symOut = symbols[index + (code - first)];
                return true;
            }
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        return false;
    }
};

bool InflateBounded(const uint8_t* src, size_t srcLen, uint64_t maxOutBytes, std::vector<uint8_t>& out, std::string& err) {
    static constexpr int kLenBase[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static constexpr int kLenExtra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static constexpr int kDistBase[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static constexpr int kDistExtra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    static constexpr int kCodeLenOrder[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };

    BitReader br(src, srcLen);
    out.clear();

    uint32_t bfinal = 0;
    do {
        uint32_t btype = 0;
        if (!br.readBits(1, bfinal) || !br.readBits(2, btype)) {
            err = "truncated deflate block header";
            return false;
        }
        if (btype == 0) {
            uint8_t hdr[4];
            if (!br.readBytes(hdr, 4)) {
                err = "truncated stored deflate block";
                return false;
            }
            uint16_t len = ReadLe16(hdr);
            uint16_t nlen = ReadLe16(hdr + 2);
            if (static_cast<uint16_t>(~len) != nlen) {
                err = "corrupted stored deflate block length";
                return false;
            }
            if (out.size() + len > maxOutBytes) {
                err = "deflate output exceeds security byte limit";
                return false;
            }
            size_t prev = out.size();
            out.resize(prev + len);
            if (!br.readBytes(out.data() + prev, len)) {
                err = "truncated stored deflate payload";
                return false;
            }
        } else if (btype == 1 || btype == 2) {
            HuffTable litLen, dist;
            if (btype == 1) {
                int ll[288], dl[32];
                for (int i = 0; i <= 143; ++i) ll[i] = 8;
                for (int i = 144; i <= 255; ++i) ll[i] = 9;
                for (int i = 256; i <= 279; ++i) ll[i] = 7;
                for (int i = 280; i <= 287; ++i) ll[i] = 8;
                for (int i = 0; i < 32; ++i) dl[i] = 5;
                litLen.build(ll, 288);
                dist.build(dl, 32);
            } else {
                uint32_t hlit = 0, hdist = 0, hclen = 0;
                if (!br.readBits(5, hlit) || !br.readBits(5, hdist) || !br.readBits(4, hclen)) {
                    err = "truncated dynamic huffman header";
                    return false;
                }
                int nlit = static_cast<int>(hlit) + 257;
                int ndist = static_cast<int>(hdist) + 1;
                int ncode = static_cast<int>(hclen) + 4;
                if (nlit > 286 || ndist > 30) {
                    err = "invalid dynamic huffman counts";
                    return false;
                }
                int codeLens[19] = {};
                for (int i = 0; i < ncode; ++i) {
                    uint32_t v = 0;
                    if (!br.readBits(3, v)) {
                        err = "truncated code length table";
                        return false;
                    }
                    codeLens[kCodeLenOrder[i]] = static_cast<int>(v);
                }
                HuffTable codeTable;
                if (!codeTable.build(codeLens, 19)) {
                    err = "invalid code length huffman tree";
                    return false;
                }
                std::vector<int> lengths(static_cast<size_t>(nlit + ndist), 0);
                int idx = 0;
                while (idx < nlit + ndist) {
                    int sym = 0;
                    if (!codeTable.decode(br, sym)) {
                        err = "failed decoding huffman lengths";
                        return false;
                    }
                    if (sym < 16) {
                        lengths[idx++] = sym;
                    } else {
                        int repeat = 0;
                        int val = 0;
                        uint32_t extra = 0;
                        if (sym == 16) {
                            if (idx == 0 || !br.readBits(2, extra)) {
                                err = "invalid repeat code 16";
                                return false;
                            }
                            val = lengths[idx - 1];
                            repeat = 3 + static_cast<int>(extra);
                        } else if (sym == 17) {
                            if (!br.readBits(3, extra)) {
                                err = "invalid repeat code 17";
                                return false;
                            }
                            repeat = 3 + static_cast<int>(extra);
                        } else if (sym == 18) {
                            if (!br.readBits(7, extra)) {
                                err = "invalid repeat code 18";
                                return false;
                            }
                            repeat = 11 + static_cast<int>(extra);
                        } else {
                            err = "unknown length symbol";
                            return false;
                        }
                        if (idx + repeat > nlit + ndist) {
                            err = "huffman length table overflow";
                            return false;
                        }
                        for (int r = 0; r < repeat; ++r) lengths[idx++] = val;
                    }
                }
                if (!litLen.build(lengths.data(), nlit) || !dist.build(lengths.data() + nlit, ndist)) {
                    err = "invalid dynamic literal/distance huffman trees";
                    return false;
                }
            }

            while (true) {
                int sym = 0;
                if (!litLen.decode(br, sym)) {
                    err = "deflate literal decode failed";
                    return false;
                }
                if (sym < 256) {
                    if (out.size() + 1 > maxOutBytes) {
                        err = "deflate output exceeds security byte limit";
                        return false;
                    }
                    out.push_back(static_cast<uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else if (sym <= 285) {
                    int li = sym - 257;
                    uint32_t lex = 0;
                    if (kLenExtra[li] > 0 && !br.readBits(kLenExtra[li], lex)) {
                        err = "truncated deflate length extra bits";
                        return false;
                    }
                    size_t matchLen = static_cast<size_t>(kLenBase[li] + static_cast<int>(lex));
                    int dsym = 0;
                    if (!dist.decode(br, dsym) || dsym >= 30) {
                        err = "deflate distance decode failed";
                        return false;
                    }
                    uint32_t dex = 0;
                    if (kDistExtra[dsym] > 0 && !br.readBits(kDistExtra[dsym], dex)) {
                        err = "truncated deflate distance extra bits";
                        return false;
                    }
                    size_t matchDist = static_cast<size_t>(kDistBase[dsym] + static_cast<int>(dex));
                    if (matchDist == 0 || matchDist > out.size()) {
                        err = "deflate back-reference out of range";
                        return false;
                    }
                    if (out.size() + matchLen > maxOutBytes) {
                        err = "deflate output exceeds security byte limit";
                        return false;
                    }
                    for (size_t k = 0; k < matchLen; ++k) {
                        uint8_t b = out[out.size() - matchDist];
                        out.push_back(b);
                    }
                } else {
                    err = "invalid deflate symbol";
                    return false;
                }
            }
        } else {
            err = "invalid deflate block type 3";
            return false;
        }
    } while (!bfinal);

    return true;
}

bool ReadFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& out, uint64_t maxBytes, std::string& err) {
    std::error_code ec;
    auto sz = std::filesystem::file_size(path, ec);
    if (ec) {
        err = "cannot stat ZIP file";
        return false;
    }
    if (sz > maxBytes) {
        err = "ZIP file exceeds hard read limit";
        return false;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        err = "cannot open ZIP file";
        return false;
    }
    out.resize(static_cast<size_t>(sz));
    if (sz > 0) {
        ifs.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz));
        if (!ifs) {
            err = "failed reading ZIP file";
            return false;
        }
    }
    return true;
}

bool ParseCentralDirectory(const std::vector<uint8_t>& buf,
                           const ZipSecurityLimits& limits,
                           std::vector<ZipEntryMeta>& outEntries,
                           std::vector<std::string>& outWarnings,
                           std::string& errCode,
                           std::string& errMsg) {
    if (buf.size() < 22) {
        errCode = "ZIP_CORRUPT";
        errMsg = "file too small to be a valid ZIP archive";
        return false;
    }
    // Locate EOCD signature 0x06054b50 from the end (max comment 65535).
    size_t searchStart = buf.size() > 65557 ? buf.size() - 65557 : 0;
    size_t eocdPos = std::string::npos;
    for (size_t i = buf.size() - 22; ; --i) {
        if (ReadLe32(buf.data() + i) == 0x06054b50u) {
            uint16_t commentLen = ReadLe16(buf.data() + i + 20);
            if (i + 22 + commentLen == buf.size()) {
                eocdPos = i;
                break;
            }
        }
        if (i == searchStart) break;
    }
    if (eocdPos == std::string::npos) {
        errCode = "ZIP_CORRUPT";
        errMsg = "ZIP End-of-Central-Directory record not found";
        return false;
    }

    uint16_t totalEntries = ReadLe16(buf.data() + eocdPos + 10);
    uint32_t cdSize = ReadLe32(buf.data() + eocdPos + 12);
    uint32_t cdOffset = ReadLe32(buf.data() + eocdPos + 16);

    if (totalEntries > limits.maxEntries) {
        errCode = "ZIP_TOO_MANY_FILES";
        errMsg = "ZIP entry count (" + std::to_string(totalEntries) + ") exceeds limit (" + std::to_string(limits.maxEntries) + ")";
        return false;
    }
    if (static_cast<uint64_t>(cdOffset) + cdSize > eocdPos) {
        errCode = "ZIP_CORRUPT";
        errMsg = "ZIP central directory out of bounds";
        return false;
    }

    outEntries.clear();
    outWarnings.clear();
    std::set<std::string> seenLowerNames;
    uint64_t totalUncompressed = 0;

    size_t pos = cdOffset;
    size_t cdEnd = static_cast<size_t>(cdOffset) + cdSize;
    for (uint16_t i = 0; i < totalEntries; ++i) {
        if (pos + 46 > cdEnd || ReadLe32(buf.data() + pos) != 0x02014b50u) {
            errCode = "ZIP_CORRUPT";
            errMsg = "invalid central directory header at entry " + std::to_string(i);
            return false;
        }
        uint16_t verMadeBy = ReadLe16(buf.data() + pos + 4);
        uint16_t flags = ReadLe16(buf.data() + pos + 8);
        uint16_t method = ReadLe16(buf.data() + pos + 10);
        uint32_t crc = ReadLe32(buf.data() + pos + 16);
        uint32_t compSize = ReadLe32(buf.data() + pos + 20);
        uint32_t uncompSize = ReadLe32(buf.data() + pos + 24);
        uint16_t nameLen = ReadLe16(buf.data() + pos + 28);
        uint16_t extraLen = ReadLe16(buf.data() + pos + 30);
        uint16_t commentLen = ReadLe16(buf.data() + pos + 32);
        uint32_t extAttr = ReadLe32(buf.data() + pos + 38);
        uint32_t localOff = ReadLe32(buf.data() + pos + 42);

        if (pos + 46 + nameLen + extraLen + commentLen > cdEnd) {
            errCode = "ZIP_CORRUPT";
            errMsg = "central directory entry truncated";
            return false;
        }
        if ((flags & 0x0001u) != 0) {
            errCode = "ZIP_ENCRYPTED";
            errMsg = "encrypted ZIP entries are not supported";
            return false;
        }
        std::string rawName(reinterpret_cast<const char*>(buf.data() + pos + 46), nameLen);
        pos += 46 + nameLen + extraLen + commentLen;

        std::string normName;
        std::string pathErr;
        if (!ValidateZipEntryPath(rawName, normName, pathErr)) {
            errCode = "ZIP_PATH_TRAVERSAL";
            errMsg = pathErr;
            return false;
        }

        // Check symlink (Unix hostAttr == 3 or mode bits 0120000 in upper 16 bits).
        uint32_t unixMode = (extAttr >> 16) & 0xFFFFu;
        bool isSymlink = ((unixMode & 0170000u) == 0120000u);
        if (isSymlink) {
            errCode = "ZIP_SYMLINK_FORBIDDEN";
            errMsg = "symbolic link entry forbidden in ZIP: " + normName;
            return false;
        }

        bool isDir = !normName.empty() && normName.back() == '/';
        std::string dedupKey = ToLowerAscii(normName);
        if (!isDir) {
            if (!seenLowerNames.insert(dedupKey).second) {
                errCode = "ZIP_DUPLICATE_ENTRY";
                errMsg = "duplicate filename in ZIP (case-insensitive): " + normName;
                return false;
            }
        }

        if (uncompSize > limits.maxSingleFileBytes) {
            errCode = "ZIP_FILE_TOO_LARGE";
            errMsg = "entry exceeds max single file size: " + normName;
            return false;
        }
        if (totalUncompressed + uncompSize > limits.maxTotalBytes) {
            errCode = "ZIP_TOTAL_TOO_LARGE";
            errMsg = "ZIP total uncompressed size exceeds security limit";
            return false;
        }
        totalUncompressed += uncompSize;

        if (method == 8 && compSize > 0) {
            double ratio = static_cast<double>(uncompSize) / static_cast<double>(compSize);
            if (uncompSize > 65536 && ratio > limits.maxCompressionRatio) {
                errCode = "ZIP_BOMB_DETECTED";
                errMsg = "suspicious compression ratio (" + std::to_string(static_cast<int>(ratio)) + "x) on entry: " + normName;
                return false;
            }
        } else if (method != 0 && method != 8) {
            errCode = "ZIP_UNSUPPORTED_METHOD";
            errMsg = "unsupported ZIP compression method " + std::to_string(method) + " on: " + normName;
            return false;
        }

        ZipEntryMeta meta;
        meta.name = normName;
        meta.method = method;
        meta.crc32 = crc;
        meta.compressedSize = compSize;
        meta.uncompressedSize = uncompSize;
        meta.externalAttrs = extAttr;
        meta.versionMadeBy = verMadeBy;
        meta.localHeaderOffset = localOff;
        meta.isDirectory = isDir;
        meta.isSymlink = false;
        meta.isExecutable = !isDir && IsExecutableName(normName);
        if (meta.isExecutable) {
            outWarnings.push_back("executable_entry:" + normName);
        }
        outEntries.push_back(std::move(meta));
    }

    return true;
}

}  // namespace

uint32_t Crc32(const uint8_t* data, size_t len) {
    static const std::array<uint32_t, 256> table = []() {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            t[i] = c;
        }
        return t;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

bool WriteZipStoreBytes(std::vector<uint8_t>& outBytes,
                        const std::vector<ZipEntryInput>& entries,
                        std::string* err) {
    outBytes.clear();
    if (entries.size() > 0xFFFFu) {
        if (err) *err = "too many entries for ZIP32 archive";
        return false;
    }
    struct CdRecord {
        std::string name;
        uint32_t crc;
        uint32_t size;
        uint32_t offset;
    };
    std::vector<CdRecord> cds;
    cds.reserve(entries.size());
    std::set<std::string> seenLowerNames;

    for (const auto& entry : entries) {
        std::string normName, pathErr;
        if (!ValidateZipEntryPath(entry.name, normName, pathErr)) {
            if (err) *err = pathErr;
            return false;
        }
        if (normName.size() > 0xFFFFu) {
            if (err) *err = "entry filename exceeds ZIP32 limit: " + normName;
            return false;
        }
        std::string dedupKey = ToLowerAscii(normName);
        if (!seenLowerNames.insert(dedupKey).second) {
            if (err) *err = "duplicate entry in ZIP archive: " + normName;
            return false;
        }
        if (entry.data.size() > 0xFFFFFFFFULL) {
            if (err) *err = "entry exceeds 4GB ZIP32 limit: " + normName;
            return false;
        }
        if (outBytes.size() > 0xFFFFFFFFULL
            || outBytes.size() + 30ULL + normName.size() + entry.data.size() > 0xFFFFFFFFULL) {
            if (err) *err = "archive exceeds 4GB ZIP32 limit";
            return false;
        }
        uint32_t offset = static_cast<uint32_t>(outBytes.size());
        uint32_t size = static_cast<uint32_t>(entry.data.size());
        uint32_t crc = Crc32(entry.data.data(), entry.data.size());

        // Local file header (method = 0 STORE, GPBF = 0x0800 UTF-8).
        WriteLe32(outBytes, 0x04034b50u);
        WriteLe16(outBytes, 20);      // version needed: 2.0
        WriteLe16(outBytes, 0x0800);  // UTF-8 filename flag
        WriteLe16(outBytes, 0);       // compression method: 0 = STORE (no compression)
        WriteLe16(outBytes, 0);       // mod time
        WriteLe16(outBytes, 0x5821);  // mod date (2024-01-01)
        WriteLe32(outBytes, crc);
        WriteLe32(outBytes, size);
        WriteLe32(outBytes, size);
        WriteLe16(outBytes, static_cast<uint16_t>(normName.size()));
        WriteLe16(outBytes, 0);       // extra length
        outBytes.insert(outBytes.end(), normName.begin(), normName.end());
        outBytes.insert(outBytes.end(), entry.data.begin(), entry.data.end());

        cds.push_back({normName, crc, size, offset});
    }

    if (outBytes.size() > 0xFFFFFFFFULL) {
        if (err) *err = "central directory offset exceeds 4GB ZIP32 limit";
        return false;
    }
    uint32_t cdOffset = static_cast<uint32_t>(outBytes.size());
    for (const auto& r : cds) {
        WriteLe32(outBytes, 0x02014b50u);
        WriteLe16(outBytes, 20);
        WriteLe16(outBytes, 20);
        WriteLe16(outBytes, 0x0800);
        WriteLe16(outBytes, 0);       // STORE
        WriteLe16(outBytes, 0);
        WriteLe16(outBytes, 0x5821);
        WriteLe32(outBytes, r.crc);
        WriteLe32(outBytes, r.size);
        WriteLe32(outBytes, r.size);
        WriteLe16(outBytes, static_cast<uint16_t>(r.name.size()));
        WriteLe16(outBytes, 0);
        WriteLe16(outBytes, 0);
        WriteLe16(outBytes, 0);
        WriteLe16(outBytes, 0);
        WriteLe32(outBytes, 0);
        WriteLe32(outBytes, r.offset);
        outBytes.insert(outBytes.end(), r.name.begin(), r.name.end());
    }
    if (outBytes.size() - cdOffset > 0xFFFFFFFFULL) {
        if (err) *err = "central directory size exceeds 4GB ZIP32 limit";
        return false;
    }
    uint32_t cdSize = static_cast<uint32_t>(outBytes.size() - cdOffset);

    // End of Central Directory
    WriteLe32(outBytes, 0x06054b50u);
    WriteLe16(outBytes, 0);
    WriteLe16(outBytes, 0);
    WriteLe16(outBytes, static_cast<uint16_t>(cds.size()));
    WriteLe16(outBytes, static_cast<uint16_t>(cds.size()));
    WriteLe32(outBytes, cdSize);
    WriteLe32(outBytes, cdOffset);
    WriteLe16(outBytes, 0);
    return true;
}

bool WriteZipStoreFile(const std::filesystem::path& outPath,
                       const std::vector<ZipEntryInput>& entries,
                       std::string* err) {
    std::vector<uint8_t> bytes;
    if (!WriteZipStoreBytes(bytes, entries, err)) return false;
    std::error_code ec;
    if (outPath.has_parent_path()) {
        std::filesystem::create_directories(outPath.parent_path(), ec);
    }
    std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        if (err) *err = "failed to create ZIP file";
        return false;
    }
    if (!bytes.empty()) {
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    if (!ofs.good()) {
        if (err) *err = "failed writing ZIP file";
        return false;
    }
    return true;
}

bool InspectZipFile(const std::filesystem::path& zipPath,
                    const ZipSecurityLimits& limits,
                    std::vector<ZipEntryMeta>& outEntries,
                    std::vector<std::string>& outWarnings,
                    std::string* errCode,
                    std::string* errMsg) {
    std::vector<uint8_t> buf;
    std::string readErr;
    if (!ReadFileBytes(zipPath, buf, limits.maxTotalBytes + (10ULL * 1024 * 1024), readErr)) {
        if (errCode) *errCode = "ZIP_READ_ERROR";
        if (errMsg) *errMsg = readErr;
        return false;
    }
    std::string code, msg;
    if (!ParseCentralDirectory(buf, limits, outEntries, outWarnings, code, msg)) {
        if (errCode) *errCode = code;
        if (errMsg) *errMsg = msg;
        return false;
    }
    return true;
}

ZipExtractResult SafeExtractZipFile(const std::filesystem::path& zipPath,
                                    const std::filesystem::path& destDir,
                                    const ZipSecurityLimits& limits) {
    ZipExtractResult res;
    std::vector<uint8_t> buf;
    std::string readErr;
    if (!ReadFileBytes(zipPath, buf, limits.maxTotalBytes + (10ULL * 1024 * 1024), readErr)) {
        res.errorCode = "ZIP_READ_ERROR";
        res.errorMessage = readErr;
        return res;
    }

    std::vector<ZipEntryMeta> entries;
    if (!ParseCentralDirectory(buf, limits, entries, res.warnings, res.errorCode, res.errorMessage)) {
        return res;
    }

    std::error_code ec;
    std::filesystem::create_directories(destDir, ec);
    auto canonDest = std::filesystem::weakly_canonical(destDir, ec);
    if (ec) {
        res.errorCode = "ZIP_DEST_ERROR";
        res.errorMessage = "failed to resolve extraction directory";
        return res;
    }

    uint64_t runningBytes = 0;
    for (const auto& entry : entries) {
        if (entry.isDirectory) continue;

        auto targetPath = std::filesystem::weakly_canonical(canonDest / std::filesystem::u8path(entry.name), ec);
        if (ec) {
            res.errorCode = "ZIP_PATH_TRAVERSAL";
            res.errorMessage = "failed canonicalizing target path: " + entry.name;
            return res;
        }
        auto destStr = canonDest.generic_u8string();
        auto targetStr = targetPath.generic_u8string();
        while (destStr.size() > 1 && destStr.back() == '/') destStr.pop_back();
        bool insideDest = targetStr.size() > destStr.size()
                          && targetStr.compare(0, destStr.size(), destStr) == 0
                          && (destStr.back() == '/' || targetStr[destStr.size()] == '/');
        if (!insideDest) {
            res.errorCode = "ZIP_PATH_TRAVERSAL";
            res.errorMessage = "extracted target escapes destination directory: " + entry.name;
            return res;
        }

        if (entry.localHeaderOffset + 30 > buf.size() || ReadLe32(buf.data() + entry.localHeaderOffset) != 0x04034b50u) {
            res.errorCode = "ZIP_CORRUPT";
            res.errorMessage = "corrupted local file header for: " + entry.name;
            return res;
        }
        uint16_t lNameLen = ReadLe16(buf.data() + entry.localHeaderOffset + 26);
        uint16_t lExtraLen = ReadLe16(buf.data() + entry.localHeaderOffset + 28);
        uint64_t dataOffset = entry.localHeaderOffset + 30 + lNameLen + lExtraLen;
        if (dataOffset + entry.compressedSize > buf.size()) {
            res.errorCode = "ZIP_CORRUPT";
            res.errorMessage = "truncated entry payload for: " + entry.name;
            return res;
        }

        std::vector<uint8_t> plain;
        uint64_t remainingBudget = (limits.maxTotalBytes > runningBytes) ? (limits.maxTotalBytes - runningBytes) : 0;
        uint64_t entryBudget = std::min(limits.maxSingleFileBytes, remainingBudget);

        if (entry.method == 0) {
            if (entry.compressedSize != entry.uncompressedSize || entry.compressedSize > entryBudget) {
                res.errorCode = "ZIP_BOMB_DETECTED";
                res.errorMessage = "store entry size mismatch or exceeds budget: " + entry.name;
                return res;
            }
            plain.assign(buf.begin() + static_cast<ptrdiff_t>(dataOffset),
                         buf.begin() + static_cast<ptrdiff_t>(dataOffset + entry.compressedSize));
        } else if (entry.method == 8) {
            if (!limits.allowDeflateOnExtract) {
                res.errorCode = "ZIP_UNSUPPORTED_METHOD";
                res.errorMessage = "deflate extraction disabled by policy";
                return res;
            }
            std::string infErr;
            if (!InflateBounded(buf.data() + dataOffset, static_cast<size_t>(entry.compressedSize), entryBudget, plain, infErr)) {
                res.errorCode = "ZIP_BOMB_DETECTED";
                res.errorMessage = "inflate failed on " + entry.name + ": " + infErr;
                return res;
            }
            if (plain.size() != entry.uncompressedSize) {
                res.errorCode = "ZIP_BOMB_DETECTED";
                res.errorMessage = "actual uncompressed size differs from header (possible zip bomb): " + entry.name;
                return res;
            }
        } else {
            res.errorCode = "ZIP_UNSUPPORTED_METHOD";
            res.errorMessage = "unsupported compression method";
            return res;
        }

        if (Crc32(plain.data(), plain.size()) != entry.crc32) {
            res.errorCode = "ZIP_CRC_MISMATCH";
            res.errorMessage = "CRC-32 mismatch on entry: " + entry.name;
            return res;
        }

        std::filesystem::create_directories(targetPath.parent_path(), ec);
        std::ofstream ofs(targetPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            res.errorCode = "ZIP_WRITE_ERROR";
            res.errorMessage = "failed writing extracted file: " + entry.name;
            return res;
        }
        if (!plain.empty()) {
            ofs.write(reinterpret_cast<const char*>(plain.data()), static_cast<std::streamsize>(plain.size()));
        }
        if (!ofs.good()) {
            res.errorCode = "ZIP_WRITE_ERROR";
            res.errorMessage = "I/O error writing extracted file: " + entry.name;
            return res;
        }
        runningBytes += plain.size();
        res.extractedRelativePaths.push_back(entry.name);
    }

    res.totalExtractedBytes = runningBytes;
    res.ok = true;
    return res;
}

}  // namespace rpa
