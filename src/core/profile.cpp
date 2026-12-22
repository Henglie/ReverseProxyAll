#include "core/profile.h"

#include <algorithm>

namespace rpa {

std::string InputModeToString(InputMode m) {
    switch (m) {
        case InputMode::PlainText: return "plain_text";
        case InputMode::LimitedFiles: return "limited_files";
        case InputMode::ZipStore: return "zip_store";
    }
    return "plain_text";
}

InputMode InputModeFromString(const std::string& s, bool* ok) {
    if (ok) *ok = true;
    if (s == "plain_text") return InputMode::PlainText;
    if (s == "limited_files") return InputMode::LimitedFiles;
    if (s == "zip_store") return InputMode::ZipStore;
    if (ok) *ok = false;
    return InputMode::PlainText;
}

std::string ContextSyncModeToString(ContextSyncMode m) {
    switch (m) {
        case ContextSyncMode::Delta: return "delta";
        case ContextSyncMode::Full: return "full";
        case ContextSyncMode::Checkpoint: return "checkpoint";
    }
    return "delta";
}

ContextSyncMode ContextSyncModeFromString(const std::string& s, bool* ok) {
    if (ok) *ok = true;
    if (s == "delta") return ContextSyncMode::Delta;
    if (s == "full") return ContextSyncMode::Full;
    if (s == "checkpoint") return ContextSyncMode::Checkpoint;
    if (ok) *ok = false;
    return ContextSyncMode::Delta;
}

std::string ZipPromptPlacementToString(ZipPromptPlacement p) {
    switch (p) {
        case ZipPromptPlacement::TextboxOnly: return "textbox_only";
        case ZipPromptPlacement::ZipOnly: return "zip_only";
        case ZipPromptPlacement::Both: return "both";
    }
    return "textbox_only";
}

ZipPromptPlacement ZipPromptPlacementFromString(const std::string& s, bool* ok) {
    if (ok) *ok = true;
    if (s == "textbox_only") return ZipPromptPlacement::TextboxOnly;
    if (s == "zip_only") return ZipPromptPlacement::ZipOnly;
    if (s == "both") return ZipPromptPlacement::Both;
    if (ok) *ok = false;
    return ZipPromptPlacement::TextboxOnly;
}

std::string ProtocolFormatToString(ProtocolFormat f) {
    switch (f) {
        case ProtocolFormat::Json: return "json";
        case ProtocolFormat::Markdown: return "md";
    }
    return "json";
}

ProtocolFormat ProtocolFormatFromString(const std::string& s, bool* ok) {
    if (ok) *ok = true;
    std::string low = s;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (low == "json") return ProtocolFormat::Json;
    if (low == "md" || low == "markdown") return ProtocolFormat::Markdown;
    if (ok) *ok = false;
    return ProtocolFormat::Json;
}

std::string NormalizeProfileProtocolFormat(const std::string& s, bool* ok) {
    if (ok) *ok = true;
    std::string low = s;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (low.empty() || low == "inherit" || low == "default" || low == "auto") return "inherit";
    if (low == "md" || low == "markdown") return "md";
    if (low == "json") return "json";
    if (ok) *ok = false;
    return "inherit";
}

Json WebProfile::toJson() const {
    Json root = Json::MakeObject();
    root["id"] = id;
    root["display_name"] = displayName;

    Json inp = Json::MakeObject();
    inp["mode"] = InputModeToString(inputMode);
    inp["max_files"] = maxFiles;
    inp["max_file_size_mb"] = maxFileSizeMb;
    inp["max_zip_total_mb"] = maxZipTotalMb;
    inp["max_zip_files"] = maxZipFiles;
    inp["text_batch_max_chars"] = textBatchMaxChars;
    inp["reserve_aggregate_slot"] = reserveAggregateSlot;
    inp["supports_images"] = supportsImages;
    inp["supports_zip"] = supportsZip;
    inp["zip_prompt_placement"] = ZipPromptPlacementToString(zipPromptPlacement);
    root["input"] = std::move(inp);

    Json outp = Json::MakeObject();
    outp["downloadable_files"] = downloadableFiles;
    outp["images"] = outputImages;
    root["output"] = std::move(outp);

    Json ctx = Json::MakeObject();
    ctx["default_mode"] = ContextSyncModeToString(defaultContextMode);
    ctx["allow_checkpoint"] = allowCheckpoint;
    ctx["context_window_estimate"] = contextWindowEstimate;
    ctx["max_output_tokens"] = maxOutputTokens;
    root["context"] = std::move(ctx);

    Json rep = Json::MakeObject();
    rep["mode"] = repairMode;
    root["repair"] = std::move(rep);

    Json proto = Json::MakeObject();
    proto["format"] = protocolFormat;
    root["protocol"] = std::move(proto);

    Json sec = Json::MakeObject();
    sec["require_export_confirmation"] = requireExportConfirmation;
    sec["auto_read_clipboard"] = autoReadClipboard;
    root["security"] = std::move(sec);

    return root;
}

bool WebProfile::FromJson(const Json& j, WebProfile& out, std::string* err) {
    if (!j.isObject()) {
        if (err) *err = "profile must be a JSON object";
        return false;
    }
    WebProfile p = WebProfile::Default();
    std::string id = j.getString("id");
    if (id.empty() || id.size() > 64) {
        if (err) *err = "profile id must be 1..64 characters";
        return false;
    }
    for (unsigned char c : id) {
        if (!(std::isalnum(c) || c == '-' || c == '_' || c == '.')) {
            if (err) *err = "profile id may only contain [a-zA-Z0-9._-]";
            return false;
        }
    }
    p.id = id;
    p.displayName = j.getString("display_name", id);
    if (p.displayName.empty()) p.displayName = id;

    if (const Json* inp = j.get("input"); inp && inp->isObject()) {
        if (inp->has("mode")) {
            bool ok = false;
            p.inputMode = InputModeFromString(inp->getString("mode"), &ok);
            if (!ok) {
                if (err) *err = "invalid input.mode (expected plain_text | limited_files | zip_store)";
                return false;
            }
        }
        p.maxFiles = static_cast<int>(std::clamp<int64_t>(inp->getInt("max_files", p.maxFiles), 1, 100));
        p.maxFileSizeMb = static_cast<int>(std::clamp<int64_t>(inp->getInt("max_file_size_mb", p.maxFileSizeMb), 1, 500));
        p.maxZipTotalMb = static_cast<int>(std::clamp<int64_t>(inp->getInt("max_zip_total_mb", p.maxZipTotalMb), 1, 500));
        p.maxZipFiles = static_cast<int>(std::clamp<int64_t>(inp->getInt("max_zip_files", p.maxZipFiles), 1, 500));
        p.textBatchMaxChars = static_cast<int>(std::clamp<int64_t>(inp->getInt("text_batch_max_chars", p.textBatchMaxChars), 4000, 1000000));
        p.reserveAggregateSlot = inp->getBool("reserve_aggregate_slot", p.reserveAggregateSlot);
        p.supportsImages = inp->getBool("supports_images", p.supportsImages);
        p.supportsZip = inp->getBool("supports_zip", p.supportsZip);
        if (inp->has("zip_prompt_placement")) {
            bool ok = false;
            p.zipPromptPlacement = ZipPromptPlacementFromString(inp->getString("zip_prompt_placement"), &ok);
            if (!ok) {
                if (err) *err = "invalid input.zip_prompt_placement";
                return false;
            }
        }
    } else if (j.has("input_mode")) {
        // Convenience compatibility for flat profile payloads from CLI/scripts
        bool ok = false;
        p.inputMode = InputModeFromString(j.getString("input_mode"), &ok);
        if (!ok) {
            if (err) *err = "invalid input_mode (expected plain_text | limited_files | zip_store)";
            return false;
        }
        p.maxFiles = static_cast<int>(std::clamp<int64_t>(j.getInt("max_files", p.maxFiles), 1, 100));
        p.supportsImages = j.getBool("supports_images", p.supportsImages);
        p.supportsZip = j.getBool("supports_zip", p.supportsZip);
    }
    if (p.inputMode == InputMode::ZipStore && !p.supportsZip) {
        p.supportsZip = true;
    }

    if (const Json* outp = j.get("output"); outp && outp->isObject()) {
        p.downloadableFiles = outp->getBool("downloadable_files", p.downloadableFiles);
        p.outputImages = outp->getBool("images", p.outputImages);
    }

    if (const Json* ctx = j.get("context"); ctx && ctx->isObject()) {
        if (ctx->has("default_mode")) {
            bool ok = false;
            p.defaultContextMode = ContextSyncModeFromString(ctx->getString("default_mode"), &ok);
            if (!ok) {
                if (err) *err = "invalid context.default_mode";
                return false;
            }
        }
        p.allowCheckpoint = ctx->getBool("allow_checkpoint", p.allowCheckpoint);
        const int64_t rawCtxWin = ctx->has("context_window_estimate")
                                      ? ctx->getInt("context_window_estimate", p.contextWindowEstimate)
                                      : ctx->getInt("context_window", p.contextWindowEstimate);
        p.contextWindowEstimate = static_cast<int>(std::clamp<int64_t>(rawCtxWin, 8000, 10000000));
        p.maxOutputTokens = static_cast<int>(
            std::clamp<int64_t>(ctx->getInt("max_output_tokens", p.maxOutputTokens), 1024, 1000000));
    } else {
        if (j.has("context_window_estimate") || j.has("context_window")) {
            const int64_t rawCtxWin = j.has("context_window_estimate")
                                          ? j.getInt("context_window_estimate", p.contextWindowEstimate)
                                          : j.getInt("context_window", p.contextWindowEstimate);
            p.contextWindowEstimate = static_cast<int>(std::clamp<int64_t>(rawCtxWin, 8000, 10000000));
        }
        if (j.has("max_output_tokens")) {
            p.maxOutputTokens = static_cast<int>(
                std::clamp<int64_t>(j.getInt("max_output_tokens", p.maxOutputTokens), 1024, 1000000));
        }
    }

    if (const Json* rep = j.get("repair"); rep && rep->isObject()) {
        p.repairMode = rep->getString("mode", p.id == "rpa-smart" ? "smart" : "pure");
    } else if (p.id == "rpa-smart") {
        p.repairMode = "smart";
    }

    if (const Json* proto = j.get("protocol"); proto && proto->isObject()) {
        if (proto->has("format")) {
            bool ok = false;
            p.protocolFormat = NormalizeProfileProtocolFormat(proto->getString("format"), &ok);
            if (!ok) {
                if (err) *err = "invalid protocol.format (expected inherit | md | json)";
                return false;
            }
        }
    } else if (j.has("protocol_format") && j.get("protocol_format")->isString()) {
        bool ok = false;
        p.protocolFormat = NormalizeProfileProtocolFormat(j.getString("protocol_format"), &ok);
        if (!ok) {
            if (err) *err = "invalid protocol_format (expected inherit | md | json)";
            return false;
        }
    }

    if (const Json* sec = j.get("security"); sec && sec->isObject()) {
        p.requireExportConfirmation = sec->getBool("require_export_confirmation", p.requireExportConfirmation);
        p.autoReadClipboard = sec->getBool("auto_read_clipboard", p.autoReadClipboard);
    }

    out = std::move(p);
    return true;
}

WebProfile WebProfile::Default() {
    WebProfile p;
    p.id = "rpa-text";
    p.displayName = "反代一切-仅文本";
    p.inputMode = InputMode::PlainText;
    p.supportsImages = false;
    p.supportsZip = false;
    return p;
}

std::vector<WebProfile> WebProfile::DefaultPresets() {
    std::vector<WebProfile> list;

    WebProfile plain = WebProfile::Default();
    plain.id = "rpa-text";
    plain.displayName = "反代一切-仅文本";
    plain.inputMode = InputMode::PlainText;
    plain.supportsImages = false;
    plain.supportsZip = false;
    list.push_back(plain);

    WebProfile limited = WebProfile::Default();
    limited.id = "rpa-files";
    limited.displayName = "反代一切-多文件";
    limited.inputMode = InputMode::LimitedFiles;
    limited.maxFiles = 5;
    limited.maxFileSizeMb = 20;
    limited.reserveAggregateSlot = true;
    limited.supportsImages = true;
    limited.supportsZip = false;
    list.push_back(limited);

    WebProfile zipProf = WebProfile::Default();
    zipProf.id = "rpa-zip";
    zipProf.displayName = "反代一切-ZIP打包";
    zipProf.inputMode = InputMode::ZipStore;
    zipProf.supportsImages = true;
    zipProf.supportsZip = true;
    zipProf.zipPromptPlacement = ZipPromptPlacement::TextboxOnly;
    list.push_back(zipProf);

    WebProfile smart = WebProfile::Default();
    smart.id = "rpa-smart";
    smart.displayName = "反代一切-智能路由";
    smart.inputMode = InputMode::PlainText;
    smart.supportsImages = false;
    smart.supportsZip = false;
    smart.repairMode = "smart";
    list.push_back(smart);

    return list;
}

}  // namespace rpa
