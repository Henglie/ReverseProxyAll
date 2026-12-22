#include "core/protocol.h"

#include "core/security_policy.h"
#include "core/sha256.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace rpa {

namespace {

constexpr const char* kLegacyStartFence = "<<<RPA/1>>>";
constexpr const char* kLegacyEndFence = "<<<END_RPA/1>>>";

std::string Trim(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string StripBomAndZeroWidth(const std::string& in, std::vector<RepairDiff>& repairs) {
    std::string out;
    out.reserve(in.size());
    bool stripped = false;
    size_t i = 0;
    if (in.size() >= 3 && static_cast<unsigned char>(in[0]) == 0xEF
        && static_cast<unsigned char>(in[1]) == 0xBB && static_cast<unsigned char>(in[2]) == 0xBF) {
        i = 3;
        stripped = true;
    }
    while (i < in.size()) {
        if (i + 2 < in.size() && static_cast<unsigned char>(in[i]) == 0xE2
            && static_cast<unsigned char>(in[i + 1]) == 0x80
            && (static_cast<unsigned char>(in[i + 2]) == 0x8B
                || static_cast<unsigned char>(in[i + 2]) == 0x8C
                || static_cast<unsigned char>(in[i + 2]) == 0x8D)) {
            i += 3;
            stripped = true;
            continue;
        }
        out.push_back(in[i++]);
    }
    if (stripped) {
        repairs.push_back({"strip_bom_zwsp", "Removed UTF-8 BOM or zero-width invisible characters"});
    }
    return out;
}

std::string StripMarkdownCodeFence(const std::string& in, std::vector<RepairDiff>& repairs) {
    std::string t = Trim(in);
    if (t.size() >= 6 && t.compare(0, 3, "```") == 0) {
        auto nl = t.find('\n');
        auto endFence = t.rfind("```");
        if (nl != std::string::npos && endFence != std::string::npos && endFence > nl) {
            repairs.push_back({"strip_markdown_fence", "Stripped Markdown code fence around JSON payload"});
            return Trim(t.substr(nl + 1, endFence - nl - 1));
        }
    }
    return t;
}

bool TryCloseMissingObjectBraceInArray(const std::string& in, std::string& out, int& insertedCount) {
    out.clear();
    out.reserve(in.size() + 8);
    insertedCount = 0;

    std::vector<char> stack;
    bool inStr = false;
    bool escaped = false;
    for (size_t i = 0; i < in.size(); ++i) {
        char c = in[i];
        if (inStr) {
            out.push_back(c);
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') {
            inStr = true;
            out.push_back(c);
            continue;
        }
        if (c == '{' || c == '[') {
            stack.push_back(c);
            out.push_back(c);
            continue;
        }
        if (c == '}') {
            if (stack.empty() || stack.back() != '{') return false;
            stack.pop_back();
            out.push_back(c);
            continue;
        }
        if (c == ']') {
            if (stack.size() >= 2 && stack.back() == '{' && stack[stack.size() - 2] == '[') {
                out.push_back('}');
                stack.pop_back();
                ++insertedCount;
            }
            if (stack.empty() || stack.back() != '[') return false;
            stack.pop_back();
            out.push_back(c);
            continue;
        }
        if (c == ',' && stack.size() >= 2 && stack.back() == '{' && stack[stack.size() - 2] == '[') {
            size_t nx = i + 1;
            while (nx < in.size() && std::isspace(static_cast<unsigned char>(in[nx]))) ++nx;
            if (nx < in.size() && in[nx] == '{') {
                out.push_back('}');
                stack.pop_back();
                ++insertedCount;
            }
        }
        out.push_back(c);
    }
    return !inStr && stack.empty() && insertedCount > 0;
}

std::string RepairJsonSyntaxDeterministic(const std::string& in, std::vector<RepairDiff>& repairs) {
    std::string cur = StripMarkdownCodeFence(in, repairs);

    // Normalize curly double quotes strictly OUTSIDE ASCII double-quoted JSON strings so valid
    // Chinese prose like "请点击“确定”按钮" is never corrupted during Level-1 repair.
    {
        std::string normQuotes;
        normQuotes.reserve(cur.size());
        bool qInStr = false, qEsc = false, changedQuotes = false;
        for (size_t i = 0; i < cur.size(); ++i) {
            char c = cur[i];
            if (qInStr) {
                normQuotes.push_back(c);
                if (qEsc) qEsc = false;
                else if (c == '\\') qEsc = true;
                else if (c == '"') qInStr = false;
                continue;
            }
            if (c == '"') {
                qInStr = true;
                normQuotes.push_back(c);
                continue;
            }
            if (i + 2 < cur.size() && static_cast<unsigned char>(cur[i]) == 0xE2
                && static_cast<unsigned char>(cur[i + 1]) == 0x80
                && (static_cast<unsigned char>(cur[i + 2]) == 0x9C
                    || static_cast<unsigned char>(cur[i + 2]) == 0x9D)) {
                normQuotes.push_back('"');
                i += 2;
                changedQuotes = true;
                continue;
            }
            normQuotes.push_back(c);
        }
        if (changedQuotes) {
            cur = std::move(normQuotes);
            repairs.push_back({"normalize_smart_quotes", "Normalized curly double quotes outside JSON strings"});
        }
    }

    std::string noComments;
    noComments.reserve(cur.size());
    bool inStr = false, escaped = false, strippedComment = false;
    for (size_t i = 0; i < cur.size(); ++i) {
        char c = cur[i];
        if (inStr) {
            noComments.push_back(c);
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') { inStr = true; noComments.push_back(c); continue; }
        if (c == '/' && i + 1 < cur.size() && cur[i + 1] == '/') {
            strippedComment = true;
            while (i < cur.size() && cur[i] != '\n') ++i;
            if (i < cur.size()) noComments.push_back('\n');
            continue;
        }
        noComments.push_back(c);
    }
    if (strippedComment) repairs.push_back({"strip_line_comments", "Removed // line comments outside JSON strings"});

    std::string noTrailing;
    noTrailing.reserve(noComments.size());
    inStr = false; escaped = false;
    bool removedTrailingComma = false;
    for (size_t i = 0; i < noComments.size(); ++i) {
        char c = noComments[i];
        if (inStr) {
            noTrailing.push_back(c);
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') { inStr = true; noTrailing.push_back(c); continue; }
        if (c == ',') {
            size_t j = i + 1;
            while (j < noComments.size() && std::isspace(static_cast<unsigned char>(noComments[j]))) ++j;
            if (j < noComments.size() && (noComments[j] == '}' || noComments[j] == ']')) {
                removedTrailingComma = true;
                continue;
            }
        }
        noTrailing.push_back(c);
    }
    if (removedTrailingComma) repairs.push_back({"remove_trailing_commas", "Removed trailing comma"});

    // Repair unescaped raw control chars (\n, \r, \t) and invalid single-backslash escapes (e.g. Windows \U, \')
    // strictly INSIDE JSON string literals without altering structure.
    std::string fixedStrs;
    fixedStrs.reserve(noTrailing.size() + 32);
    inStr = false;
    bool fixedRawCtrl = false;
    bool fixedBadEsc = false;
    auto isHex = [](char ch) {
        return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
    };
    for (size_t i = 0; i < noTrailing.size(); ++i) {
        char c = noTrailing[i];
        if (!inStr) {
            if (c == '"') inStr = true;
            fixedStrs.push_back(c);
            continue;
        }
        if (c == '"') {
            inStr = false;
            fixedStrs.push_back(c);
            continue;
        }
        if (c == '\n') { fixedStrs += "\\n"; fixedRawCtrl = true; continue; }
        if (c == '\r') { fixedStrs += "\\r"; fixedRawCtrl = true; continue; }
        if (c == '\t') { fixedStrs += "\\t"; fixedRawCtrl = true; continue; }
        if (c == '\\') {
            if (i + 1 >= noTrailing.size()) {
                fixedStrs += "\\\\";
                fixedBadEsc = true;
                continue;
            }
            char nx = noTrailing[i + 1];
            bool validEsc = (nx == '"' || nx == '\\' || nx == '/' || nx == 'b'
                             || nx == 'f' || nx == 'n' || nx == 'r' || nx == 't');
            if (nx == 'u') {
                validEsc = (i + 5 < noTrailing.size()
                            && isHex(noTrailing[i + 2]) && isHex(noTrailing[i + 3])
                            && isHex(noTrailing[i + 4]) && isHex(noTrailing[i + 5]));
            }
            if (validEsc) {
                fixedStrs.push_back('\\');
                fixedStrs.push_back(nx);
                ++i;
            } else if (nx == '\'' || nx == '`') {
                // Markdown-rendered replies can add \` around literal backticks. This is
                // not a JSON escape; valid \\ sequences were already preserved above.
                fixedStrs.push_back(nx);
                fixedBadEsc = true;
                ++i;
            } else {
                // e.g. Windows path "C:\Users\..." -> "C:\\Users\\...", or trailing `\` before raw `\n`.
                // Do not consume `nx` here so raw control chars (\n, \r, \t) are escaped on the next iteration.
                fixedStrs += "\\\\";
                fixedBadEsc = true;
            }
            continue;
        }
        fixedStrs.push_back(c);
    }
    if (fixedRawCtrl) repairs.push_back({"escape_raw_controls_in_string", "Escaped literal newline/tab inside JSON string"});
    if (fixedBadEsc) repairs.push_back({"escape_invalid_backslashes", "Normalized invalid backslash escape inside JSON string"});

    std::string braceClosed;
    int closedCount = 0;
    if (TryCloseMissingObjectBraceInArray(fixedStrs, braceClosed, closedCount)) {
        fixedStrs = std::move(braceClosed);
        repairs.push_back({"close_missing_object_brace_in_array",
                           "Closed " + std::to_string(closedCount) + " unclosed object element brace(s) inside array"});
    }

    return Trim(fixedStrs);
}

bool ValidateJsonAgainstSchema(const Json& value,
                               const Json& schema,
                               const std::string& path,
                               std::vector<std::string>& errors) {
    if (!schema.isObject()) return true;

    if (const Json* typeField = schema.get("type"); typeField && typeField->isString()) {
        const std::string& t = typeField->asString();
        bool match = false;
        if (t == "object") match = value.isObject();
        else if (t == "array") match = value.isArray();
        else if (t == "string") match = value.isString();
        else if (t == "boolean") match = value.isBool();
        else if (t == "null") match = value.isNull();
        else if (t == "number") match = value.isNumber();
        else if (t == "integer") {
            match = value.isNumber() && (value.isInt() || std::floor(value.asDouble()) == value.asDouble());
        } else {
            match = true;
        }
        if (!match) {
            errors.push_back(path + ": expected type '" + t + "'");
            return false;
        }
    }

    if (const Json* enumField = schema.get("enum"); enumField && enumField->isArray()) {
        std::string valDump = value.dump();
        bool found = false;
        for (const auto& opt : enumField->asArray()) {
            if (opt.dump() == valDump) { found = true; break; }
        }
        if (!found) errors.push_back(path + ": value not in allowed enum");
    }

    if (value.isObject()) {
        if (const Json* req = schema.get("required"); req && req->isArray()) {
            for (const auto& r : req->asArray()) {
                if (r.isString() && !value.has(r.asString())) {
                    errors.push_back(path + "." + r.asString() + ": missing required parameter");
                }
            }
        }
        const Json* props = schema.get("properties");
        const Json* addProps = schema.get("additionalProperties");
        bool forbidExtra = (addProps && addProps->isBool() && !addProps->asBool());

        for (const auto& kv : value.asObject()) {
            const Json* propSchema = (props && props->isObject()) ? props->get(kv.first) : nullptr;
            if (propSchema) {
                ValidateJsonAgainstSchema(kv.second, *propSchema, path + "." + kv.first, errors);
            } else if (forbidExtra) {
                errors.push_back(path + "." + kv.first + ": unexpected property not allowed by schema");
            }
        }
    } else if (value.isArray()) {
        if (const Json* items = schema.get("items"); items && items->isObject()) {
            const auto& arr = value.asArray();
            for (size_t i = 0; i < arr.size(); ++i) {
                ValidateJsonAgainstSchema(arr[i], *items, path + "[" + std::to_string(i) + "]", errors);
            }
        }
    } else if (value.isString()) {
        if (const Json* minLen = schema.get("minLength"); minLen && minLen->isNumber()) {
            if (static_cast<int64_t>(value.asString().size()) < minLen->asInt()) {
                errors.push_back(path + ": string shorter than minLength");
            }
        }
    }
    return errors.empty();
}

bool IsControlEnvelopeJsonCandidate(const std::string& block) {
    return block.find("\"tag\"") != std::string::npos
           || block.find("\"calls\"") != std::string::npos
           || block.find("\"done\"") != std::string::npos
           || block.find("\"ask\"") != std::string::npos
           || block.find("\"protocol\"") != std::string::npos
           || block.find("\"tool_calls\"") != std::string::npos
           || block.find("\"request_nonce\"") != std::string::npos;
}

bool LooksLikeBrokenControlAttempt(const std::string& text) {
    if (text.find(kLegacyStartFence) != std::string::npos || text.find(kLegacyEndFence) != std::string::npos) {
        return true;
    }
    if (text.find("\"calls\"") != std::string::npos && (text.find("\"tag\"") != std::string::npos || text.find("\"args\"") != std::string::npos || text.find("\"arguments\"") != std::string::npos)) {
        return true;
    }
    if (text.find("\"tool_calls\"") != std::string::npos || text.find("\"protocol\"") != std::string::npos) {
        return true;
    }
    return false;
}

std::vector<std::string> ExtractLegacyFencedBlocks(const std::string& text, bool& hasUnclosed) {
    std::vector<std::string> blocks;
    hasUnclosed = false;
    size_t pos = 0;
    const size_t slen = std::char_traits<char>::length(kLegacyStartFence);
    const size_t elen = std::char_traits<char>::length(kLegacyEndFence);
    while (pos < text.size()) {
        size_t s = text.find(kLegacyStartFence, pos);
        if (s == std::string::npos) break;
        size_t e = text.find(kLegacyEndFence, s + slen);
        if (e == std::string::npos) { hasUnclosed = true; break; }
        blocks.push_back(Trim(text.substr(s + slen, e - (s + slen))));
        pos = e + elen;
    }
    return blocks;
}

// JSON-string-aware balanced `{ ... }` scanner starting at `openBracePos`.
// Returns npos if unclosed; ignores braces, comments, and ``` inside quoted JSON strings.
size_t FindBalancedJsonObjectEnd(const std::string& text, size_t openBracePos) {
    if (openBracePos >= text.size() || text[openBracePos] != '{') return std::string::npos;
    int depth = 0;
    bool inStr = false;
    bool escaped = false;
    for (size_t j = openBracePos; j < text.size(); ++j) {
        char c = text[j];
        if (inStr) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') { inStr = true; continue; }
        if (c == '/' && j + 1 < text.size() && text[j + 1] == '/') {
            while (j < text.size() && text[j] != '\n') ++j;
            continue;
        }
        if (c == '{') ++depth;
        else if (c == '}') {
            --depth;
            if (depth == 0) return j;
        }
    }
    return std::string::npos;
}

std::string ToLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (static_cast<unsigned char>(c) < 128) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }
    return out;
}

bool ParsePositiveIntStrict(const std::string& s, int& out) {
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (!std::isdigit(c)) return false;
    }
    char* endp = nullptr;
    errno = 0;
    long long v = std::strtoll(s.c_str(), &endp, 10);
    if (errno != 0 || !endp || *endp != '\0' || v < 1 || v > 2147483647LL) return false;
    out = static_cast<int>(v);
    return true;
}

struct FenceOpenInfo {
    char ch = 0;
    size_t count = 0;
    size_t indent = 0;
    std::string info;
};

bool ParseFenceOpen(const std::string& line, FenceOpenInfo& out, size_t maxIndent = 3) {
    size_t i = 0;
    while (i < line.size() && i < maxIndent && line[i] == ' ') ++i;
    if (i >= line.size() || (line[i] != '`' && line[i] != '~')) return false;
    char ch = line[i];
    size_t j = i;
    while (j < line.size() && line[j] == ch) ++j;
    size_t cnt = j - i;
    if (cnt < 3) return false;
    std::string rest = line.substr(j);
    if (ch == '`' && rest.find('`') != std::string::npos) {
        // CommonMark: backtick fence info string cannot contain backticks (prevents matching inline ```code```).
        return false;
    }
    out.ch = ch;
    out.count = cnt;
    out.indent = i;
    out.info = Trim(rest);
    return true;
}

bool IsFenceClose(const std::string& line, char ch, size_t minCount, size_t maxIndent = 3) {
    size_t i = 0;
    while (i < line.size() && i < maxIndent && line[i] == ' ') ++i;
    size_t j = i;
    while (j < line.size() && line[j] == ch) ++j;
    if (j - i < minCount) return false;
    while (j < line.size() && (line[j] == ' ' || line[j] == '\t')) ++j;
    return j == line.size();
}

// Rich-text copy can serialize the entire JSON reply as escaped Markdown.
std::string RestoreMarkdownCopiedJson(const std::string& text, std::vector<RepairDiff>& repairs,
                                      bool& incomplete) {
    incomplete = false;
    std::string trimmed = Trim(text);
    size_t nl = trimmed.find('\n');
    if (nl == std::string::npos) return text;
    std::string first = Trim(trimmed.substr(0, nl));
    // Require the escaped JSON fence AND Markdown hard break: this identifies a
    // serialized rich-text document, not JSON containing intentional backslashes.
    if (first != "\\`\\`\\`json\\" && first != "\\`\\`\\`jsonc\\") return text;
    const size_t lastNl = trimmed.rfind('\n');
    if (Trim(trimmed.substr(lastNl + 1)) != "\\`\\`\\`") {
        incomplete = true;
        return text;
    }

    std::string restored;
    restored.reserve(trimmed.size());
    bool leading = true;
    for (size_t i = 0; i < trimmed.size(); ++i) {
        // Rich-text serializers encode indentation spaces to prevent Markdown
        // from treating JSON indentation as a code block. Never decode entities
        // inside JSON values (e.g. HTML source containing literal &#x20;).
        if (leading && (trimmed.compare(i, 6, "&#x20;") == 0 || trimmed.compare(i, 5, "&#32;") == 0)) {
            size_t length = trimmed[i + 2] == 'x' ? 6 : 5;
            restored += ' ';
            i += length - 1;
            continue;
        }
        char c = trimmed[i];
        if (c == '\\' && i + 1 < trimmed.size()) {
            char nx = trimmed[i + 1];
            // CommonMark backslash escapes apply to ASCII punctuation only.
            // Decode exactly ONE transport layer; JSON \n/\t/\u remain intact.
            if ((nx >= '!' && nx <= '/') || (nx >= ':' && nx <= '@')
                || (nx >= '[' && nx <= '`') || (nx >= '{' && nx <= '~')) {
                c = nx;
                ++i;
            } else if (nx == '\n' || (nx == '\r' && i + 2 < trimmed.size() && trimmed[i + 2] == '\n')) {
                // Drop the hard-break marker but keep the physical newline.
                continue;
            }
        }
        restored += c;
        if (c == '\n') leading = true;
        else if (c != ' ' && c != '\t' && c != '\r') leading = false;
    }
    repairs.push_back({"restore_markdown_copy_layer", "Decoded one Markdown rich-text copy layer around JSON"});
    return restored;
}

// Recover only whole escaped fence lines, never backticks inside code/data.
// A matching opening/closing pair is required before changing either line.
std::string RestoreEscapedJsonFences(const std::string& text, std::vector<RepairDiff>& repairs,
                                    bool& unclosed) {
    unclosed = false;
    std::string out;
    size_t pos = 0, copied = 0;
    bool inFence = false;
    FenceOpenInfo active;
    size_t pendingStart = std::string::npos, pendingEnd = 0;
    std::string pendingOpen;
    size_t pendingCount = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        size_t end = nl == std::string::npos ? text.size() : nl;
        std::string line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t next = nl == std::string::npos ? text.size() : nl + 1;
        if (inFence) {
            if (IsFenceClose(line, active.ch, active.count, std::max<size_t>(3, active.indent + 1))) inFence = false;
        } else {
            FenceOpenInfo fo;
            if (ParseFenceOpen(line, fo, 4)) {
                // Do not reinterpret escaped fence examples in actual code blocks.
                inFence = true;
                active = fo;
                pendingStart = std::string::npos;
            } else {
                size_t i = 0;
                while (i < line.size() && i < 4 && line[i] == ' ') ++i;
                size_t indent = i, count = 0;
                while (i + 1 < line.size() && line[i] == '\\' && line[i + 1] == '`') { i += 2; ++count; }
                if (count >= 3) {
                    std::string info = ToLowerAscii(Trim(line.substr(i)));
                    if (pendingStart != std::string::npos && count >= pendingCount && info.empty()) {
                        out.append(text, copied, pendingStart - copied);
                        out += pendingOpen;
                        out.append(text, pendingEnd, pos - pendingEnd);
                        out += std::string(indent, ' ') + std::string(count, '`');
                        if (end < next) out += '\n';
                        copied = next;
                        pendingStart = std::string::npos;
                        repairs.push_back({"restore_escaped_json_fences", "Restored Markdown-escaped JSON fence lines"});
                    } else if (info == "json" || info == "jsonc") {
                        pendingStart = pos;
                        pendingOpen = std::string(indent, ' ') + std::string(count, '`') + info + '\n';
                        pendingCount = count;
                        pendingEnd = next;
                    }
                }
            }
        }
        pos = next;
    }
    if (pendingStart != std::string::npos) {
        unclosed = IsControlEnvelopeJsonCandidate(text.substr(pendingEnd));
    }
    if (out.empty()) return text;
    out.append(text, copied, text.size() - copied);
    return out;
}

