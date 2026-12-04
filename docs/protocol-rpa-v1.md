# RPA 通信协议规范（紧凑防封号格式 / RPA/1 兼容）

`RPA/1` 是 **Reverse Proxy All（反代一切）** 定义的宿主无关人工中继内部协议规范。为了降低网页端 AI 的格式负担并避免触发平台风控，发往网页端的提示词**绝不暴露** `RPA/1` 名称、反代/中继术语或自定义怪异围栏，而是采用自然协作措辞 + 标准 ```` ```json ```` 代码块；解析器同时向下兼容历史 `<<<RPA/1>>> ... <<<END_RPA/1>>>` 围栏。

## 1. 主输出格式（标准 Markdown JSON 代码块）

当网页端 AI 需要请求本地宿主执行一个或多个原生工具时，仅输出一个标准 ```` ```json ```` 代码块：

````markdown
```json
{
  "tag": "s_a7f3/5/r_9c21",
  "calls": [
    {
      "id": "c5_1",
      "name": "read",
      "args": {
        "filePath": "src/index.ts"
      }
    }
  ]
}
```
````

- **已完成任务或向用户提问**：推荐使用紧凑 `"done"` JSON 块（例如 `{"tag":"s_a7f3/5/r_9c21","done":"最终回复或问题"}`），确保网页端严格遵守结构化协议；同时后台解析器仍保留纯自然语言安全兜底（在确认不含未闭合或损坏的 JSON 动作块后收口为 `final`）。
- **首轮工作区提示**：首轮 Full Sync 会自动附带经安全策略过滤的顶层目录非敏感文件名列表，并将本轮真实可用操作名写入示例，避免网页端因缺少目录线索而反复索要路径。
- **紧凑字段约定**：
  - `tag`：必填，格式固定为 `"<session>/<turn>/<nonce>"`，一次性完成会话隔离、轮次防重放与防错窗口校验。
  - `type`：可选；省略时若含 `calls` 默认视为 `tool_calls`，否则视为 `final`；亦支持显式 `"call"|"done"|"ask"|"err"`（及完整名 `"tool_calls"|"final"|"question"|"error"`）。
  - `calls[]`：每项含 `id`（防重放与结果关联）、`name`（必须精确匹配本轮工具清单或显式别名）、`args`（兼容 `arguments`，必须通过该工具 JSON Schema 校验）。
  - `text`（兼容 `message`）：可选说明或最终回复正文。
- **拒绝策略**：若存在多个冲突的 JSON 动作块、未闭合的 ```` ```json ```` 块、损坏且无法确定性修复的 JSON、未知工具名、缺失必填参数或 `tag` 失配，解析器**必须拒绝执行**，保留原始回复并生成简洁自然的修正重试提示（同样零敏感词）。

## 2. 响应附件 (`artifacts`) 与内联文件 (`files` / `inline_files`)

```json
{
  "tag": "s_a7f3/5/r_9c21",
  "type": "done",
  "text": "已生成处理结果。",
  "artifacts": [
    { "id": "art_1", "path": "result.png", "role": "image" }
  ],
  "files": [
    { "path": "patch_result.ts", "content": "..." }
  ]
}
```

- `artifacts[].path` 与 `files[].path` 仅允许表示本轮隔离目录 `sessions/<session>/responses/turn-XXXX/artifacts/` 内的**相对路径**；严禁绝对路径、盘符前缀、`..` 穿越或符号链接。
- 若声明了 `artifacts` 但本地目录尚未发现对应文件，状态机进入 `WAITING_ARTIFACTS`，绝不把缺失产物冒充为成功完成。
- 所有 `files` / `inline_files` 仅写入本轮隔离目录，**绝不**自动覆写真实项目工作区。

## 3. 确定性容错边界

1. 默认纯代码确定性修复（零小模型）：自动去除 UTF-8 BOM、零宽字符、`//` 行注释、中文智能双引号、尾逗号；**始终保留原文并记录修复差异日志**。
2. 严禁使用 `eval` 或任何动态代码执行解析模型输出。
3. 任何修复后的结果仍须 100% 通过 `tag`（`session`/`turn`/`nonce`）、工具白名单、JSON Schema 与 Call ID 幂等校验。
