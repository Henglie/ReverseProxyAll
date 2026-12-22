#include "core/json.h"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <locale>
#include <sstream>

namespace rpa {

namespace {

void AppendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class Parser {
public:
    explicit Parser(const std::string& src) : s_(src) {}

    bool parse(Json& out, std::string* err) {
        skipWs();
        if (!parseValue(out, 0)) {
            if (err) *err = err_;
            return false;
        }
        skipWs();
        if (pos_ != s_.size()) {
            setErr("unexpected trailing characters at offset " + std::to_string(pos_));
            if (err) *err = err_;
            return false;
        }
        return true;
    }

private:
    static constexpr int kMaxDepth = 256;

    void setErr(const std::string& msg) {
        if (err_.empty()) err_ = msg;
    }

    void skipWs() {
        while (pos_ < s_.size()) {
            unsigned char c = static_cast<unsigned char>(s_[pos_]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool parseValue(Json& out, int depth) {
        if (depth > kMaxDepth) {
            setErr("maximum JSON nesting depth exceeded");
            return false;
        }
        skipWs();
        if (pos_ >= s_.size()) {
            setErr("unexpected end of JSON input");
            return false;
        }
        char c = s_[pos_];
        if (c == 'n') return parseLiteral("null", Json(nullptr), out);
        if (c == 't') return parseLiteral("true", Json(true), out);
        if (c == 'f') return parseLiteral("false", Json(false), out);
        if (c == '"') {
            std::string str;
            if (!parseString(str)) return false;
            out = Json(std::move(str));
            return true;
        }
        if (c == '[') return parseArray(out, depth + 1);
        if (c == '{') return parseObject(out, depth + 1);
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber(out);
        setErr(std::string("unexpected token '") + c + "' at offset " + std::to_string(pos_));
        return false;
    }

    bool parseLiteral(const char* lit, Json val, Json& out) {
        size_t len = std::strlen(lit);
        if (s_.compare(pos_, len, lit) != 0) {
            setErr(std::string("expected ") + lit + " at offset " + std::to_string(pos_));
            return false;
        }
        pos_ += len;
        out = std::move(val);
        return true;
    }

    bool parseHex4(uint32_t& out) {
        if (pos_ + 4 > s_.size()) {
            setErr("truncated unicode escape");
            return false;
        }
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else {
                setErr("invalid hex digit in unicode escape");
                return false;
            }
        }
        out = v;
        return true;
    }

    bool parseString(std::string& out) {
        if (pos_ >= s_.size() || s_[pos_] != '"') {
            setErr("expected '\"'");
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            unsigned char c = static_cast<unsigned char>(s_[pos_++]);
            if (c == '"') return true;
            if (c < 0x20) {
                setErr("unescaped control character in JSON string at offset " + std::to_string(pos_ - 1));
                return false;
            }
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            if (pos_ >= s_.size()) {
                setErr("unterminated escape sequence");
                return false;
            }
            char esc = s_[pos_++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!parseHex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 2 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            uint32_t low = 0;
                            if (!parseHex4(low)) return false;
                            if (low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                            } else {
                                setErr("invalid low surrogate in unicode escape");
                                return false;
                            }
                        } else {
                            setErr("missing low surrogate in unicode escape");
                            return false;
                        }
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        setErr("unexpected low surrogate");
                        return false;
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default:
                    setErr(std::string("invalid escape '\\") + esc + "'");
                    return false;
            }
        }
        setErr("unterminated JSON string");
        return false;
    }

    bool parseNumber(Json& out) {
        size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size()) {
            setErr("invalid number");
            return false;
        }
        if (s_[pos_] == '0') {
            ++pos_;
        } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        } else {
            setErr("invalid number at offset " + std::to_string(start));
            return false;
        }
        bool isFloat = false;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            isFloat = true;
            ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') {
                setErr("invalid fractional number");
                return false;
            }
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            isFloat = true;
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') {
                setErr("invalid exponent in number");
                return false;
            }
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        std::string token = s_.substr(start, pos_ - start);
        if (!isFloat) {
            char* endp = nullptr;
            errno = 0;
            long long iv = std::strtoll(token.c_str(), &endp, 10);
            if (errno == 0 && endp && *endp == '\0') {
                out = Json(static_cast<int64_t>(iv));
                return true;
            }
        }
        double dv = 0.0;
        const char* tokBegin = token.data();
        const char* tokEnd = token.data() + token.size();
        auto fc = std::from_chars(tokBegin, tokEnd, dv);
        if (fc.ec == std::errc() && fc.ptr == tokEnd && std::isfinite(dv)) {
            out = Json(dv);
            return true;
        }
        if (fc.ec == std::errc::result_out_of_range && fc.ptr == tokEnd) {
            // Distinguish IEEE-754 underflow (valid JSON -> +/-0.0) from overflow (reject).
            size_t i = (!token.empty() && token[0] == '-') ? 1 : 0;
            size_t expPos = token.find_first_of("eE", i);
            size_t mantEnd = (expPos == std::string::npos) ? token.size() : expPos;
            size_t dotPos = token.find('.', i);
            if (dotPos == std::string::npos || dotPos > mantEnd) dotPos = mantEnd;
            size_t sigPos = std::string::npos;
            for (size_t k = i; k < mantEnd; ++k) {
                if (token[k] >= '1' && token[k] <= '9') {
                    sigPos = k;
                    break;
                }
            }
            if (sigPos == std::string::npos) {
                out = Json((!token.empty() && token[0] == '-') ? -0.0 : 0.0);
                return true;
            }
            long long mantissaExp = (sigPos < dotPos)
                ? static_cast<long long>(dotPos - sigPos) - 1
                : -static_cast<long long>(sigPos - dotPos);
            long long expVal = 0;
            if (expPos != std::string::npos && expPos + 1 < token.size()) {
                size_t ep = expPos + 1;
                bool negExp = false;
                if (token[ep] == '+' || token[ep] == '-') {
                    negExp = (token[ep] == '-');
                    ++ep;
                }
                while (ep < token.size() && token[ep] >= '0' && token[ep] <= '9') {
                    if (expVal < 10000000LL) {
                        expVal = expVal * 10 + (token[ep] - '0');
                    }
                    ++ep;
                }
                if (negExp) expVal = -expVal;
            }
            if (mantissaExp + expVal < 0) {
                out = Json((!token.empty() && token[0] == '-') ? -0.0 : 0.0);
                return true;
            }
        }
        setErr("number out of range: " + token);
        return false;
    }

    bool parseArray(Json& out, int depth) {
        ++pos_;  // '['
        Json::Array arr;
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            out = Json(std::move(arr));
            return true;
        }
        while (pos_ < s_.size()) {
            Json elem;
            if (!parseValue(elem, depth)) return false;
            arr.push_back(std::move(elem));
            skipWs();
            if (pos_ >= s_.size()) {
                setErr("unterminated array");
                return false;
            }
            if (s_[pos_] == ']') {
                ++pos_;
                out = Json(std::move(arr));
                return true;
            }
            if (s_[pos_] != ',') {
                setErr("expected ',' or ']' in array at offset " + std::to_string(pos_));
                return false;
            }
            ++pos_;
        }
        setErr("unterminated array");
        return false;
    }

    bool parseObject(Json& out, int depth) {
        ++pos_;  // '{'
        Json obj = Json::MakeObject();
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            out = std::move(obj);
            return true;
        }
        while (pos_ < s_.size()) {
            skipWs();
            std::string key;
            if (!parseString(key)) return false;
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != ':') {
                setErr("expected ':' after object key at offset " + std::to_string(pos_));
                return false;
            }
            ++pos_;
            Json val;
            if (!parseValue(val, depth)) return false;
            obj[key] = std::move(val);
            skipWs();
            if (pos_ >= s_.size()) {
                setErr("unterminated object");
                return false;
            }
            if (s_[pos_] == '}') {
                ++pos_;
                out = std::move(obj);
                return true;
            }
            if (s_[pos_] != ',') {
                setErr("expected ',' or '}' in object at offset " + std::to_string(pos_));
                return false;
            }
            ++pos_;
        }
        setErr("unterminated object");
        return false;
    }

    const std::string& s_;
    size_t pos_ = 0;
    std::string err_;
};