// Checks whether an unbalanced `{...` starting inside a fenced JSON block actually reached a real
// closing fence line OUTSIDE any JSON string literal (distinguishing dropped '}' syntax bugs from
// genuine mid-stream truncation). Returns true if a clean outside-string closing fence was found.
bool InspectClosedFenceBraceBalance(const std::string& text,
                                    size_t openBracePos,
                                    char fenceCh,
                                    size_t minFenceCount,
                                    size_t closeMaxIndent,
                                    size_t& closeFencePosOut,
                                    size_t& closeFenceNextPosOut,
                                    int& missingBracesOut) {
    closeFencePosOut = std::string::npos;
    closeFenceNextPosOut = std::string::npos;
    missingBracesOut = 0;
    if (openBracePos >= text.size() || text[openBracePos] != '{') return false;
    int depth = 0;
    bool inStr = false;
    bool escaped = false;
    bool atLineStart = (openBracePos == 0 || text[openBracePos - 1] == '\n');
    for (size_t j = openBracePos; j < text.size(); ++j) {
        char c = text[j];
        if (!inStr && atLineStart) {
            size_t nl = text.find('\n', j);
            size_t lineEnd = (nl == std::string::npos) ? text.size() : nl;
            std::string line = text.substr(j, lineEnd - j);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (IsFenceClose(line, fenceCh, minFenceCount, closeMaxIndent)) {
                closeFencePosOut = j;
                closeFenceNextPosOut = (nl == std::string::npos) ? text.size() : (nl + 1);
                missingBracesOut = depth;
                return true;
            }
        }
        atLineStart = (c == '\n');
        if (inStr) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') { inStr = true; continue; }
        if (c == '/' && j + 1 < text.size() && text[j + 1] == '/') {
            while (j < text.size() && text[j] != '\n') ++j;
            atLineStart = (j < text.size() && text[j] == '\n');
            continue;
        }
        if (c == '{') ++depth;
        else if (c == '}') --depth;
    }
    return false;
}

// Extracts standard ```json ... ``` / ````json ... ```` (or ``` ... ```) blocks that look like control payloads.
// Uses CommonMark line-anchored fence detection + JSON-string-aware brace balancing so inline triple backticks
// and nested ```python ... ``` inside `"done"` or `"content"` strings NEVER desync or prematurely truncate!
std::vector<std::string> ExtractMarkdownJsonBlocks(const std::string& text,
                                                   bool& hasUnclosedControlBlock,
                                                   std::string& unbalancedBraceHint) {
    std::vector<std::string> blocks;
    hasUnclosedControlBlock = false;
    unbalancedBraceHint.clear();

    auto findClosingFenceLine = [&](size_t startPos, char ch, size_t minCount, size_t maxIndent,
                                    size_t& closeStartOut, size_t& nextPosOut) -> bool {
        size_t p = startPos;
        while (p <= text.size()) {
            size_t nl = text.find('\n', p);
            size_t lineEnd = (nl == std::string::npos) ? text.size() : nl;
            std::string line = text.substr(p, lineEnd - p);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (IsFenceClose(line, ch, minCount, maxIndent)) {
                closeStartOut = p;
                nextPosOut = (nl == std::string::npos) ? text.size() : (nl + 1);
                return true;
            }
            if (nl == std::string::npos) break;
            p = nl + 1;
        }
        return false;
    };

    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        size_t lineEnd = (nl == std::string::npos) ? text.size() : nl;
        std::string line = text.substr(pos, lineEnd - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t nextLinePos = (nl == std::string::npos) ? text.size() : (nl + 1);

        FenceOpenInfo fo;
        if (!ParseFenceOpen(line, fo, 4)) {
            if (nl == std::string::npos) break;
            pos = nextLinePos;
            continue;
        }

        const size_t closeMaxIndent = std::max<size_t>(3, fo.indent + 1);
        std::string lang = ToLowerAscii(fo.info);
        if (auto sp = lang.find_first_of(" \t"); sp != std::string::npos) {
            lang = lang.substr(0, sp);
        }
        const bool isJsonFence = (lang.empty() || lang == "json" || lang == "jsonc");

        if (!isJsonFence) {
            size_t cs = 0, np = 0;
            if (!findClosingFenceLine(nextLinePos, fo.ch, fo.count, closeMaxIndent, cs, np)) {
                break;
            }
            pos = np;
            continue;
        }

        if (nl == std::string::npos) break;
        size_t bodyStart = nextLinePos;
        while (bodyStart < text.size() && std::isspace(static_cast<unsigned char>(text[bodyStart]))) ++bodyStart;

        if (bodyStart < text.size() && text[bodyStart] == '{') {
            size_t objEnd = FindBalancedJsonObjectEnd(text, bodyStart);
            if (objEnd != std::string::npos) {
                std::string candidate = text.substr(bodyStart, objEnd - bodyStart + 1);
                size_t searchCloseFrom = objEnd + 1;
                size_t closeStart = 0, afterClose = 0;
                if (!findClosingFenceLine(searchCloseFrom, fo.ch, fo.count, closeMaxIndent, closeStart, afterClose)) {
                    if (IsControlEnvelopeJsonCandidate(candidate)) {
                        hasUnclosedControlBlock = true;
                    }
                    break;
                }
                if (IsControlEnvelopeJsonCandidate(candidate)) {
                    blocks.push_back(std::move(candidate));
                }
                pos = afterClose;
                continue;
            }
            size_t closeFence = std::string::npos;
            size_t afterClose = std::string::npos;
            int missingBraces = 0;
            if (InspectClosedFenceBraceBalance(text, bodyStart, fo.ch, fo.count, closeMaxIndent,
                                               closeFence, afterClose, missingBraces)) {
                std::string closedBody = Trim(text.substr(bodyStart, closeFence - bodyStart));
                if (IsControlEnvelopeJsonCandidate(closedBody)) {
                    std::string probe;
                    int inserted = 0;
                    if (missingBraces > 0 && TryCloseMissingObjectBraceInArray(closedBody, probe, inserted)) {
                        blocks.push_back(std::move(closedBody));
                        pos = afterClose;
                        continue;
                    }
                    if (missingBraces > 0) {
                        unbalancedBraceHint = "JSON inside ```json block is missing "
                                              + std::to_string(missingBraces)
                                              + " closing '}' (check that each call's \"args\":{...} AND the call object itself are closed with '}}' before ']' or ',{\"id\":').";
                    } else {
                        unbalancedBraceHint = "JSON inside ```json block has unbalanced '{' / '}' braces.";
                    }
                    return {};
                }
                pos = afterClose;
                continue;
            }
            std::string tail = text.substr(bodyStart);
            if (IsControlEnvelopeJsonCandidate(tail)) {
                hasUnclosedControlBlock = true;
            }
            break;
        }

        size_t closeStart = 0, afterClose = 0;
        if (!findClosingFenceLine(nextLinePos, fo.ch, fo.count, closeMaxIndent, closeStart, afterClose)) {
            std::string tail = text.substr(nextLinePos);
            if (IsControlEnvelopeJsonCandidate(tail)) {
                hasUnclosedControlBlock = true;
            }
            break;
        }
        std::string body = Trim(text.substr(nextLinePos, closeStart - nextLinePos));
        if (!body.empty() && body.front() == '{' && IsControlEnvelopeJsonCandidate(body)) {
            blocks.push_back(std::move(body));
        }
        pos = afterClose;
    }
    return blocks;
}

