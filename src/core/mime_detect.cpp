#include "core/mime_detect.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>

namespace rpa {

namespace {

std::string LowerExt(const std::string& filename) {
    auto dot = filename.find_last_of('.');
    if (dot == std::string::npos) return "";
    std::string ext = filename.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return ext;
}

bool HasPrefix(const uint8_t* data, size_t len, const uint8_t* magic, size_t mlen) {
    return len >= mlen && std::memcmp(data, magic, mlen) == 0;
}

size_t TrimIncompleteTrailingUtf8(const uint8_t* data, size_t sample) {
    if (sample == 0) return 0;
    size_t cont = 0;
    while (cont < 3 && cont < sample && (data[sample - 1 - cont] & 0xC0) == 0x80) {
        ++cont;
    }
    if (cont >= sample) return sample;
    const size_t leadIdx = sample - 1 - cont;
    const uint8_t lead = data[leadIdx];
    size_t expected = 1;
    if ((lead & 0x80) == 0x00) {
        expected = 1;
    } else if ((lead & 0xE0) == 0xC0) {
        expected = 2;
    } else if ((lead & 0xF0) == 0xE0) {
        expected = 3;
    } else if ((lead & 0xF8) == 0xF0) {
        expected = 4;
    } else {
        return sample;
    }
    const size_t available = sample - leadIdx;
    if (expected > 1 && available < expected) {
        return leadIdx;
    }
    return sample;
}

bool LooksLikeText(const uint8_t* data, size_t len, bool& validUtf8) {
    if (len == 0) {
        validUtf8 = true;
        return true;
    }
    size_t sample = std::min<size_t>(len, 8192);
    if (len > sample) {
        sample = TrimIncompleteTrailingUtf8(data, sample);
    }
    size_t nulCount = 0;
    size_t ctrlCount = 0;
    for (size_t i = 0; i < sample; ++i) {
        uint8_t c = data[i];
        if (c == 0) {
            ++nulCount;
        } else if (c < 0x09 || (c > 0x0D && c < 0x20 && c != 0x1B)) {
            ++ctrlCount;
        }
    }
    if (nulCount > 0) {
        validUtf8 = false;
        return false;
    }
    validUtf8 = IsValidUtf8(data, sample);
    if (!validUtf8) return false;
    return ctrlCount * 20 <= sample;  // <= 5% control chars
}

}  // namespace

bool IsValidUtf8(const uint8_t* data, size_t len) {
    size_t i = 0;
    while (i < len) {
        uint8_t c = data[i];
        if (c <= 0x7F) {
            ++i;
        } else if ((c & 0xE0) == 0xC0) {
            if (i + 1 >= len) return false;
            if ((data[i + 1] & 0xC0) != 0x80) return false;
            uint32_t cp = ((c & 0x1F) << 6) | (data[i + 1] & 0x3F);
            if (cp < 0x80) return false;
            i += 2;
        } else if ((c & 0xF0) == 0xE0) {
            if (i + 2 >= len) return false;
            if ((data[i + 1] & 0xC0) != 0x80 || (data[i + 2] & 0xC0) != 0x80) return false;
            uint32_t cp = ((c & 0x0F) << 12) | ((data[i + 1] & 0x3F) << 6) | (data[i + 2] & 0x3F);
            if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
            i += 3;
        } else if ((c & 0xF8) == 0xF0) {
            if (i + 3 >= len) return false;
            if ((data[i + 1] & 0xC0) != 0x80 || (data[i + 2] & 0xC0) != 0x80 || (data[i + 3] & 0xC0) != 0x80) return false;
            uint32_t cp = ((c & 0x07) << 18) | ((data[i + 1] & 0x3F) << 12) | ((data[i + 2] & 0x3F) << 6) | (data[i + 3] & 0x3F);
            if (cp < 0x10000 || cp > 0x10FFFF) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

MimeInfo DetectMimeFromBytes(const uint8_t* data, size_t len, const std::string& filename) {
    MimeInfo info;
    const std::string ext = LowerExt(filename);

    // Magic-byte signatures take precedence over extension spoofing.
    static constexpr uint8_t kPng[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    static constexpr uint8_t kJpg[] = {0xFF, 0xD8, 0xFF};
    static constexpr uint8_t kGif87[] = {'G', 'I', 'F', '8', '7', 'a'};
    static constexpr uint8_t kGif89[] = {'G', 'I', 'F', '8', '9', 'a'};
    static constexpr uint8_t kBmp[] = {'B', 'M'};
    static constexpr uint8_t kPdf[] = {'%', 'P', 'D', 'F', '-'};
    static constexpr uint8_t kZip1[] = {'P', 'K', 0x03, 0x04};
    static constexpr uint8_t kZip2[] = {'P', 'K', 0x05, 0x06};
    static constexpr uint8_t kGzip[] = {0x1F, 0x8B};
    static constexpr uint8_t kPe[] = {'M', 'Z'};
    static constexpr uint8_t kElf[] = {0x7F, 'E', 'L', 'F'};
    static constexpr uint8_t kSqlite[] = {'S', 'Q', 'L', 'i', 't', 'e', ' ', 'f', 'o', 'r', 'm', 'a', 't', ' ', '3', 0};

    if (HasPrefix(data, len, kPng, sizeof(kPng))) {
        return {"image/png", FileKind::Image, true, false};
    }
    if (HasPrefix(data, len, kJpg, sizeof(kJpg))) {
        return {"image/jpeg", FileKind::Image, true, false};
    }
    if (HasPrefix(data, len, kGif87, sizeof(kGif87)) || HasPrefix(data, len, kGif89, sizeof(kGif89))) {
        return {"image/gif", FileKind::Image, true, false};
    }
    if (len >= 12 && std::memcmp(data, "RIFF", 4) == 0 && std::memcmp(data + 8, "WEBP", 4) == 0) {
        return {"image/webp", FileKind::Image, true, false};
    }
    if (HasPrefix(data, len, kBmp, sizeof(kBmp)) && (ext == ".bmp" || len >= 54)) {
        if (ext == ".bmp") return {"image/bmp", FileKind::Image, true, false};
    }
    if (HasPrefix(data, len, kPdf, sizeof(kPdf))) {
        return {"application/pdf", FileKind::Binary, true, false};
    }
    if (HasPrefix(data, len, kZip1, sizeof(kZip1)) || HasPrefix(data, len, kZip2, sizeof(kZip2))) {
        return {"application/zip", FileKind::Archive, true, false};
    }
    if (HasPrefix(data, len, kGzip, sizeof(kGzip))) {
        return {"application/gzip", FileKind::Archive, true, false};
    }
    if (HasPrefix(data, len, kSqlite, sizeof(kSqlite))) {
        return {"application/vnd.sqlite3", FileKind::Binary, true, false};
    }
    if (HasPrefix(data, len, kElf, sizeof(kElf))) {
        return {"application/x-elf", FileKind::Binary, true, false};
    }
    if (HasPrefix(data, len, kPe, sizeof(kPe)) && (ext == ".exe" || ext == ".dll" || ext == ".sys")) {
        return {"application/vnd.microsoft.portable-executable", FileKind::Binary, true, false};
    }

    bool validUtf8 = false;
    if (LooksLikeText(data, len, validUtf8)) {
        info.kind = FileKind::Text;
        info.validUtf8 = validUtf8;
        if (ext == ".json" || ext == ".jsonc") info.mime = "application/json";
        else if (ext == ".ts" || ext == ".tsx") info.mime = "text/typescript";
        else if (ext == ".js" || ext == ".mjs" || ext == ".cjs" || ext == ".jsx") info.mime = "text/javascript";
        else if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".h" || ext == ".hpp" || ext == ".c") info.mime = "text/x-c++";
        else if (ext == ".py") info.mime = "text/x-python";
        else if (ext == ".md" || ext == ".markdown") info.mime = "text/markdown";
        else if (ext == ".html" || ext == ".htm") info.mime = "text/html";
        else if (ext == ".css") info.mime = "text/css";
        else if (ext == ".yaml" || ext == ".yml") info.mime = "text/yaml";
        else if (ext == ".xml") info.mime = "application/xml";
        else if (ext == ".svg") { info.mime = "image/svg+xml"; info.kind = FileKind::Text; }
        else if (ext == ".csv") info.mime = "text/csv";
        else if (ext == ".sh" || ext == ".bash" || ext == ".ps1" || ext == ".bat" || ext == ".cmd") info.mime = "text/x-shellscript";
        else info.mime = "text/plain";
        return info;
    }

    // Binary content: do not pretend it is text even if extension says .txt/.ts.
    info.kind = FileKind::Binary;
    info.validUtf8 = false;
    if (ext == ".png") info.mime = "image/png";
    else if (ext == ".jpg" || ext == ".jpeg") info.mime = "image/jpeg";
    else if (ext == ".zip") { info.mime = "application/zip"; info.kind = FileKind::Archive; }
    else info.mime = "application/octet-stream";
    return info;
}

MimeInfo DetectMimeFromFile(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return {"application/octet-stream", FileKind::Binary, false, false};
    }
    // Read 8196 bytes (> 8192) so DetectMimeFromBytes knows when a file was sampled
    // and trims any split multi-byte UTF-8 sequence at the 8192-byte boundary.
    std::vector<uint8_t> buf(8196);
    ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    std::streamsize n = ifs.gcount();
    buf.resize(static_cast<size_t>(n > 0 ? n : 0));
    return DetectMimeFromBytes(buf.data(), buf.size(), path.filename().u8string());
}

std::string FileKindToString(FileKind kind) {
    switch (kind) {
        case FileKind::Text: return "text";
        case FileKind::Image: return "image";
        case FileKind::Archive: return "archive";
        case FileKind::Binary: return "binary";
    }
    return "binary";
}

}  // namespace rpa