void EscapeJsonString(std::string& out, const std::string& in) {
    out.push_back('"');
    for (unsigned char c : in) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

void DumpImpl(const Json& j, int indent, int level, std::string& out) {
    auto addIndent = [&](int lvl) {
        if (indent >= 0) {
            out.push_back('\n');
            out.append(static_cast<size_t>(indent * lvl), ' ');
        }
    };
    switch (j.type()) {
        case Json::Type::Null:
            out += "null";
            break;
        case Json::Type::Bool:
            out += j.asBool() ? "true" : "false";
            break;
        case Json::Type::Number:
            if (j.isInt()) {
                out += std::to_string(j.asInt());
            } else {
                double v = j.asDouble();
                if (!std::isfinite(v)) {
                    out += "null";
                } else {
                    std::ostringstream oss;
                    oss.imbue(std::locale::classic());
                    oss << std::setprecision(15) << v;
                    out += oss.str();
                }
            }
            break;
        case Json::Type::String:
            EscapeJsonString(out, j.asString());
            break;
        case Json::Type::Array: {
            const auto& arr = j.asArray();
            out.push_back('[');
            if (!arr.empty()) {
                for (size_t i = 0; i < arr.size(); ++i) {
                    if (i > 0) out.push_back(',');
                    addIndent(level + 1);
                    DumpImpl(arr[i], indent, level + 1, out);
                }
                addIndent(level);
            }
            out.push_back(']');
            break;
        }
        case Json::Type::Object: {
            const auto& obj = j.asObject();
            out.push_back('{');
            if (!obj.empty()) {
                for (size_t i = 0; i < obj.size(); ++i) {
                    if (i > 0) out.push_back(',');
                    addIndent(level + 1);
                    EscapeJsonString(out, obj[i].first);
                    out.push_back(':');
                    if (indent >= 0) out.push_back(' ');
                    DumpImpl(obj[i].second, indent, level + 1, out);
                }
                addIndent(level);
            }
            out.push_back('}');
            break;
        }
    }
}

}  // namespace