bool HasEnvelopeActionOrPayloadKey(const std::string& block) {
    return block.find("\"calls\"") != std::string::npos
           || block.find("\"done\"") != std::string::npos
           || block.find("\"ask\"") != std::string::npos
           || block.find("\"type\"") != std::string::npos
           || block.find("\"message\"") != std::string::npos
           || block.find("\"text\"") != std::string::npos
           || block.find("\"protocol\"") != std::string::npos;
}

// Extracts balanced top-level JSON objects embedded in browser-copied text (e.g. thinking prose + "json\n\n{...}" without ``` fences).
std::vector<std::string> ExtractEmbeddedControlJsonObjects(const std::string& text) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] != '{') { ++i; continue; }
        size_t end = FindBalancedJsonObjectEnd(text, i);
        if (end != std::string::npos) {
            std::string candidate = text.substr(i, end - i + 1);
            if (IsControlEnvelopeJsonCandidate(candidate) && HasEnvelopeActionOrPayloadKey(candidate)) {
                out.push_back(std::move(candidate));
            }
            i = end + 1;
        } else {
            ++i;
        }
    }
    return out;
}

bool ParseCompactTag(const std::string& tag, std::string& sess, int& turn, std::string& nonce) {
    std::string t = Trim(tag);
    if (!t.empty() && t.front() == '#') t.erase(0, 1);
    auto p1 = t.find('/');
    if (p1 == std::string::npos) return false;
    auto p2 = t.find('/', p1 + 1);
    if (p2 == std::string::npos) return false;
    sess = t.substr(0, p1);
    std::string turnStr = t.substr(p1 + 1, p2 - p1 - 1);
    nonce = t.substr(p2 + 1);
    if (sess.empty() || turnStr.empty() || nonce.empty()) return false;
    return ParsePositiveIntStrict(turnStr, turn);
}

// ── Markdown Protocol Helpers (Pure Deterministic, CommonMark Fence-Aware) ──

std::vector<std::string> SplitLinesNormalized(const std::string& text) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size()) {
        size_t nl = text.find('\n', start);
        if (nl == std::string::npos) {
            std::string line = text.substr(start);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(std::move(line));
            break;
        }
        std::string line = text.substr(start, nl - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        start = nl + 1;
    }
    return lines;
}

bool IsHorizontalRuleLine(const std::string& line) {
    std::string t = Trim(line);
    if (t.size() < 3) return false;
    char ch = t[0];
    if (ch != '-' && ch != '*' && ch != '_') return false;
    size_t count = 0;
    for (char c : t) {
        if (c == ch) ++count;
        else if (c != ' ' && c != '\t') return false;
    }
    return count >= 3;
}

bool FindColonSeparator(const std::string& s, size_t& posOut, size_t& lenOut) {
    size_t asciiPos = s.find(':');
    size_t fullPos = s.find("\xEF\xBC\x9A");  // UTF-8 fullwidth colon '：'
    if (asciiPos == std::string::npos && fullPos == std::string::npos) return false;
    if (fullPos == std::string::npos || (asciiPos != std::string::npos && asciiPos < fullPos)) {
        posOut = asciiPos;
        lenOut = 1;
    } else {
        posOut = fullPos;
        lenOut = 3;
    }
    return true;
}

std::string StripOuterBackticks(const std::string& s) {
    std::string t = Trim(s);
    if (t.size() >= 2 && t.front() == '`' && t.back() == '`') {
        std::string inner = t.substr(1, t.size() - 2);
        if (inner.find('`') == std::string::npos) return inner;
    }
    return t;
}

std::string StripMarkdownBoldAndCode(const std::string& s) {
    std::string t = Trim(s);
    bool changed = true;
    while (changed && t.size() >= 2) {
        changed = false;
        if (t.size() >= 4 && t.compare(0, 2, "**") == 0 && t.compare(t.size() - 2, 2, "**") == 0) {
            t = Trim(t.substr(2, t.size() - 4));
            changed = true;
        } else if (t.size() >= 4 && t.compare(0, 2, "__") == 0 && t.compare(t.size() - 2, 2, "__") == 0) {
            t = Trim(t.substr(2, t.size() - 4));
            changed = true;
        } else if (t.front() == '`' && t.back() == '`' && t.substr(1, t.size() - 2).find('`') == std::string::npos) {
            t = Trim(t.substr(1, t.size() - 2));
            changed = true;
        }
    }
    return t;
}

std::string CleanTagToken(const std::string& raw) {
    std::string t = StripMarkdownBoldAndCode(raw);
    auto stripPair = [&](const std::string& l, const std::string& r) {
        if (t.size() >= l.size() + r.size()
            && t.compare(0, l.size(), l) == 0
            && t.compare(t.size() - r.size(), r.size(), r) == 0) {
            t = Trim(t.substr(l.size(), t.size() - l.size() - r.size()));
        }
    };
    stripPair("\"", "\"");
    stripPair("'", "'");
    stripPair("\xE3\x80\x8C", "\xE3\x80\x8D");  // 「」
    stripPair("\xE3\x80\x90", "\xE3\x80\x91");  // 【】
    if (!t.empty() && t.front() == '#') t.erase(0, 1);
    return Trim(t);
}

bool LooksLikeTagValue(const std::string& rawVal) {
    std::string t = CleanTagToken(rawVal);
    if (t.empty()) return false;
    // Slash form: a/12/b
    auto p1 = t.find('/');
    if (p1 != std::string::npos) {
        auto p2 = t.find('/', p1 + 1);
        if (p2 != std::string::npos && p1 > 0 && p2 > p1 + 1 && p2 + 1 < t.size()) {
            std::string mid = t.substr(p1 + 1, p2 - p1 - 1);
            bool allDig = !mid.empty();
            for (unsigned char c : mid) if (!std::isdigit(c)) { allDig = false; break; }
            if (allDig) return true;
        }
    }
    // Simplified dash form: a7f3-2-9c21 or s_a7f3-2-r_9c21
    auto d1 = t.find('-');
    if (d1 != std::string::npos) {
        auto d2 = t.find('-', d1 + 1);
        if (d2 != std::string::npos && t.find('-', d2 + 1) == std::string::npos
            && d1 >= 3 && d2 > d1 + 1 && t.size() - d2 - 1 >= 3) {
            std::string p1s = t.substr(0, d1);
            std::string mid = t.substr(d1 + 1, d2 - d1 - 1);
            std::string p3s = t.substr(d2 + 1);
            bool allDig = !mid.empty();
            for (unsigned char c : mid) if (!std::isdigit(c)) { allDig = false; break; }
            auto isIdToken = [](const std::string& x) {
                for (unsigned char c : x) {
                    if (!(std::isalnum(c) || c == '_')) return false;
                }
                return true;
            };
            if (allDig && isIdToken(p1s) && isIdToken(p3s)) return true;
        }
    }
    return false;
}

bool ParseMdTagValue(const std::string& rawVal,
                     const TurnExpectation& expected,
                     std::string& sess,
                     int& turn,
                     std::string& nonce) {
    std::string t = CleanTagToken(rawVal);
    if (ParseCompactTag(t, sess, turn, nonce)) return true;

    // Support simplified dash shorthand (e.g. a7f3-2-9c21 or s_a7f3-2-r_9c21)
    // while preserving 100% strict 3-part verification of session, turn, and nonce!
    auto d1 = t.find('-');
    if (d1 == std::string::npos) return false;
    auto d2 = t.find('-', d1 + 1);
    if (d2 == std::string::npos || t.find('-', d2 + 1) != std::string::npos) return false;
    std::string p1 = t.substr(0, d1);
    std::string turnStr = t.substr(d1 + 1, d2 - d1 - 1);
    std::string p3 = t.substr(d2 + 1);
    if (p1.empty() || turnStr.empty() || p3.empty()) return false;
    if (!ParsePositiveIntStrict(turnStr, turn)) return false;

    if (p1 == expected.sessionId) {
        sess = p1;
    } else if (p1.rfind("s_", 0) != 0 && ("s_" + p1) == expected.sessionId) {
        sess = "s_" + p1;
    } else {
        sess = p1;
    }

    if (p3 == expected.requestNonce) {
        nonce = p3;
    } else if (p3.rfind("r_", 0) != 0 && ("r_" + p3) == expected.requestNonce) {
        nonce = "r_" + p3;
    } else {
        nonce = p3;
    }
    return true;
}

bool IsMdAnchorLabel(const std::string& labelRaw) {
    std::string lbl = StripMarkdownBoldAndCode(labelRaw);
    std::string low = ToLowerAscii(lbl);
    return low == "ref" || low == "reference" || low == "tag"
           || low == "turn ref" || low == "turn-ref" || low == "turn_ref"
           || low == "record"
           || lbl == "\xE7\xBC\x96\xE5\x8F\xB7"                   // 编号
           || lbl == "\xE8\xAE\xB0\xE5\xBD\x95\xE5\x8F\xB7"       // 记录号
           || lbl == "\xE5\x8F\x82\xE8\x80\x83\xE5\x8F\xB7"       // 参考号
           || lbl == "\xE8\xBD\xAE\xE6\xAC\xA1\xE7\xBC\x96\xE5\x8F\xB7"  // 轮次编号
           || lbl == "\xE8\xAE\xB0\xE5\x8F\xB7"                   // 记号
           || lbl == "\xE6\xA0\x87\xE8\xAF\x86";                  // 标识
}

bool TryParseMdAnchorLine(const std::string& line, std::string& rawValOut, bool& looksStructuredOut) {
    std::string s = Trim(line);
    if (s.empty()) return false;
    // Strip optional blockquote prefix(es) and bullet prefix
    while (!s.empty() && s[0] == '>') {
        s = Trim(s.substr(1));
    }
    if (s.size() >= 2 && (s[0] == '-' || s[0] == '*') && s[1] == ' ') {
        s = Trim(s.substr(2));
    }
    // Strip leading bold around entire line like "**编号：s_1/1/r_1**"
    if (s.size() >= 4 && s.compare(0, 2, "**") == 0 && s.compare(s.size() - 2, 2, "**") == 0) {
        std::string inner = Trim(s.substr(2, s.size() - 4));
        if (inner.find("**") == std::string::npos) s = inner;
    }

    size_t cpos = 0, clen = 0;
    if (!FindColonSeparator(s, cpos, clen)) return false;
    std::string label = Trim(s.substr(0, cpos));
    std::string val = Trim(s.substr(cpos + clen));
    // Handle `**编号：** value` ONLY when label actually started with an unclosed `**`
    const bool unclosedBoldLabel = label.rfind("**", 0) == 0 && label.size() > 2
                                   && label.compare(label.size() - 2, 2, "**") != 0;
    if (unclosedBoldLabel && val.rfind("**", 0) == 0) val = Trim(val.substr(2));
    if (unclosedBoldLabel) label = Trim(label.substr(2));
    if (!IsMdAnchorLabel(label)) return false;
    rawValOut = CleanTagToken(val);
    looksStructuredOut = LooksLikeTagValue(rawValOut);
    return true;
}

struct MdStepHeadingMatch {
    std::string explicitCallId;
    int stepNumber = 0;
    std::string toolName;
    bool recoveredWithoutHashes = false;
    bool strippedToolComment = false;
};

