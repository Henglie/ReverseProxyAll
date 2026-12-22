#pragma once

#include "core/json.h"

#include <string>
#include <vector>

namespace rpa {

enum class InputMode {
    PlainText,     // Mode A: Pure text only (with batching budget)
    LimitedFiles,  // Mode B: Up to n files (n-1 standalone + 1 aggregate slot)
    ZipStore       // Mode C: Single uncompressed Store ZIP archive
};

enum class ZipPromptPlacement {
    TextboxOnly,
    ZipOnly,
    Both
};

enum class ContextSyncMode {
    Delta,
    Full,
    Checkpoint
};

enum class ProtocolFormat {
    Json,
    Markdown
};

struct WebProfile {
    std::string id = "rpa-text";
    std::string displayName = "Custom Web AI";

    // Input capabilities (user-configured, never inferred from brand name)
    InputMode inputMode = InputMode::PlainText;
    int maxFiles = 5;
    int maxFileSizeMb = 20;
    int maxZipTotalMb = 50;
    int maxZipFiles = 200;
    int textBatchMaxChars = 60000;
    bool reserveAggregateSlot = true;
    bool supportsImages = false;
    bool supportsZip = false;
    ZipPromptPlacement zipPromptPlacement = ZipPromptPlacement::TextboxOnly;

    // Output capabilities
    bool downloadableFiles = true;
    bool outputImages = false;

    // Context behavior
    ContextSyncMode defaultContextMode = ContextSyncMode::Delta;
    bool allowCheckpoint = true;
    int contextWindowEstimate = 128000;
    int maxOutputTokens = 16384;

    // Repair mode ("pure" in v0.0.1/0.1.0)
    std::string repairMode = "pure";

    // Protocol wire format preference: "inherit" (use global default "json"), "json", or "md"
    std::string protocolFormat = "inherit";

    // Security defaults
    bool requireExportConfirmation = true;
    bool autoReadClipboard = false;

    Json toJson() const;
    static bool FromJson(const Json& j, WebProfile& out, std::string* err = nullptr);
    static WebProfile Default();
    static std::vector<WebProfile> DefaultPresets();
};

std::string InputModeToString(InputMode m);
InputMode InputModeFromString(const std::string& s, bool* ok = nullptr);
std::string ContextSyncModeToString(ContextSyncMode m);
ContextSyncMode ContextSyncModeFromString(const std::string& s, bool* ok = nullptr);
std::string ZipPromptPlacementToString(ZipPromptPlacement p);
ZipPromptPlacement ZipPromptPlacementFromString(const std::string& s, bool* ok = nullptr);
std::string ProtocolFormatToString(ProtocolFormat f);
ProtocolFormat ProtocolFormatFromString(const std::string& s, bool* ok = nullptr);
std::string NormalizeProfileProtocolFormat(const std::string& s, bool* ok = nullptr);

}  // namespace rpa