bool Json::has(const std::string& key) const {
    return get(key) != nullptr;
}

const Json* Json::get(const std::string& key) const {
    if (!isObject()) return nullptr;
    for (const auto& kv : obj_) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

Json* Json::getMut(const std::string& key) {
    if (!isObject()) return nullptr;
    for (auto& kv : obj_) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

Json& Json::operator[](const std::string& key) {
    auto& o = asObjectMut();
    for (auto& kv : o) {
        if (kv.first == key) return kv.second;
    }
    o.emplace_back(key, Json());
    return o.back().second;
}

std::string Json::getString(const std::string& key, const std::string& def) const {
    const Json* v = get(key);
    return (v && v->isString()) ? v->asString() : def;
}

int64_t Json::getInt(const std::string& key, int64_t def) const {
    const Json* v = get(key);
    return (v && v->isNumber()) ? v->asInt(def) : def;
}

double Json::getDouble(const std::string& key, double def) const {
    const Json* v = get(key);
    return (v && v->isNumber()) ? v->asDouble(def) : def;
}

bool Json::getBool(const std::string& key, bool def) const {
    const Json* v = get(key);
    return (v && v->isBool()) ? v->asBool(def) : def;
}

size_t Json::size() const {
    if (isArray()) return arr_.size();
    if (isObject()) return obj_.size();
    if (isString()) return str_.size();
    return 0;
}

std::string Json::dump(int indent) const {
    std::string out;
    DumpImpl(*this, indent, 0, out);
    return out;
}

bool Json::Parse(const std::string& text, Json& out, std::string* err) {
    Parser p(text);
    return p.parse(out, err);
}

}  // namespace rpa