bool TryParseMdStepHeading(const std::string& line,
                           const std::map<std::string, const HostToolDef*>& toolMap,
                           bool allowStrippedHeading,
                           MdStepHeadingMatch& out) {
    out = MdStepHeadingMatch{};
    std::string s = Trim(line);
    if (s.empty()) return false;

    int hashes = 0;
    while (hashes < static_cast<int>(s.size()) && s[hashes] == '#') ++hashes;
    bool hasHashes = (hashes >= 1 && hashes <= 3 && hashes < static_cast<int>(s.size()) && s[hashes] == ' ');
    if (hasHashes) {
        s = Trim(s.substr(hashes));
    } else {
        if (!allowStrippedHeading) return false;
        if (hashes >= 4) return false;  // #### is parameter subheading, never a step heading
        // Reject list items as step headings
        if (s.size() >= 2 && (s[0] == '-' || s[0] == '*') && s[1] == ' ') return false;
        out.recoveredWithoutHashes = true;
    }

    s = StripMarkdownBoldAndCode(s);
    size_t cpos = 0, clen = 0;
    if (!FindColonSeparator(s, cpos, clen)) return false;

    std::string left = Trim(s.substr(0, cpos));
    std::string right = Trim(s.substr(cpos + clen));
    if (left.empty() || right.empty()) return false;

    // Match Chinese or English step prefix
    std::string restAfterKw;
    bool kwMatched = false;
    static const std::vector<std::string> kZhKws = {
        "\xE6\xAD\xA5\xE9\xAA\xA4",  // 步骤
        "\xE6\x93\x8D\xE4\xBD\x9C",  // 操作
        "\xE5\x8A\xA8\xE4\xBD\x9C",  // 动作
        "\xE6\x89\xA7\xE8\xA1\x8C",  // 执行
    };
    for (const auto& kw : kZhKws) {
        if (left.compare(0, kw.size(), kw) == 0) {
            restAfterKw = Trim(left.substr(kw.size()));
            kwMatched = true;
            break;
        }
    }
    if (!kwMatched) {
        std::string lowLeft = ToLowerAscii(left);
        static const std::vector<std::string> kEnKws = {"step", "action", "call", "tool"};
        for (const auto& kw : kEnKws) {
            if (lowLeft.compare(0, kw.size(), kw) == 0
                && (lowLeft.size() == kw.size() || !std::isalpha(static_cast<unsigned char>(lowLeft[kw.size()])))) {
                restAfterKw = Trim(left.substr(kw.size()));
                kwMatched = true;
                break;
            }
        }
    }
    if (!kwMatched) return false;

    // Parse optional step index or explicit call id from `restAfterKw`
    // Accepts: "", "1", "#1", "c2_1", "1 (c2_a)", "1（c2_a）"
    if (!restAfterKw.empty()) {
        std::string r = restAfterKw;
        if (!r.empty() && r[0] == '#') r = Trim(r.substr(1));

        // Check for parenthesized explicit call ID e.g. `1 (c2_a)` or `1（c2_a）`
        auto extractParenId = [&](const std::string& openP, const std::string& closeP) {
            auto op = r.find(openP);
            auto cp = (op != std::string::npos) ? r.find(closeP, op + openP.size()) : std::string::npos;
            if (op != std::string::npos && cp != std::string::npos) {
                std::string innerId = Trim(r.substr(op + openP.size(), cp - (op + openP.size())));
                if (!innerId.empty()) out.explicitCallId = innerId;
                r = Trim(r.substr(0, op));
            }
        };
        extractParenId("(", ")");
        extractParenId("\xEF\xBC\x88", "\xEF\xBC\x89");  // （）

        if (!r.empty()) {
            bool allDigits = true;
            for (unsigned char c : r) if (!std::isdigit(c)) { allDigits = false; break; }
            if (allDigits) {
                if (!ParsePositiveIntStrict(r, out.stepNumber)) return false;
            } else {
                // Allow valid explicit call ID token (e.g. c2_1, call_1); reject multi-word prose headings!
                bool validId = true;
                for (unsigned char c : r) {
                    if (!(std::isalnum(c) || c == '_' || c == '-')) { validId = false; break; }
                }
                if (!validId) return false;
                out.explicitCallId = r;
            }
        }
    }

    // Resolve tool name from right side
    std::string cleanedRight = StripMarkdownBoldAndCode(right);
    if (cleanedRight.empty()) return false;

    if (toolMap.find(cleanedRight) != toolMap.end()) {
        out.toolName = cleanedRight;
        return true;
    }

    auto startsWithExplicitCommentDelim = [](const std::string& suffix) -> bool {
        std::string t = Trim(suffix);
        if (t.empty()) return true;
        if (t[0] == '(' || t[0] == '-' || t[0] == '#' || t[0] == '|' || t[0] == ',' || t[0] == ';') return true;
        if (t.rfind("//", 0) == 0) return true;
        if (t.rfind("\xE2\x80\x94", 0) == 0 || t.rfind("\xE2\x80\x93", 0) == 0) return true;  // — / –
        if (t.rfind("\xEF\xBC\x88", 0) == 0 || t.rfind("\xEF\xBC\x8C", 0) == 0 || t.rfind("\xEF\xBC\x9B", 0) == 0) {
            return true;  // （ / ， / ；
        }
        return false;
    };

    // Try leading identifier token (e.g. "`read` — 查看主文件" or "read（查看）"),
    // requiring an explicit comment delimiter so prose like "### Step 1: read the README file" never false-triggers.
    std::string work = right;
    if (work.rfind("**", 0) == 0) work = work.substr(2);
    if (!work.empty() && work[0] == '`') {
        size_t closeTick = work.find('`', 1);
        if (closeTick != std::string::npos) {
            std::string tok = Trim(work.substr(1, closeTick - 1));
            std::string afterTick = work.substr(closeTick + 1);
            if (afterTick.rfind("**", 0) == 0) afterTick = afterTick.substr(2);
            if (!tok.empty() && toolMap.find(tok) != toolMap.end() && startsWithExplicitCommentDelim(afterTick)) {
                out.toolName = tok;
                out.strippedToolComment = !Trim(afterTick).empty();
                return true;
            }
        }
    }
    size_t tokEnd = 0;
    while (tokEnd < cleanedRight.size()) {
        unsigned char c = static_cast<unsigned char>(cleanedRight[tokEnd]);
        if (std::isalnum(c) || c == '_' || c == '-' || c == '.' || c == ':') ++tokEnd;
        else break;
    }
    if (tokEnd > 0) {
        std::string firstTok = cleanedRight.substr(0, tokEnd);
        std::string restRight = cleanedRight.substr(tokEnd);
        const bool hasCommentDelim = startsWithExplicitCommentDelim(restRight);
        if (toolMap.find(firstTok) != toolMap.end() && hasCommentDelim) {
            out.toolName = firstTok;
            if (!Trim(restRight).empty()) out.strippedToolComment = true;
            return true;
        }
        // If this is a strict heading (### 步骤 1：unknown_tool), still capture it so UNKNOWN_TOOL is reported,
        // without capturing ordinary prose headings like "### Step 1: Inspect the build logs".
        if (!out.recoveredWithoutHashes && hasCommentDelim) {
            out.toolName = firstTok;
            return true;
        }
    }
    return false;
}

enum class MdSpecialSectionKind {
    None,
    Final,
    Question,
    Error,
    Artifacts,
    InlineFile
};

bool TryParseMdSpecialSection(const std::string& line, MdSpecialSectionKind& kindOut, std::string& argOut) {
    kindOut = MdSpecialSectionKind::None;
    argOut.clear();
    std::string s = Trim(line);
    int hashes = 0;
    while (hashes < static_cast<int>(s.size()) && s[hashes] == '#') ++hashes;
    if (hashes < 1 || hashes > 3 || hashes >= static_cast<int>(s.size()) || s[hashes] != ' ') return false;

    std::string title = StripMarkdownBoldAndCode(s.substr(hashes));
    if (title.empty()) return false;
    std::string low = ToLowerAscii(title);

    // Inline file heading: `### 生成文件：path`, `### 内联文件：path`, `### File: path`, `### Inline File: path`
    size_t cpos = 0, clen = 0;
    if (FindColonSeparator(title, cpos, clen)) {
        std::string lbl = StripMarkdownBoldAndCode(title.substr(0, cpos));
        std::string lowLbl = ToLowerAscii(lbl);
        if (lbl == "\xE7\x94\x9F\xE6\x88\x90\xE6\x96\x87\xE4\xBB\xB6"      // 生成文件
            || lbl == "\xE5\x86\x85\xE8\x81\x94\xE6\x96\x87\xE4\xBB\xB6"   // 内联文件
            || lbl == "\xE8\xBE\x93\xE5\x87\xBA\xE6\x96\x87\xE4\xBB\xB6"   // 输出文件
            || lowLbl == "file" || lowLbl == "inline file" || lowLbl == "inline_file" || lowLbl == "output file") {
            argOut = StripMarkdownBoldAndCode(title.substr(cpos + clen));
            kindOut = MdSpecialSectionKind::InlineFile;
            return !argOut.empty();
        }
    }

    if (title == "\xE7\xBB\x93\xE8\xAE\xBA"             // 结论
        || title == "\xE7\xAD\x94\xE5\xA4\x8D"          // 答复
        || title == "\xE5\xAE\x8C\xE6\x88\x90"          // 完成
        || title == "\xE5\x9B\x9E\xE5\xA4\x8D"          // 回复
        || low == "summary" || low == "answer" || low == "done" || low == "final") {
        kindOut = MdSpecialSectionKind::Final;
        return true;
    }
    if (title == "\xE5\xBE\x85\xE7\xA1\xAE\xE8\xAE\xA4"        // 待确认
        || title == "\xE9\x97\xAE\xE9\xA2\x98"                 // 问题
        || title == "\xE9\x9C\x80\xE8\xA6\x81\xE7\xA1\xAE\xE8\xAE\xA4"  // 需要确认
        || low == "question" || low == "ask") {
        kindOut = MdSpecialSectionKind::Question;
        return true;
    }
    if (title == "\xE9\x94\x99\xE8\xAF\xAF"             // 错误
        || title == "\xE5\xBC\x82\xE5\xB8\xB8"          // 异常
        || low == "error") {
        kindOut = MdSpecialSectionKind::Error;
        return true;
    }
    if (title == "\xE9\x99\x84\xE5\xB8\xA6\xE4\xBA\xA7\xE7\x89\xA9"  // 附带产物
        || title == "\xE4\xBA\xA7\xE7\x89\xA9"                       // 产物
        || title == "\xE9\x99\x84\xE4\xBB\xB6"                       // 附件
        || low == "artifacts" || low == "artifact") {
        kindOut = MdSpecialSectionKind::Artifacts;
        return true;
    }
    return false;
}

bool IsValidParamKeyName(const std::string& k) {
    if (k.empty() || k.size() > 128) return false;
    for (unsigned char c : k) {
        if (!(std::isalnum(c) || c == '_' || c == '-' || c == '.')) return false;
    }
    return true;
}

bool TryParseMdParamSubheading(const std::string& line, std::string& keyOut) {
    keyOut.clear();
    std::string s = Trim(line);
    if (s.empty()) return false;
    // Form A: `#### paramName` or `##### paramName`
    int hashes = 0;
    while (hashes < static_cast<int>(s.size()) && s[hashes] == '#') ++hashes;
    if (hashes >= 4 && hashes <= 6 && hashes < static_cast<int>(s.size()) && s[hashes] == ' ') {
        std::string rest = Trim(s.substr(hashes));
        // Strip optional trailing colon
        if (!rest.empty() && rest.back() == ':') rest = Trim(rest.substr(0, rest.size() - 1));
        else if (rest.size() >= 3 && rest.compare(rest.size() - 3, 3, "\xEF\xBC\x9A") == 0) {
            rest = Trim(rest.substr(0, rest.size() - 3));
        }
        rest = StripMarkdownBoldAndCode(rest);
        if (IsValidParamKeyName(rest)) {
            keyOut = rest;
            return true;
        }
        return false;
    }
    // Form B: `**paramName**:` or `**paramName**：` (standalone bold param label right before a code block)
    if (s.rfind("**", 0) == 0) {
        size_t closeBold = s.find("**", 2);
        if (closeBold != std::string::npos) {
            std::string inner = StripMarkdownBoldAndCode(s.substr(2, closeBold - 2));
            std::string tail = Trim(s.substr(closeBold + 2));
            if ((tail.empty() || tail == ":" || tail == "\xEF\xBC\x9A") && IsValidParamKeyName(inner)) {
                keyOut = inner;
                return true;
            }
        }
    }
    return false;
}

bool TryParseMdBulletParam(const std::string& line,
                           const std::set<std::string>& knownParamKeys,
                           bool allowBareLine,
                           std::string& keyOut,
                           std::string& valOut,
                           bool& recoveredWithoutBulletOut) {
    keyOut.clear();
    valOut.clear();
    recoveredWithoutBulletOut = false;

    std::string s = Trim(line);
    if (s.empty()) return false;
    bool hasBullet = false;
    if (s.size() >= 2 && (s[0] == '-' || s[0] == '*') && s[1] == ' ') {
        // Guard against bold text `**foo**` being mistaken for `* ` bullet (s[1] == ' ' already prevents it)
        hasBullet = true;
        s = Trim(s.substr(2));
    } else if (!allowBareLine) {
        return false;
    }

    size_t cpos = 0, clen = 0;
    if (!FindColonSeparator(s, cpos, clen)) return false;
    std::string rawKey = Trim(s.substr(0, cpos));
    std::string rawVal = Trim(s.substr(cpos + clen));
    // Handle `**key:** val` ONLY when rawKey actually started with an unclosed `**`
    // (never strip `**` from values like `- pattern: **/*.cpp`!).
    const bool unclosedBoldKey = rawKey.rfind("**", 0) == 0 && rawKey.size() > 2
                                 && rawKey.compare(rawKey.size() - 2, 2, "**") != 0;
    if (unclosedBoldKey && rawVal.rfind("**", 0) == 0) rawVal = Trim(rawVal.substr(2));
    if (unclosedBoldKey) rawKey = Trim(rawKey.substr(2));
    std::string key = StripMarkdownBoldAndCode(rawKey);
    if (!IsValidParamKeyName(key)) return false;

    if (!hasBullet) {
        if (knownParamKeys.count(key) == 0 && key != "id" && key != "call_id") return false;
        recoveredWithoutBulletOut = true;
    }
    keyOut = key;
    valOut = rawVal;
    return true;
}

Json ConvertScalarBySchema(const std::string& rawVal,
                           bool fromCodeBlock,
                           const Json* propSchema,
                           std::vector<RepairDiff>& repairs) {
    std::string ptype = (propSchema && propSchema->isObject()) ? propSchema->getString("type", "") : "";
    if (ptype == "string") {
        if (fromCodeBlock) return Json(rawVal);
        std::string t = Trim(rawVal);
        if (t.size() >= 2 && t.front() == '`' && t.back() == '`' && t.substr(1, t.size() - 2).find('`') == std::string::npos) {
            return Json(t.substr(1, t.size() - 2));
        }
        // Unwrap a single valid JSON-quoted string literal (e.g. `""` or `"src/a.cpp"`),
        // while keeping unquoted shell commands like `"C:\Program Files\app.exe" --flag` intact.
        if (t.size() >= 2 && t.front() == '"' && t.back() == '"') {
            Json parsedStr;
            if (Json::Parse(t, parsedStr) && parsedStr.isString()) {
                repairs.push_back({"unquote_md_scalar_string", "Unquoted JSON-formatted inline Markdown string parameter"});
                return parsedStr;
            }
        }
        return Json(t);
    }
    std::string trimmed = StripOuterBackticks(Trim(rawVal));
    if (ptype == "integer") {
        if (!trimmed.empty()) {
            char* endPtr = nullptr;
            errno = 0;
            long long v = std::strtoll(trimmed.c_str(), &endPtr, 10);
            if (errno == 0 && endPtr == trimmed.c_str() + trimmed.size()) {
                return Json(static_cast<int64_t>(v));
            }
        }
        return Json(trimmed);  // Will be cleanly rejected by ValidateJsonAgainstSchema
    }
    if (ptype == "number") {
        if (!trimmed.empty()) {
            char* endPtr = nullptr;
            errno = 0;
            double v = std::strtod(trimmed.c_str(), &endPtr);
            if (errno == 0 && endPtr == trimmed.c_str() + trimmed.size() && std::isfinite(v)) {
                return Json(v);
            }
        }
        return Json(trimmed);
    }
    if (ptype == "boolean") {
        if (trimmed == "true") return Json(true);
        if (trimmed == "false") return Json(false);
        std::string low = ToLowerAscii(trimmed);
        if (low == "true" || low == "false") {
            repairs.push_back({"normalize_bool_case", "Normalized boolean literal casing in Markdown parameter"});
            return Json(low == "true");
        }
        return Json(trimmed);
    }
    if (ptype == "null") {
        if (ToLowerAscii(trimmed) == "null") return Json(nullptr);
        return Json(trimmed);
    }
    if (ptype == "array" || ptype == "object") {
        Json parsed;
        if (Json::Parse(trimmed, parsed)) return parsed;
        std::vector<RepairDiff> tmpRepairs;
        std::string rep = RepairJsonSyntaxDeterministic(trimmed, tmpRepairs);
        if (Json::Parse(rep, parsed)) {
            repairs.insert(repairs.end(), tmpRepairs.begin(), tmpRepairs.end());
            return parsed;
        }
        return Json(trimmed);
    }
    // Untyped / unknown schema property: preserve string (or parse explicit JSON object/array literal)
    if (fromCodeBlock) return Json(rawVal);
    if (!trimmed.empty() && (trimmed.front() == '{' || trimmed.front() == '[')) {
        Json parsed;
        if (Json::Parse(trimmed, parsed)) return parsed;
    }
    return Json(trimmed);
}

