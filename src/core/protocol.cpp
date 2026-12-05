#include "core/protocol.h"

#include "core/security_policy.h"
#include "core/sha256.h"

#include <algorithm>
#include <cctype>
#include <cmath>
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

    auto replaceAll = [&](const std::string& from, const std::string& to, const char* rule, const char* desc) {
        size_t pos = 0;
        bool changed = false;
        while ((pos = cur.find(from, pos)) != std::string::npos) {
            cur.replace(pos, from.size(), to);
            pos += to.size();
            changed = true;
        }
        if (changed) repairs.push_back({rule, desc});
    };
    replaceAll("\xE2\x80\x9C", "\"", "normalize_smart_quotes", "Normalized left curly double quote");
    replaceAll("\xE2\x80\x9D", "\"", "normalize_smart_quotes", "Normalized right curly double quote");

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
            } else if (nx == '\'') {
                fixedStrs.push_back('\'');
                fixedBadEsc = true;
                ++i;
            } else {
                // e.g. Windows path "C:\Users\..." -> "C:\\Users\\..."
                fixedStrs += "\\\\";
                fixedStrs.push_back(nx);
                fixedBadEsc = true;
                ++i;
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

// Checks whether an unbalanced `{...` starting inside a ```json fence actually reached a real
// closing ``` fence OUTSIDE any JSON string literal (distinguishing dropped '}' syntax bugs from
// genuine mid-stream truncation). Returns true if a clean outside-string closing fence was found.
bool InspectClosedFenceBraceBalance(const std::string& text,
                                    size_t openBracePos,
                                    size_t& closeFencePosOut,
                                    int& missingBracesOut) {
    closeFencePosOut = std::string::npos;
    missingBracesOut = 0;
    if (openBracePos >= text.size() || text[openBracePos] != '{') return false;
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
        if (c == '`' && j + 2 < text.size() && text[j + 1] == '`' && text[j + 2] == '`') {
            closeFencePosOut = j;
            missingBracesOut = depth;
            return true;
        }
        if (c == '{') ++depth;
        else if (c == '}') --depth;
    }
    return false;
}

// Extracts standard ```json ... ``` (or ``` ... ```) blocks that look like control payloads.
// Uses JSON-string-aware brace balancing so nested ```python ... ``` inside a `"done"` or `"content"`
// string NEVER prematurely truncates the JSON object!
std::vector<std::string> ExtractMarkdownJsonBlocks(const std::string& text,
                                                   bool& hasUnclosedControlBlock,
                                                   std::string& unbalancedBraceHint) {
    std::vector<std::string> blocks;
    hasUnclosedControlBlock = false;
    unbalancedBraceHint.clear();
    size_t pos = 0;
    while (pos < text.size()) {
        size_t s = text.find("```", pos);
        if (s == std::string::npos) break;
        size_t nl = text.find('\n', s + 3);
        if (nl == std::string::npos) break;
        std::string lang = Trim(text.substr(s + 3, nl - (s + 3)));
        std::transform(lang.begin(), lang.end(), lang.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });

        // Skip leading whitespace after fence header
        size_t bodyStart = nl + 1;
        while (bodyStart < text.size() && std::isspace(static_cast<unsigned char>(text[bodyStart]))) ++bodyStart;

        if ((lang.empty() || lang == "json" || lang == "jsonc") && bodyStart < text.size() && text[bodyStart] == '{') {
            size_t objEnd = FindBalancedJsonObjectEnd(text, bodyStart);
            if (objEnd != std::string::npos) {
                std::string candidate = text.substr(bodyStart, objEnd - bodyStart + 1);
                size_t closeFence = text.find("```", objEnd + 1);
                if (closeFence == std::string::npos) {
                    if (IsControlEnvelopeJsonCandidate(candidate)) {
                        hasUnclosedControlBlock = true;
                    }
                    break;
                }
                if (IsControlEnvelopeJsonCandidate(candidate)) {
                    blocks.push_back(std::move(candidate));
                }
                pos = closeFence + 3;
                continue;
            }
            // Brace was unbalanced inside this ```json fence. Distinguish a closed fence with
            // missing '}' (common small-model mistake after long args.content) from genuine truncation!
            size_t closeFence = std::string::npos;
            int missingBraces = 0;
            if (InspectClosedFenceBraceBalance(text, bodyStart, closeFence, missingBraces)) {
                std::string closedBody = Trim(text.substr(bodyStart, closeFence - bodyStart));
                if (IsControlEnvelopeJsonCandidate(closedBody)) {
                    std::string probe;
                    int inserted = 0;
                    if (missingBraces > 0 && TryCloseMissingObjectBraceInArray(closedBody, probe, inserted)) {
                        blocks.push_back(std::move(closedBody));
                        pos = closeFence + 3;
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
                pos = closeFence + 3;
                continue;
            }
            std::string tail = text.substr(bodyStart);
            if (IsControlEnvelopeJsonCandidate(tail)) {
                hasUnclosedControlBlock = true;
            }
            break;
        }

        size_t e = text.find("```", nl + 1);
        if (e == std::string::npos) {
            std::string tail = text.substr(nl + 1);
            if ((lang.empty() || lang == "json" || lang == "jsonc") && IsControlEnvelopeJsonCandidate(tail)) {
                hasUnclosedControlBlock = true;
            }
            break;
        }
        std::string body = Trim(text.substr(nl + 1, e - (nl + 1)));
        if ((lang.empty() || lang == "json" || lang == "jsonc") && !body.empty() && body.front() == '{'
            && IsControlEnvelopeJsonCandidate(body)) {
            blocks.push_back(std::move(body));
        }
        pos = e + 3;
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
    for (unsigned char c : turnStr) {
        if (!std::isdigit(c)) return false;
    }
    turn = std::atoi(turnStr.c_str());
    return turn >= 1;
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
    std::string trimmed = Trim(cleaned);
    if (trimmed.empty()) {
        return fail("EMPTY_RESPONSE", "Response text is empty.");
    }

    // 1. Extract candidate JSON block: support standard ```json ... ``` blocks, raw JSON, or legacy <<<RPA/1>>>.
    bool unclosedLegacy = false;
    auto blocks = ExtractLegacyFencedBlocks(cleaned, unclosedLegacy);
    if (unclosedLegacy) {
        return fail("INCOMPLETE_PROTOCOL_BLOCK", "Unclosed protocol fence detected; refusing partial output.");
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
