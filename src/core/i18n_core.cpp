#include "core/i18n_core.h"

#include <unordered_map>

namespace rpa {

std::string CoreMessage(const std::string& key, const std::string& lang) {
    static const std::unordered_map<std::string, std::string> kZh = {
        {"err.session_mismatch", "Session ID 与当前待处理轮次不匹配，已拒绝执行。"},
        {"err.turn_mismatch", "Turn 轮次编号过期或不匹配，已拒绝执行。"},
        {"err.nonce_mismatch", "Request Nonce 不匹配（可能粘贴了错误窗口或旧轮次回复），已拒绝执行。"},
        {"err.conflicting_blocks", "检测到多个相互冲突的 RPA/1 协议块，已拒绝自动执行，请重新生成唯一回复。"},
        {"err.unknown_tool", "网页 AI 请求了未在当前宿主注册的工具，已拒绝执行。"},
        {"err.invalid_arguments", "工具调用参数不符合宿主 Schema 约束，已拒绝执行。"},
        {"err.missing_artifacts", "响应声明了附件文件，但响应目录中尚未找到对应文件，请先放入附件后重新扫描。"},
        {"err.duplicate_submission", "该轮次已提交或存在重复的 Call ID，已拦截重复执行。"},
        {"err.cancelled", "当前人工等待已由用户或宿主取消。"},
        {"err.sensitive_blocked", "检测到敏感文件或越界路径，未经明确授权禁止导出给网页 AI。"}
    };
    static const std::unordered_map<std::string, std::string> kEn = {
        {"err.session_mismatch", "Session ID does not match the active pending turn; execution rejected."},
        {"err.turn_mismatch", "Turn number is stale or mismatched; execution rejected."},
        {"err.nonce_mismatch", "Request nonce mismatch (possible wrong window or stale paste); execution rejected."},
        {"err.conflicting_blocks", "Multiple conflicting RPA/1 protocol blocks detected; rejected. Please regenerate a single block."},
        {"err.unknown_tool", "Web AI requested an unregistered tool; execution rejected."},
        {"err.invalid_arguments", "Tool call arguments failed host JSON Schema validation; execution rejected."},
        {"err.missing_artifacts", "Response declares artifacts not yet present in the turn artifacts directory."},
        {"err.duplicate_submission", "Duplicate turn submission or repeated Call ID blocked to prevent duplicate side effects."},
        {"err.cancelled", "Pending human relay turn was cancelled by user or host."},
        {"err.sensitive_blocked", "Sensitive file or out-of-workspace path blocked from external export."}
    };

    if (lang == "en") {
        auto it = kEn.find(key);
        if (it != kEn.end()) return it->second;
    }
    // Chinese is the authoritative fallback base per studio specification.
    auto it = kZh.find(key);
    if (it != kZh.end()) return it->second;
    return key;
}

}  // namespace rpa