bool ParseMdArtifactBullet(const std::string& line, size_t idx, ArtifactDecl& out) {
    std::string s = Trim(line);
    if (s.size() < 2 || (s[0] != '-' && s[0] != '*') || s[1] != ' ') return false;
    s = Trim(s.substr(2));
    if (s.empty()) return false;

    out = ArtifactDecl{};
    out.id = "art_" + std::to_string(idx + 1);
    out.role = "output";

    // Optional pipe-separated metadata: `result.png | role=image | id=img1 | sha256=...`
    if (s.find('|') != std::string::npos) {
        std::vector<std::string> parts;
        size_t p = 0;
        while (p <= s.size()) {
            size_t bar = s.find('|', p);
            if (bar == std::string::npos) {
                parts.push_back(Trim(s.substr(p)));
                break;
            }
            parts.push_back(Trim(s.substr(p, bar - p)));
            p = bar + 1;
        }
        if (parts.empty() || parts[0].empty()) return false;
        out.path = StripMarkdownBoldAndCode(parts[0]);
        for (size_t k = 1; k < parts.size(); ++k) {
            auto eq = parts[k].find('=');
            if (eq == std::string::npos) eq = parts[k].find(':');
            if (eq == std::string::npos) continue;
            std::string mk = ToLowerAscii(Trim(parts[k].substr(0, eq)));
            std::string mv = StripMarkdownBoldAndCode(parts[k].substr(eq + 1));
            if (mk == "role" && !mv.empty()) out.role = mv;
            else if (mk == "id" && !mv.empty()) out.id = mv;
            else if (mk == "sha256" && !mv.empty()) out.sha256 = mv;
        }
        return !out.path.empty();
    }

    // Optional parenthesized role/metadata: `result.png (image)` or `result.png（image, sha256:...）`
    std::string meta;
    auto stripMeta = [&](const std::string& op, const std::string& cp) {
        size_t p1 = s.rfind(op);
        size_t p2 = (p1 != std::string::npos) ? s.rfind(cp) : std::string::npos;
        if (p1 != std::string::npos && p2 != std::string::npos && p2 > p1 && p2 + cp.size() == s.size()) {
            meta = Trim(s.substr(p1 + op.size(), p2 - (p1 + op.size())));
            s = Trim(s.substr(0, p1));
        }
    };
    stripMeta("(", ")");
    if (meta.empty()) stripMeta("\xEF\xBC\x88", "\xEF\xBC\x89");

    out.path = StripMarkdownBoldAndCode(s);
    if (!meta.empty()) {
        // Parse comma-separated tokens in meta (supports both ASCII `,` and fullwidth Chinese `，`).
        size_t p = 0;
        while (p <= meta.size()) {
            size_t commaAscii = meta.find(',', p);
            size_t commaZh = meta.find("\xEF\xBC\x8C", p);
            size_t comma = std::string::npos;
            size_t commaLen = 1;
            if (commaAscii != std::string::npos && (commaZh == std::string::npos || commaAscii < commaZh)) {
                comma = commaAscii;
                commaLen = 1;
            } else if (commaZh != std::string::npos) {
                comma = commaZh;
                commaLen = 3;
            }
            std::string tok = Trim(comma == std::string::npos ? meta.substr(p) : meta.substr(p, comma - p));
            if (!tok.empty()) {
                size_t cpos = 0, clen = 0;
                if (FindColonSeparator(tok, cpos, clen)) {
                    std::string mk = ToLowerAscii(Trim(tok.substr(0, cpos)));
                    std::string mv = StripMarkdownBoldAndCode(tok.substr(cpos + clen));
                    if (mk == "role" && !mv.empty()) out.role = mv;
                    else if (mk == "id" && !mv.empty()) out.id = mv;
                    else if (mk == "sha256" && !mv.empty()) out.sha256 = mv;
                } else {
                    auto eq = tok.find('=');
                    if (eq != std::string::npos) {
                        std::string mk = ToLowerAscii(Trim(tok.substr(0, eq)));
                        std::string mv = StripMarkdownBoldAndCode(tok.substr(eq + 1));
                        if (mk == "role" && !mv.empty()) out.role = mv;
                        else if (mk == "id" && !mv.empty()) out.id = mv;
                        else if (mk == "sha256" && !mv.empty()) out.sha256 = mv;
                    } else {
                        out.role = tok;
                    }
                }
            }
            if (comma == std::string::npos) break;
            p = comma + commaLen;
        }
    }
    return !out.path.empty();
}

std::string TrimBlankLines(const std::vector<std::string>& lines) {
    size_t b = 0;
    while (b < lines.size() && Trim(lines[b]).empty()) ++b;
    size_t e = lines.size();
    while (e > b && Trim(lines[e - 1]).empty()) --e;
    std::ostringstream oss;
    for (size_t i = b; i < e; ++i) {
        if (i > b) oss << "\n";
        oss << lines[i];
    }
    return oss.str();
}

ParseValidationResult TryParseMarkdownProtocolResponse(const std::string& cleaned,
                                                       const std::string& rawResponse,
                                                       const TurnExpectation& expected,
                                                       const std::vector<RepairDiff>& initialRepairs,
                                                       bool& handledOut) {
    handledOut = false;
    ParseValidationResult res;
    res.rawResponse = rawResponse;
    res.repairs = initialRepairs;

    auto fail = [&](const std::string& code, const std::string& msg) -> ParseValidationResult {
        handledOut = true;
        res.ok = false;
        res.errorCode = code;
        res.errorMessage = msg;
        if (res.validationErrors.empty()) res.validationErrors.push_back(msg);
        res.retryPrompt = BuildValidationRetryPrompt(expected, code, res.validationErrors);
        return res;
    };

    std::map<std::string, const HostToolDef*> toolMap;
    for (const auto& t : expected.tools) {
        toolMap[t.name] = &t;
        for (const auto& alias : t.aliases) {
            if (toolMap.find(alias) == toolMap.end()) toolMap[alias] = &t;
        }
    }

    const auto lines = SplitLinesNormalized(cleaned);

    // Pass 1: Fence-aware top-level structural scan (strictly outside code fences).
    bool inFence = false;
    FenceOpenInfo curFence;
    bool unclosedFence = false;
    bool hasTopLevelJsonControl = false;

    std::vector<std::string> structuredTags;
    std::vector<std::string> malformedTags;
    size_t strictStepCount = 0;
    size_t strictKnownToolStepCount = 0;
    size_t recoveredKnownToolStepCount = 0;
    size_t specialSectionCount = 0;
    bool pass1InStep = false;

    std::string curFenceBody;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string& line = lines[i];
        if (inFence) {
            if (IsFenceClose(line, curFence.ch, curFence.count, std::max<size_t>(3, curFence.indent + 1))) {
                std::string lang = ToLowerAscii(curFence.info);
                if (strictStepCount == 0 && specialSectionCount == 0
                    && (lang.empty() || lang == "json" || lang == "jsonc")) {
                    std::string trimmedBody = Trim(curFenceBody);
                    if (!trimmedBody.empty() && trimmedBody.front() == '{'
                        && IsControlEnvelopeJsonCandidate(trimmedBody)) {
                        hasTopLevelJsonControl = true;
                    }
                }
                inFence = false;
                curFenceBody.clear();
            } else {
                if (!curFenceBody.empty()) curFenceBody.push_back('\n');
                curFenceBody += line;
            }
            continue;
        }

        FenceOpenInfo fo;
        if (ParseFenceOpen(line, fo, 4)) {
            inFence = true;
            curFence = fo;
            curFenceBody.clear();
            continue;
        }

        // Never mistake bullet tool parameters like `- ref: refs/1/main` or `- tag: rel-2-rc1` inside a step for turn anchors!
        {
            std::string trimmedLine = Trim(line);
            const bool isBulletLine = trimmedLine.size() >= 2
                                      && (trimmedLine[0] == '-' || trimmedLine[0] == '*')
                                      && trimmedLine[1] == ' ';
            if (!(pass1InStep && isBulletLine)) {
                std::string tagVal;
                bool looksStruct = false;
                if (TryParseMdAnchorLine(line, tagVal, looksStruct)) {
                    if (looksStruct) structuredTags.push_back(tagVal);
                    else malformedTags.push_back(tagVal);
                    continue;
                }
            }
        }

        MdSpecialSectionKind sk = MdSpecialSectionKind::None;
        std::string sarg;
        if (TryParseMdSpecialSection(line, sk, sarg)) {
            ++specialSectionCount;
            pass1InStep = false;
            continue;
        }

        MdStepHeadingMatch sm;
        if (TryParseMdStepHeading(line, toolMap, false, sm)) {
            ++strictStepCount;
            if (toolMap.find(sm.toolName) != toolMap.end()) ++strictKnownToolStepCount;
            pass1InStep = true;
            continue;
        }
        if (TryParseMdStepHeading(line, toolMap, true, sm)) {
            if (toolMap.find(sm.toolName) != toolMap.end()) {
                ++recoveredKnownToolStepCount;
                pass1InStep = true;
            }
            continue;
        }
    }
    if (inFence) unclosedFence = true;

    if (strictStepCount == 0 && specialSectionCount == 0 && !hasTopLevelJsonControl) {
        // Also detect unfenced JSON control envelopes preceded by `Ref:` / `编号：` (e.g., browser HTML selection copy)
        if (!ExtractEmbeddedControlJsonObjects(cleaned).empty()) {
            hasTopLevelJsonControl = true;
        }
    }

    const bool hasStructuredAnchor = !structuredTags.empty();
    const bool hasActionSteps = (strictStepCount > 0 && (hasStructuredAnchor || strictKnownToolStepCount > 0))
                                || (hasStructuredAnchor && recoveredKnownToolStepCount > 0);
    const bool isMdProtocol =
        hasActionSteps
        || (hasStructuredAnchor && (specialSectionCount > 0 || !hasTopLevelJsonControl));

    if (!isMdProtocol) {
        return res;  // handledOut remains false -> hand off to JSON / natural language path
    }

    handledOut = true;

    if (unclosedFence) {
        return fail("INCOMPLETE_PROTOCOL_BLOCK",
                    "Unclosed code block inside Markdown response; refusing partial output.");
    }

    // Validate turn anchor tag strictly
    std::string chosenTag;
    if (structuredTags.size() > 1) {
        bool allSame = true;
        for (size_t i = 1; i < structuredTags.size(); ++i) {
            if (structuredTags[i] != structuredTags[0]) { allSame = false; break; }
        }
        if (!allSame) {
            return fail("CONFLICTING_BLOCKS",
                        "Found multiple conflicting turn reference lines in Markdown response; refusing execution.");
        }
        res.repairs.push_back({"dedup_identical_anchors", "Collapsed identical duplicate Markdown reference lines"});
        chosenTag = structuredTags[0];
    } else if (structuredTags.size() == 1) {
        chosenTag = structuredTags[0];
    } else if (!malformedTags.empty()) {
        res.validationErrors.push_back("malformed turn reference (expected '" + expected.sessionId + "/"
                                       + std::to_string(expected.turnNumber) + "/" + expected.requestNonce + "')");
        return fail("INVALID_TAG", "Malformed Markdown turn reference.");
    } else {
        res.validationErrors.push_back("missing turn reference line (expected '编号：" + expected.sessionId + "/"
                                       + std::to_string(expected.turnNumber) + "/" + expected.requestNonce
                                       + "' or 'Ref: ...')");
        return fail("INVALID_TAG", "Missing Markdown turn reference line.");
    }

    std::string sess, nonce;
    int turnNum = -1;
    if (!ParseMdTagValue(chosenTag, expected, sess, turnNum, nonce)) {
        res.validationErrors.push_back("malformed turn reference (expected session/turn/nonce)");
        return fail("INVALID_TAG", "Malformed Markdown turn reference.");
    }
    if (sess != expected.sessionId) {
        res.validationErrors.push_back("session mismatch: expected \"" + expected.sessionId + "\", got \"" + sess + "\"");
        return fail("SESSION_MISMATCH", "Session ID does not match active turn.");
    }
    if (turnNum != expected.turnNumber) {
        res.validationErrors.push_back("turn mismatch: expected " + std::to_string(expected.turnNumber));
        return fail("TURN_MISMATCH", "Turn number is stale or mismatched.");
    }
    if (nonce != expected.requestNonce) {
        res.validationErrors.push_back("nonce mismatch: expected \"" + expected.requestNonce + "\"");
        return fail("NONCE_MISMATCH", "Request nonce does not match active turn.");
    }

    // Pass 2: Structured deterministic extraction of steps, prose, artifacts, and inline files.
    struct RawMdStep {
        std::string explicitCallId;
        int stepNumber = 0;
        std::string toolName;
        std::map<std::string, Json> parsedParams;
        std::vector<std::string> duplicateKeys;
    };

    enum class CurBlock {
        Preamble,
        Step,
        FinalText,
        QuestionText,
        ErrorText,
        Artifacts,
        InlineFile
    };

    CurBlock curBlock = CurBlock::Preamble;
    std::vector<std::string> preambleLines;
    std::vector<std::string> finalLines;
    std::vector<std::string> questionLines;
    std::vector<std::string> errorLines;
    std::vector<RawMdStep> rawSteps;
    std::set<std::string> seenArtIds;
    std::set<std::string> seenInlinePaths;
    bool sawFinalSection = false;
    bool sawQuestionSection = false;
    bool sawErrorSection = false;
    std::string curInlineFilePath;
    bool curInlineFileCaptured = false;
    std::vector<std::string> stepSyntaxErrors;
    std::string lastBulletParamInStep;

    auto currentToolDef = [&]() -> const HostToolDef* {
        if (rawSteps.empty()) return nullptr;
        auto it = toolMap.find(rawSteps.back().toolName);
        return (it != toolMap.end()) ? it->second : nullptr;
    };

    auto currentKnownParams = [&]() -> std::set<std::string> {
        std::set<std::string> ks;
        const HostToolDef* td = currentToolDef();
        if (td) {
            if (const Json* props = td->parametersSchema.get("properties"); props && props->isObject()) {
                for (const auto& kv : props->asObject()) ks.insert(kv.first);
            }
        }
        return ks;
    };

    auto currentPropSchema = [&](const std::string& key) -> const Json* {
        const HostToolDef* td = currentToolDef();
        if (!td) return nullptr;
        if (const Json* props = td->parametersSchema.get("properties"); props && props->isObject()) {
            return props->get(key);
        }
        return nullptr;
    };

    auto setStepParam = [&](RawMdStep& st, const std::string& key, Json val) {
        if (st.parsedParams.count(key) > 0) {
            st.duplicateKeys.push_back(key);
            return;
        }
        st.parsedParams[key] = std::move(val);
    };

    auto consumeFencedBlockAt = [&](size_t& idx, std::string& contentOut, size_t maxIndent = 3) -> bool {
        FenceOpenInfo fo;
        if (idx >= lines.size() || !ParseFenceOpen(lines[idx], fo, maxIndent)) return false;
        ++idx;
        std::vector<std::string> bodyLines;
        while (idx < lines.size()) {
            if (IsFenceClose(lines[idx], fo.ch, fo.count, std::max<size_t>(3, fo.indent + 1))) {
                // CommonMark indented fence dedent: when a code fence under `- param:` is indented by `fo.indent` spaces,
                // strip that shared list indent ONLY if every non-empty line carries at least `fo.indent` leading spaces.
                bool canDedent = (fo.indent > 0 && !bodyLines.empty());
                if (canDedent) {
                    for (const auto& bl : bodyLines) {
                        if (bl.empty()) continue;
                        if (bl.size() < fo.indent) { canDedent = false; break; }
                        for (size_t k = 0; k < fo.indent; ++k) {
                            if (bl[k] != ' ') { canDedent = false; break; }
                        }
                        if (!canDedent) break;
                    }
                }
                std::ostringstream oss;
                for (size_t k = 0; k < bodyLines.size(); ++k) {
                    if (k > 0) oss << "\n";
                    if (canDedent && bodyLines[k].size() >= fo.indent) {
                        oss << bodyLines[k].substr(fo.indent);
                    } else {
                        oss << bodyLines[k];
                    }
                }
                contentOut = oss.str();
                return true;
            }
            bodyLines.push_back(lines[idx]);
            ++idx;
        }
        return false;  // Unclosed (already guarded by Pass 1, defensive fallback)
    };

    auto isIndentedBulletLine = [](const std::string& l) -> bool {
        size_t k = 0;
        while (k < l.size() && (l[k] == ' ' || l[k] == '\t')) ++k;
        return k >= 1 && k + 1 < l.size() && (l[k] == '-' || l[k] == '*') && l[k + 1] == ' ';
    };

    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string& line = lines[i];

        // Skip top-level turn anchor line ONLY outside Step blocks (never hijack `- ref:` / `- tag:` tool params
        // or prose lines like `Ref: origin/main` inside ### 结论).
        if (curBlock != CurBlock::Step) {
            std::string dummyVal;
            bool dummyStruct = false;
            if (TryParseMdAnchorLine(line, dummyVal, dummyStruct) && dummyStruct
                && (curBlock == CurBlock::Preamble || dummyVal == chosenTag)) {
                continue;
            }
        }

        // Check for special sections (`### 结论`, `### 待确认`, `### 错误`, `### 附带产物`, `### 生成文件：path`)
        {
            MdSpecialSectionKind sk = MdSpecialSectionKind::None;
            std::string sarg;
            if (TryParseMdSpecialSection(line, sk, sarg)) {
                if (curBlock == CurBlock::InlineFile && !curInlineFileCaptured && !curInlineFilePath.empty()) {
                    res.validationErrors.push_back("inline_file '" + curInlineFilePath + "': missing fenced code block");
                }
                if (sk == MdSpecialSectionKind::Final) {
                    curBlock = CurBlock::FinalText;
                    sawFinalSection = true;
                } else if (sk == MdSpecialSectionKind::Question) {
                    curBlock = CurBlock::QuestionText;
                    sawQuestionSection = true;
                } else if (sk == MdSpecialSectionKind::Error) {
                    curBlock = CurBlock::ErrorText;
                    sawErrorSection = true;
                } else if (sk == MdSpecialSectionKind::Artifacts) {
                    curBlock = CurBlock::Artifacts;
                } else if (sk == MdSpecialSectionKind::InlineFile) {
                    curBlock = CurBlock::InlineFile;
                    curInlineFilePath = sarg;
                    curInlineFileCaptured = false;
                }
                continue;
            }
        }

        // Check for step heading (`### 步骤 1：read`, or recovered `步骤 1：read`)
        {
            MdStepHeadingMatch sm;
            if (TryParseMdStepHeading(line, toolMap, true, sm)) {
                if (curBlock == CurBlock::InlineFile && !curInlineFileCaptured && !curInlineFilePath.empty()) {
                    res.validationErrors.push_back("inline_file '" + curInlineFilePath + "': missing fenced code block");
                }
                if (sm.recoveredWithoutHashes) {
                    res.repairs.push_back({"recover_md_step_heading",
                                           "Recovered Markdown step heading without ### prefix for '" + sm.toolName + "'"});
                }
                if (sm.strippedToolComment) {
                    res.repairs.push_back({"strip_step_tool_comment",
                                           "Stripped trailing comment after tool name '" + sm.toolName + "'"});
                }
                RawMdStep st;
                st.explicitCallId = sm.explicitCallId;
                st.stepNumber = sm.stepNumber;
                st.toolName = sm.toolName;
                rawSteps.push_back(std::move(st));
                curBlock = CurBlock::Step;
                lastBulletParamInStep.clear();
                continue;
            }
        }

        // Dispatch content line according to current block
        if (curBlock == CurBlock::Step && !rawSteps.empty()) {
            RawMdStep& st = rawSteps.back();
            std::string trimmed = Trim(line);
            if (trimmed.empty() || IsHorizontalRuleLine(trimmed)) continue;

            // Form 1: Parameter subheading (`#### content` or `**content**:`)
            std::string subKey;
            if (TryParseMdParamSubheading(line, subKey)) {
                lastBulletParamInStep.clear();
                const Json* propSchema = currentPropSchema(subKey);
                size_t look = i + 1;
                while (look < lines.size() && Trim(lines[look]).empty()) ++look;
                FenceOpenInfo fo;
                if (look < lines.size() && ParseFenceOpen(lines[look], fo, 4)) {
                    std::string body;
                    if (!consumeFencedBlockAt(look, body, 4)) {
                        return fail("INCOMPLETE_PROTOCOL_BLOCK",
                                    "Unclosed code block for parameter '" + subKey + "'; refusing partial output.");
                    }
                    i = look;
                    setStepParam(st, subKey, ConvertScalarBySchema(body, true, propSchema, res.repairs));
                } else if (look < lines.size() && propSchema && propSchema->getString("type") == "array"
                           && Trim(lines[look]).size() >= 2
                           && (Trim(lines[look])[0] == '-' || Trim(lines[look])[0] == '*')
                           && Trim(lines[look])[1] == ' ') {
                    Json arr = Json::MakeArray();
                    const Json* itemSchema = propSchema->get("items");
                    size_t j = look;
                    while (j < lines.size()) {
                        std::string tl = Trim(lines[j]);
                        if (tl.size() >= 2 && (tl[0] == '-' || tl[0] == '*') && tl[1] == ' ') {
                            arr.push(ConvertScalarBySchema(Trim(tl.substr(2)), false, itemSchema, res.repairs));
                            ++j;
                        } else {
                            break;
                        }
                    }
                    i = j - 1;
                    setStepParam(st, subKey, std::move(arr));
                } else {
                    // Fail-closed: `#### param` MUST be followed by a fenced code block (or bullet list for array schema)
                    // so multiline boundaries are 100% unambiguous and never silently truncated!
                    stepSyntaxErrors.push_back(
                        "step '" + st.toolName + "' parameter '" + subKey
                        + "' under #### must be wrapped in a fenced code block (```...```)");
                }
                continue;
            }

            // Form 2: Bullet param (`- filePath: calc.cpp`) or recovered bare `filePath: calc.cpp`
            std::string bKey, bVal;
            bool recBullet = false;
            const auto knownKeys = currentKnownParams();
            if (TryParseMdBulletParam(line, knownKeys, true, bKey, bVal, recBullet)) {
                if (recBullet) {
                    res.repairs.push_back({"recover_md_param_bullet",
                                           "Recovered Markdown parameter '" + bKey + "' without leading '- '"});
                }
                // Allow explicit `- id: c2_custom` ONLY when tool schema does not declare `id`
                if ((bKey == "id" || bKey == "call_id") && knownKeys.count(bKey) == 0) {
                    st.explicitCallId = StripMarkdownBoldAndCode(bVal);
                    continue;
                }
                const Json* propSchema = currentPropSchema(bKey);
                if (bVal.empty()) {
                    size_t look = i + 1;
                    while (look < lines.size() && Trim(lines[look]).empty()) ++look;
                    FenceOpenInfo fo;
                    if (look < lines.size() && ParseFenceOpen(lines[look], fo, 4)) {
                        std::string body;
                        if (!consumeFencedBlockAt(look, body, 4)) {
                            return fail("INCOMPLETE_PROTOCOL_BLOCK",
                                        "Unclosed code block for parameter '" + bKey + "'; refusing partial output.");
                        }
                        i = look;
                        setStepParam(st, bKey, ConvertScalarBySchema(body, true, propSchema, res.repairs));
                        continue;
                    }
                    // Indented bullet list for array parameter (supports 2-space, 4-space, tab, etc.)
                    if (look < lines.size() && isIndentedBulletLine(lines[look])) {
                        Json arr = Json::MakeArray();
                        const Json* itemSchema = (propSchema && propSchema->isObject()) ? propSchema->get("items") : nullptr;
                        size_t j = look;
                        while (j < lines.size() && isIndentedBulletLine(lines[j])) {
                            std::string tl = Trim(lines[j]);
                            arr.push(ConvertScalarBySchema(Trim(tl.substr(2)), false, itemSchema, res.repairs));
                            ++j;
                        }
                        i = j - 1;
                        setStepParam(st, bKey, std::move(arr));
                        continue;
                    }
                }
                setStepParam(st, bKey, ConvertScalarBySchema(bVal, false, propSchema, res.repairs));
                lastBulletParamInStep = bKey;
                continue;
            }

            // Fail-closed: NEVER silently drop unlabeled code blocks, broken parameter headings, or stray lines inside a step!
            FenceOpenInfo strayFo;
            if (ParseFenceOpen(line, strayFo, 4)) {
                std::string ignoredBody;
                consumeFencedBlockAt(i, ignoredBody, 4);
                stepSyntaxErrors.push_back(
                    "step '" + st.toolName + "' contains an unlabeled code block; add '#### <paramName>' directly above the code block");
                lastBulletParamInStep.clear();
                continue;
            }
            if (trimmed.rfind("####", 0) == 0) {
                stepSyntaxErrors.push_back(
                    "step '" + st.toolName + "' has invalid parameter heading '" + trimmed.substr(0, 60) + "'");
                lastBulletParamInStep.clear();
                continue;
            }
            if (!lastBulletParamInStep.empty()) {
                stepSyntaxErrors.push_back(
                    "step '" + st.toolName + "' param '" + lastBulletParamInStep
                    + "' has bare multiline line '" + trimmed.substr(0, 50)
                    + "'; rewrite '- " + lastBulletParamInStep + ": ...' as '#### " + lastBulletParamInStep
                    + "' followed by a fenced code block (```...```)");
            } else {
                stepSyntaxErrors.push_back(
                    "step '" + st.toolName + "' contains unparsed line '" + trimmed.substr(0, 60)
                    + "' (put notes before the reference line, and wrap multiline params in '#### <param>' + code fence)");
            }
            continue;
        }

        if (curBlock == CurBlock::Artifacts) {
            FenceOpenInfo fo;
            if (ParseFenceOpen(line, fo, 4)) {
                std::string ignoredBody;
                consumeFencedBlockAt(i, ignoredBody, 4);
                continue;
            }
            ArtifactDecl art;
            if (ParseMdArtifactBullet(line, res.envelope.artifacts.size(), art)) {
                if (!seenArtIds.insert(art.id).second) {
                    res.validationErrors.push_back("artifacts: duplicate id '" + art.id + "'");
                } else {
                    std::string normPath, pathReason;
                    if (!SecurityPolicy::ValidateArtifactRelativePath(art.path, normPath, pathReason)) {
                        res.validationErrors.push_back("artifacts.path ('" + art.path + "'): " + pathReason);
                    } else {
                        art.path = normPath;
                        res.envelope.artifacts.push_back(std::move(art));
                    }
                }
            }
            continue;
        }

        if (curBlock == CurBlock::InlineFile) {
            FenceOpenInfo fo;
            if (ParseFenceOpen(line, fo, 4)) {
                std::string body;
                if (!consumeFencedBlockAt(i, body, 4)) {
                    return fail("INCOMPLETE_PROTOCOL_BLOCK",
                                "Unclosed code block for inline file '" + curInlineFilePath + "'; refusing partial output.");
                }
                if (!curInlineFileCaptured) {
                    std::string normPath, pathReason;
                    if (!SecurityPolicy::ValidateArtifactRelativePath(curInlineFilePath, normPath, pathReason)) {
                        res.validationErrors.push_back("inline_files.path ('" + curInlineFilePath + "'): " + pathReason);
                    } else if (!seenInlinePaths.insert(normPath).second) {
                        res.validationErrors.push_back("inline_files.path ('" + normPath + "'): duplicate inline file path");
                    } else {
                        res.envelope.inlineFiles.push_back({normPath, body});
                    }
                    curInlineFileCaptured = true;
                }
            }
            continue;
        }

        // Preserve fenced blocks intact inside prose sections (Preamble / Final / Question / Error),
        // matching Pass 1's exact maxIndent = 4 and close indent = max(3, fo.indent + 1) rules!
        auto& targetVec = (curBlock == CurBlock::FinalText)      ? finalLines
                        : (curBlock == CurBlock::QuestionText)   ? questionLines
                        : (curBlock == CurBlock::ErrorText)      ? errorLines
                                                                 : preambleLines;
        FenceOpenInfo fo;
        if (ParseFenceOpen(line, fo, 4)) {
            targetVec.push_back(line);
            ++i;
            const size_t closeMaxIndent = std::max<size_t>(3, fo.indent + 1);
            while (i < lines.size()) {
                targetVec.push_back(lines[i]);
                if (IsFenceClose(lines[i], fo.ch, fo.count, closeMaxIndent)) break;
                ++i;
            }
            continue;
        }
        targetVec.push_back(line);
    }

    if (curBlock == CurBlock::InlineFile && !curInlineFileCaptured && !curInlineFilePath.empty()) {
        res.validationErrors.push_back("inline_file '" + curInlineFilePath + "': missing fenced code block");
    }

    if (!res.validationErrors.empty()) {
        return fail("INVALID_ARTIFACT_PATH", "Declared Markdown artifact/file paths failed validation.");
    }

    // Fail-closed: reject conflicting section combinations (e.g., action steps mixed with ### 结论 / ### 待确认 / ### 错误).
    int activeModes = (!rawSteps.empty() ? 1 : 0)
                      + (sawFinalSection ? 1 : 0)
                      + (sawQuestionSection ? 1 : 0)
                      + (sawErrorSection ? 1 : 0);
    if (activeModes > 1) {
        return fail("CONFLICTING_BLOCKS",
                    "Markdown response mixes conflicting action steps and/or terminal sections (结论/待确认/错误); refusing execution.");
    }

    if (!stepSyntaxErrors.empty()) {
        const size_t kMaxShown = 4;
        size_t shown = std::min(stepSyntaxErrors.size(), kMaxShown);
        for (size_t idx = 0; idx < shown; ++idx) {
            res.validationErrors.push_back(stepSyntaxErrors[idx]);
        }
        if (stepSyntaxErrors.size() > kMaxShown) {
            res.validationErrors.push_back("... (" + std::to_string(stepSyntaxErrors.size() - kMaxShown)
                                           + " more unparsed line(s) inside step; wrap ALL multiline/code params in '#### <param>' + code fence)");
        }
        return fail("INVALID_TOOL_ARGUMENTS", "Markdown step parameter syntax error; refusing ambiguous execution.");
    }

    // Populate envelope metadata
    res.envelope.protocol = "RPA/1";
    res.envelope.session = sess;
    res.envelope.turn = expected.turnNumber;
    res.envelope.requestNonce = nonce;
    res.envelope.toolManifestVersion = expected.toolManifestVersion;

    std::string preambleText = TrimBlankLines(preambleLines);
    std::string finalText = TrimBlankLines(finalLines);
    std::string questionText = TrimBlankLines(questionLines);
    std::string errorText = TrimBlankLines(errorLines);

    if (!rawSteps.empty()) {
        res.envelope.type = EnvelopeType::ToolCalls;
        res.envelope.message = preambleText;

        std::set<std::string> batchCallIds;
        for (size_t i = 0; i < rawSteps.size(); ++i) {
            const auto& st = rawSteps[i];
            std::string prefix = "steps[" + std::to_string(i + 1) + "]";
            std::string cid = st.explicitCallId;
            if (cid.empty()) {
                int num = (st.stepNumber >= 1) ? st.stepNumber : static_cast<int>(i + 1);
                cid = "c" + std::to_string(expected.turnNumber) + "_" + std::to_string(num);
            }
            if (!batchCallIds.insert(cid).second) {
                res.validationErrors.push_back(prefix + ".id: duplicate call id '" + cid + "' in same turn");
                continue;
            }
            if (expected.committedCallIds.count(cid) > 0) {
                res.validationErrors.push_back(prefix + ".id: call id '" + cid + "' already committed");
                continue;
            }
            auto tit = toolMap.find(st.toolName);
            if (tit == toolMap.end()) {
                res.validationErrors.push_back(prefix + ".name: unregistered tool '" + st.toolName + "'");
                continue;
            }
            const HostToolDef* toolDef = tit->second;
            if (!st.duplicateKeys.empty()) {
                for (const auto& dk : st.duplicateKeys) {
                    res.validationErrors.push_back(prefix + ".args." + dk + ": duplicate parameter key");
                }
                continue;
            }
            Json argsObj = Json::MakeObject();
            for (const auto& kv : st.parsedParams) {
                argsObj[kv.first] = kv.second;
            }
            std::vector<std::string> argErrors;
            ValidateJsonAgainstSchema(argsObj, toolDef->parametersSchema, prefix + ".args", argErrors);
            if (!argErrors.empty()) {
                res.validationErrors.insert(res.validationErrors.end(), argErrors.begin(), argErrors.end());
                continue;
            }

            ToolCallRequest req;
            req.id = cid;
            req.originalName = st.toolName;
            req.name = toolDef->name;
            req.arguments = argsObj;
            req.rawArgumentsJson = argsObj.dump();
            res.envelope.calls.push_back(std::move(req));
        }

        if (!res.validationErrors.empty()) {
            std::string code = "INVALID_TOOL_ARGUMENTS";
            for (const auto& e : res.validationErrors) {
                if (e.find("already committed") != std::string::npos) { code = "DUPLICATE_CALL_ID"; break; }
                if (e.find("unregistered tool") != std::string::npos) { code = "UNKNOWN_TOOL"; break; }
                if (e.find("missing required parameter") != std::string::npos) { code = "MISSING_REQUIRED_PARAM"; break; }
            }
            return fail(code, "Markdown action step validation failed.");
        }
        res.ok = true;
        return res;
    }

    if (sawErrorSection) {
        res.envelope.type = EnvelopeType::Error;
        res.envelope.message = !errorText.empty() ? errorText : preambleText;
        if (res.envelope.message.empty()) {
            res.validationErrors.push_back("error section cannot be empty");
            return fail("EMPTY_MESSAGE", "Error message cannot be empty.");
        }
        res.ok = true;
        return res;
    }

    if (sawQuestionSection) {
        res.envelope.type = EnvelopeType::Question;
        res.envelope.message = !questionText.empty() ? questionText : preambleText;
        if (res.envelope.message.empty()) {
            res.validationErrors.push_back("question section cannot be empty");
            return fail("EMPTY_MESSAGE", "Question message cannot be empty.");
        }
        res.ok = true;
        return res;
    }

    res.envelope.type = EnvelopeType::Final;
    if (sawFinalSection) {
        res.envelope.message = !finalText.empty() ? finalText : preambleText;
    } else {
        res.envelope.message = preambleText;
    }
    if (res.envelope.message.empty() && res.envelope.artifacts.empty() && res.envelope.inlineFiles.empty()) {
        res.validationErrors.push_back("final response requires text/message or artifacts");
        return fail("EMPTY_FINAL_MESSAGE", "Final response has neither text nor artifacts.");
    }
    res.ok = true;
    return res;
}

}  // namespace

std::string EnvelopeTypeToString(EnvelopeType t) {
    switch (t) {
        case EnvelopeType::ToolCalls: return "tool_calls";
        case EnvelopeType::Final: return "final";
        case EnvelopeType::Question: return "question";
        case EnvelopeType::Error: return "error";
    }
    return "final";
}

Json RpaEnvelope::toJson() const {
    Json j = Json::MakeObject();
    j["protocol"] = protocol;
    j["session"] = session;
    j["turn"] = turn;
    j["request_nonce"] = requestNonce;
    if (!toolManifestVersion.empty()) j["tool_manifest_version"] = toolManifestVersion;
    j["type"] = EnvelopeTypeToString(type);
    if (!message.empty()) j["message"] = message;
    if (!errorCode.empty()) j["error_code"] = errorCode;
    if (needFullSync) j["need_full_sync"] = true;
    if (naturalLanguageFallback) j["natural_language_fallback"] = true;

    Json callsArr = Json::MakeArray();
    for (const auto& c : calls) {
        Json cj = Json::MakeObject();
        cj["id"] = c.id;
        cj["name"] = c.name;
        cj["arguments"] = c.arguments;
        cj["raw_arguments"] = c.rawArgumentsJson;
        callsArr.push(std::move(cj));
    }
    j["calls"] = std::move(callsArr);

    Json artArr = Json::MakeArray();
    for (const auto& a : artifacts) {
        Json aj = Json::MakeObject();
        aj["id"] = a.id;
        aj["path"] = a.path;
        aj["role"] = a.role;
        if (!a.sha256.empty()) aj["sha256"] = a.sha256;
        artArr.push(std::move(aj));
    }
    j["artifacts"] = std::move(artArr);

    Json inlArr = Json::MakeArray();
    for (const auto& f : inlineFiles) {
        Json fj = Json::MakeObject();
        fj["path"] = f.path;
        fj["content"] = f.content;
        inlArr.push(std::move(fj));
    }
    j["inline_files"] = std::move(inlArr);
    return j;
}

Json ParseValidationResult::toJson() const {
    Json j = Json::MakeObject();
    j["ok"] = ok;
    j["error_code"] = errorCode;
    j["error_message"] = errorMessage;

    Json errs = Json::MakeArray();
    for (const auto& e : validationErrors) errs.push(e);
    j["validation_errors"] = std::move(errs);

    Json reps = Json::MakeArray();
    for (const auto& r : repairs) {
        Json rj = Json::MakeObject();
        rj["rule"] = r.rule;
        rj["detail"] = r.detail;
        reps.push(std::move(rj));
    }
    j["repairs"] = std::move(reps);
    if (!repairedJson.empty()) j["repaired_json"] = repairedJson;
    if (ok) j["envelope"] = envelope.toJson();
    if (!retryPrompt.empty()) j["retry_prompt"] = retryPrompt;
    return j;
}

std::string ComputeToolManifestVersion(const std::vector<HostToolDef>& tools) {
    Json arr = Json::MakeArray();
    for (const auto& t : tools) {
        Json tj = Json::MakeObject();
        tj["name"] = t.name;
        tj["parameters"] = t.parametersSchema;
        arr.push(std::move(tj));
    }
    return "tm_" + Sha256::Hex(arr.dump()).substr(0, 12);
}

std::string BuildValidationRetryPrompt(const TurnExpectation& expected,
                                       const std::string& /*errorCode*/,
                                       const std::vector<std::string>& errors) {
    const bool zh = (expected.language != "en");
    const bool mdMode = (expected.protocolFormat == ProtocolFormat::Markdown);
    std::string tag = expected.sessionId + "/" + std::to_string(expected.turnNumber) + "/" + expected.requestNonce;
    std::string sampleTool = expected.tools.empty() ? "read" : expected.tools[0].name;
    static const std::vector<std::string> kPreferred = {"read", "read_file", "glob", "ls", "pwsh", "bash", "grep"};
    for (const auto& pref : kPreferred) {
        bool found = false;
        for (const auto& t : expected.tools) {
            if (t.name == pref) { sampleTool = t.name; found = true; break; }
        }
        if (found) break;
    }
    std::ostringstream oss;
    if (mdMode) {
        if (zh) {
            oss << "上次回复的格式校验未通过，所有操作均未执行。请修正以下问题后重新列出要执行的步骤（保持本轮编号 `编号：" << tag << "` 一致）：\n";
            for (const auto& e : errors) {
                oss << "- " << e << "\n";
            }
            oss << "\n参考示例：\n"
                << "编号：" << tag << "\n\n"
                << "### 步骤 1：" << sampleTool << "\n"
                << "- filePath: README.md\n"
                << "#### content\n"
                << "```text\n"
                << "多行或代码内容必须这样写在代码块里（绝不直接写在 - 参数: 后面）\n"
                << "```\n\n"
                << "（若已完成任务无需本地操作，直接用自然语言回复结论即可。）\n";
        } else {
            oss << "The previous reply failed format validation and NONE of its actions were executed. Fix the issues below and re-list the intended steps using the exact reference line `Ref: " << tag << "`:\n";
            for (const auto& e : errors) {
                oss << "- " << e << "\n";
            }
            oss << "\nExample:\n"
                << "Ref: " << tag << "\n\n"
                << "### Step 1: " << sampleTool << "\n"
                << "- filePath: README.md\n"
                << "#### content\n"
                << "```text\n"
                << "Multiline or code values MUST use #### param + code fence (never bare lines after - param:)\n"
                << "```\n\n"
                << "(If no local actions are needed, just reply normally.)\n";
        }
        return oss.str();
    }

    if (zh) {
        oss << "上次输出的格式校验未通过，所有操作均未执行。请修正后完整重新输出要执行的操作，**仅输出一个合法的 ```json 代码块**（保持 tag 一致）：\n";
        for (const auto& e : errors) {
            oss << "- " << e << "\n";
        }
        oss << "\n调操作示例：\n```json\n"
            << "{\"tag\":\"" << tag << "\",\"calls\":[{\"id\":\"c" << expected.turnNumber << "_1\",\"name\":\"" << sampleTool << "\",\"args\":{}}]}\n"
            << "```\n已完成示例：\n```json\n"
            << "{\"tag\":\"" << tag << "\",\"done\":\"最终回复内容\"}\n"
            << "```\n";
    } else {
        oss << "The previous output failed format validation and NONE of its actions were executed. Fix the issues below, re-output the full action(s) you intend to run, and reply with **ONLY ONE valid ```json code block** (keep the exact tag):\n";
        for (const auto& e : errors) {
            oss << "- " << e << "\n";
        }
        oss << "\nAction call example:\n```json\n"
            << "{\"tag\":\"" << tag << "\",\"calls\":[{\"id\":\"c" << expected.turnNumber << "_1\",\"name\":\"" << sampleTool << "\",\"args\":{}}]}\n"
            << "```\nFinished example:\n```json\n"
            << "{\"tag\":\"" << tag << "\",\"done\":\"Your final answer\"}\n"
            << "```\n";
    }
    return oss.str();
}

ParseValidationResult ParseAndValidateRpaResponse(const std::string& rawResponse,
                                                  const TurnExpectation& expected) {
    ParseValidationResult res;
    res.rawResponse = rawResponse;

    auto fail = [&](const std::string& code, const std::string& msg) -> ParseValidationResult {
        res.ok = false;
        res.errorCode = code;
        res.errorMessage = msg;
        if (res.validationErrors.empty()) res.validationErrors.push_back(msg);
        res.retryPrompt = BuildValidationRetryPrompt(expected, code, res.validationErrors);
        return res;
    };

    std::string cleaned = StripBomAndZeroWidth(rawResponse, res.repairs);
    bool incompleteCopiedJson = false;
    cleaned = RestoreMarkdownCopiedJson(cleaned, res.repairs, incompleteCopiedJson);
    if (incompleteCopiedJson) {
        return fail("INCOMPLETE_PROTOCOL_BLOCK", "Unclosed Markdown-copied json block; refusing partial output.");
    }
    bool unclosedEscapedFence = false;
    cleaned = RestoreEscapedJsonFences(cleaned, res.repairs, unclosedEscapedFence);
    if (unclosedEscapedFence) {
        return fail("INCOMPLETE_PROTOCOL_BLOCK", "Unclosed escaped json code block; refusing partial output.");
    }
    std::string trimmed = Trim(cleaned);
    if (trimmed.empty()) {
        return fail("EMPTY_RESPONSE", "Response text is empty.");
    }

    // 1. Check legacy <<<RPA/1>>> fence first, then natural Markdown protocol (fence-aware),
    //    then standard ```json / raw JSON control envelopes, and finally safe natural-language fallback.
    bool unclosedLegacy = false;
    auto blocks = ExtractLegacyFencedBlocks(cleaned, unclosedLegacy);
    if (unclosedLegacy) {
        return fail("INCOMPLETE_PROTOCOL_BLOCK", "Unclosed protocol fence detected; refusing partial output.");
    }

    if (blocks.empty()) {
        bool mdHandled = false;
        ParseValidationResult mdRes = TryParseMarkdownProtocolResponse(cleaned, rawResponse, expected, res.repairs, mdHandled);
        if (mdHandled) {
            return mdRes;
        }
    }

    if (blocks.empty()) {
        bool unclosedMd = false;
        std::string unbalancedHint;
        blocks = ExtractMarkdownJsonBlocks(cleaned, unclosedMd, unbalancedHint);
        if (unclosedMd) {
            return fail("INCOMPLETE_PROTOCOL_BLOCK", "Unclosed json code block containing action call; refusing partial output.");
        }
        if (!unbalancedHint.empty()) {
            return fail("INVALID_JSON", unbalancedHint);
        }
    }

    if (blocks.empty()) {
        // Handle browser copy-paste where web chat renders `json\n\n{...}` without ``` fences
        // (often preceded by thinking text).
        blocks = ExtractEmbeddedControlJsonObjects(cleaned);
    }

    std::string jsonCandidate;
    if (blocks.size() > 1) {
        bool allSame = true;
        for (size_t i = 1; i < blocks.size(); ++i) {
            if (blocks[i] != blocks[0]) { allSame = false; break; }
        }
        if (!allSame) {
            return fail("CONFLICTING_BLOCKS", "Found multiple conflicting JSON action blocks; refusing execution.");
        }
        res.repairs.push_back({"dedup_identical_blocks", "Collapsed identical duplicate JSON blocks"});
        jsonCandidate = blocks[0];
    } else if (blocks.size() == 1) {
        jsonCandidate = blocks[0];
    } else {
        // Check if entire trimmed reply is a raw JSON object representing a control envelope.
        if (!trimmed.empty() && trimmed.front() == '{' && IsControlEnvelopeJsonCandidate(trimmed)) {
            jsonCandidate = trimmed;
        } else if (!LooksLikeBrokenControlAttempt(trimmed)) {
            // Plain natural language answer -> clean `final` completion!
            res.ok = true;
            res.envelope.protocol = "RPA/1";
            res.envelope.session = expected.sessionId;
            res.envelope.turn = expected.turnNumber;
            res.envelope.requestNonce = expected.requestNonce;
            res.envelope.toolManifestVersion = expected.toolManifestVersion;
            res.envelope.type = EnvelopeType::Final;
            res.envelope.message = trimmed;
            res.envelope.naturalLanguageFallback = true;
            return res;
        } else {
            return fail("INCOMPLETE_TOOL_CALL", "Response appears to contain an incomplete action JSON; refusing execution.");
        }
    }

    // 2. Strict JSON parse first, then non-semantic Level-1 deterministic syntax repair.
    Json root;
    std::string parseErr;
    if (!Json::Parse(jsonCandidate, root, &parseErr)) {
        std::string repaired = RepairJsonSyntaxDeterministic(jsonCandidate, res.repairs);
        std::string err2;
        if (!Json::Parse(repaired, root, &err2)) {
            res.repairedJson = repaired;
            return fail("INVALID_JSON", "JSON parse failed after deterministic repair: " + err2);
        }
        res.repairedJson = repaired;
    }

    if (!root.isObject()) {
        return fail("INVALID_ENVELOPE", "Payload must be a JSON object.");
    }

    // 3. Validate identity via compact `"tag":"session/turn/nonce"` OR explicit fields.
    std::string sess, nonce;
    int turnNum = -1;
    if (root.has("tag") && root.get("tag")->isString()) {
        if (!ParseCompactTag(root.getString("tag"), sess, turnNum, nonce)) {
            res.validationErrors.push_back("malformed tag (expected session/turn/nonce)");
            return fail("INVALID_TAG", "Malformed tag field.");
        }
    } else {
        if (root.has("protocol") && root.getString("protocol") != "RPA/1") {
            res.validationErrors.push_back("unsupported protocol version");
            return fail("INVALID_PROTOCOL", "Unsupported protocol version.");
        }
        sess = root.getString("session");
        turnNum = static_cast<int>(root.getInt("turn", -1));
        nonce = root.getString("request_nonce");
    }

    if (sess != expected.sessionId) {
        res.validationErrors.push_back("session mismatch: expected \"" + expected.sessionId + "\", got \"" + sess + "\"");
        return fail("SESSION_MISMATCH", "Session ID does not match active turn.");
    }
    if (turnNum != expected.turnNumber) {
        res.validationErrors.push_back("turn mismatch: expected " + std::to_string(expected.turnNumber));
        return fail("TURN_MISMATCH", "Turn number is stale or mismatched.");
    }
    if (nonce != expected.requestNonce) {
        res.validationErrors.push_back("nonce mismatch: expected \"" + expected.requestNonce + "\"");
        return fail("NONCE_MISMATCH", "Request nonce does not match active turn.");
    }

    // 4. Determine message type (compact: omitted `type` infers ToolCalls from `calls`, Final from `done`, Question from `ask`).
    std::string typeStr = root.getString("type");
    EnvelopeType envType = EnvelopeType::Final;
    if (typeStr.empty()) {
        if (root.has("calls") && root.get("calls")->isArray() && !root.get("calls")->asArray().empty()) {
            envType = EnvelopeType::ToolCalls;
        } else if (root.has("ask") && root.get("ask")->isString()) {
            envType = EnvelopeType::Question;
        } else if (root.has("done") && root.get("done")->isString()) {
            envType = EnvelopeType::Final;
        } else if (root.has("calls")) {
            envType = EnvelopeType::ToolCalls;
        } else if (root.has("error") || root.has("error_code")) {
            envType = EnvelopeType::Error;
        } else {
            envType = EnvelopeType::Final;
        }
    } else if (typeStr == "call" || typeStr == "tool_calls") {
        envType = EnvelopeType::ToolCalls;
    } else if (typeStr == "done" || typeStr == "final" || typeStr == "reply") {
        envType = EnvelopeType::Final;
    } else if (typeStr == "ask" || typeStr == "question") {
        envType = EnvelopeType::Question;
    } else if (typeStr == "err" || typeStr == "error") {
        envType = EnvelopeType::Error;
    } else {
        res.validationErrors.push_back("unknown type: \"" + typeStr + "\"");
        return fail("INVALID_TYPE", "Unknown message type.");
    }

    res.envelope.protocol = "RPA/1";
    res.envelope.session = sess;
    res.envelope.turn = expected.turnNumber;
    res.envelope.requestNonce = nonce;
    res.envelope.toolManifestVersion = root.getString("tool_manifest_version", expected.toolManifestVersion);
    res.envelope.type = envType;
    if (root.has("done") && root.get("done")->isString()) {
        res.envelope.message = root.getString("done");
    } else if (root.has("ask") && root.get("ask")->isString()) {
        res.envelope.message = root.getString("ask");
    } else if (root.has("error") && root.get("error")->isString()) {
        res.envelope.message = root.getString("error");
    } else if (root.has("text") && root.get("text")->isString()) {
        res.envelope.message = root.getString("text");
    } else {
        res.envelope.message = root.getString("message");
    }
    res.envelope.errorCode = root.getString("error_code");
    res.envelope.needFullSync = root.getBool("need_full_sync", false);

    // 5. Validate artifacts & inline_files paths strictly.
    if (const Json* arts = root.get("artifacts"); arts && !arts->isNull()) {
        if (!arts->isArray()) {
            res.validationErrors.push_back("artifacts must be an array");
            return fail("INVALID_ARTIFACTS", "Malformed artifacts field.");
        }
        std::set<std::string> seenArtIds;
        for (size_t i = 0; i < arts->asArray().size(); ++i) {
            const auto& item = arts->asArray()[i];
            if (!item.isObject()) {
                res.validationErrors.push_back("artifacts[" + std::to_string(i) + "] must be an object");
                continue;
            }
            ArtifactDecl a;
            a.id = item.getString("id", "art_" + std::to_string(i + 1));
            std::string rawPath = item.getString("path");
            a.role = item.getString("role", "output");
            a.sha256 = item.getString("sha256");
            if (!seenArtIds.insert(a.id).second) {
                res.validationErrors.push_back("artifacts[" + std::to_string(i) + "]: duplicate id");
                continue;
            }
            std::string normPath, pathReason;
            if (!SecurityPolicy::ValidateArtifactRelativePath(rawPath, normPath, pathReason)) {
                res.validationErrors.push_back("artifacts[" + std::to_string(i) + "].path: " + pathReason);
                continue;
            }
            a.path = normPath;
            res.envelope.artifacts.push_back(std::move(a));
        }
    }

    const Json* inls = root.has("files") ? root.get("files") : root.get("inline_files");
    if (inls && !inls->isNull()) {
        if (!inls->isArray()) {
            res.validationErrors.push_back("files/inline_files must be an array");
            return fail("INVALID_INLINE_FILES", "Malformed inline_files field.");
        }
        std::set<std::string> seenInlinePaths;
        for (size_t i = 0; i < inls->asArray().size(); ++i) {
            const auto& item = inls->asArray()[i];
            if (!item.isObject() || !item.has("path") || !item.has("content")
                || !item.get("path")->isString() || !item.get("content")->isString()) {
                res.validationErrors.push_back("inline_files[" + std::to_string(i) + "] must have string path and content");
                continue;
            }
            std::string normPath, pathReason;
            if (!SecurityPolicy::ValidateArtifactRelativePath(item.getString("path"), normPath, pathReason)) {
                res.validationErrors.push_back("inline_files[" + std::to_string(i) + "].path: " + pathReason);
                continue;
            }
            if (!seenInlinePaths.insert(normPath).second) {
                res.validationErrors.push_back("inline_files[" + std::to_string(i) + "].path: duplicate inline file path '" + normPath + "'");
                continue;
            }
            res.envelope.inlineFiles.push_back({normPath, item.getString("content")});
        }
    }

    if (!res.validationErrors.empty()) {
        return fail("INVALID_ARTIFACT_PATH", "Declared artifact paths failed security validation.");
    }

    // 6. Validate calls strictly against host tool schemas & committed Call IDs.
    if (envType == EnvelopeType::ToolCalls) {
        const Json* callsVal = root.get("calls");
        if (!callsVal || !callsVal->isArray() || callsVal->asArray().empty()) {
            res.validationErrors.push_back("calls must be a non-empty array");
            return fail("EMPTY_TOOL_CALLS", "No tool calls provided.");
        }

        std::map<std::string, const HostToolDef*> toolMap;
        for (const auto& t : expected.tools) {
            toolMap[t.name] = &t;
            for (const auto& alias : t.aliases) {
                if (toolMap.find(alias) == toolMap.end()) toolMap[alias] = &t;
            }
        }

        std::set<std::string> batchCallIds;
        for (size_t i = 0; i < callsVal->asArray().size(); ++i) {
            const auto& cj = callsVal->asArray()[i];
            std::string prefix = "calls[" + std::to_string(i) + "]";
            if (!cj.isObject()) {
                res.validationErrors.push_back(prefix + ": must be an object");
                continue;
            }
            std::string cid = cj.getString("id");
            if (cid.empty()) {
                cid = "c" + std::to_string(expected.turnNumber) + "_" + std::to_string(i + 1);
                res.repairs.push_back({"assign_call_id", "Assigned deterministic call id " + cid});
            }
            std::string cname = cj.getString("name");
            const Json* args = cj.has("args") ? cj.get("args") : cj.get("arguments");

            if (!batchCallIds.insert(cid).second) {
                res.validationErrors.push_back(prefix + ".id: duplicate call id '" + cid + "' in same turn");
                continue;
            }
            if (expected.committedCallIds.count(cid) > 0) {
                res.validationErrors.push_back(prefix + ".id: call id '" + cid + "' already committed");
                continue;
            }
            auto tit = toolMap.find(cname);
            if (tit == toolMap.end()) {
                res.validationErrors.push_back(prefix + ".name: unregistered tool '" + cname + "'");
                continue;
            }
            const HostToolDef* toolDef = tit->second;
            Json synthesizedArgs;
            if (!args) {
                // Deterministic Level-1 repair: if a compact model flattened schema-declared
                // tool parameters onto the call object itself (omitting the "args" wrapper),
                // hoist them ONLY when ALL extra keys beyond id/name exist in schema.properties.
                const Json* schemaProps = toolDef->parametersSchema.get("properties");
                if (schemaProps && schemaProps->isObject()) {
                    Json flat = Json::MakeObject();
                    bool allKnown = true;
                    size_t hoisted = 0;
                    for (const auto& kv : cj.asObject()) {
                        if (kv.first == "id" || kv.first == "name") continue;
                        if (schemaProps->has(kv.first)) {
                            flat[kv.first] = kv.second;
                            ++hoisted;
                        } else {
                            allKnown = false;
                            break;
                        }
                    }
                    if (allKnown && hoisted > 0) {
                        synthesizedArgs = std::move(flat);
                        args = &synthesizedArgs;
                        res.repairs.push_back(
                            {"wrap_flat_call_args",
                             "Wrapped flattened schema-declared parameters into args for " + prefix + " (" + toolDef->name + ")"});
                    }
                }
            }
            if (!args || !args->isObject()) {
                res.validationErrors.push_back(prefix + ".args: must be a JSON object");
                continue;
            }
            std::vector<std::string> argErrors;
            ValidateJsonAgainstSchema(*args, toolDef->parametersSchema, prefix + ".args", argErrors);
            if (!argErrors.empty()) {
                res.validationErrors.insert(res.validationErrors.end(), argErrors.begin(), argErrors.end());
                continue;
            }

            ToolCallRequest req;
            req.id = cid;
            req.originalName = cname;
            req.name = toolDef->name;
            req.arguments = *args;
            req.rawArgumentsJson = args->dump();
            res.envelope.calls.push_back(std::move(req));
        }

        if (!res.validationErrors.empty()) {
            std::string code = "INVALID_TOOL_ARGUMENTS";
            for (const auto& e : res.validationErrors) {
                if (e.find("already committed") != std::string::npos) { code = "DUPLICATE_CALL_ID"; break; }
                if (e.find("unregistered tool") != std::string::npos) { code = "UNKNOWN_TOOL"; break; }
                if (e.find("missing required parameter") != std::string::npos) { code = "MISSING_REQUIRED_PARAM"; break; }
            }
            return fail(code, "Action call validation failed.");
        }
    } else if (envType == EnvelopeType::Final) {
        if (res.envelope.message.empty() && res.envelope.artifacts.empty() && res.envelope.inlineFiles.empty()) {
            res.validationErrors.push_back("final response requires text/message or artifacts");
            return fail("EMPTY_FINAL_MESSAGE", "Final response has neither text nor artifacts.");
        }
    } else if (envType == EnvelopeType::Question || envType == EnvelopeType::Error) {
        if (res.envelope.message.empty()) {
            res.validationErrors.push_back("message/text field cannot be empty");
            return fail("EMPTY_MESSAGE", "Message field cannot be empty.");
        }
    }

    res.ok = true;
    return res;
}

}  // namespace rpa
