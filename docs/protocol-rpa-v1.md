# RPA 通信协议规范（紧凑 JSON 默认协议 / 自然 Markdown 备选协议）

`RPA/1` 是 **RPA（反代一切）** 定义的宿主无关人工中继内部协议规范。为了兼顾最高跨模型解析稳定性与自然技术协作语感，发往网页端的提示词**绝不暴露** `RPA/1` 名称、反代/中继术语或怪异围栏，默认采用**紧凑 ```` ```json ```` 代码块协议（`json`）**，并正交提供**裸自然 Markdown 协作笔记协议（`md`）**作为可选备选，用户可在抽屉顶部 `[JSON | MD]`、配置页或外观设置页随时一键切换。

> **双协议解析兼容**：无论当前提示词使用 `json` 还是 `md`，本地 C++17 解析器始终确定性兼容 **紧凑 JSON 协议、Markdown 协议、历史 `<<<RPA/1>>>` 围栏以及纯自然语言完成回复**，且两者共享完全一致的安全校验与幂等防重放防线。

---

## 1. 默认协议：紧凑 JSON 代码块格式（`json`）

发往网页端默认要求仅输出单个标准 ```` ```json ```` 代码块，在各主流网页模型上解析稳定性最高：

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

- **已完成 / 提问**：`{"tag":"s_a7f3/5/r_9c21","done":"最终回复或问题"}`（亦允许直接自然语言兜底收口为 `final`）。
- **字段约定**：
  - `tag`：必填，格式 `"<session>/<turn>/<nonce>"`。
  - `type`：可选；省略时依 `calls` / `done` / `ask` 自动推断，亦支持显式 `"call"|"done"|"ask"|"err"`（及完整名 `"tool_calls"|"final"|"question"|"error"`）。
  - `calls[]`：每项含 `id`、`name`、`args`（兼容 `arguments`）。
  - `artifacts[]` 与 `files[]` / `inline_files[]`：同样严格隔离校验。

---

## 2. 备选协议：自然 Markdown 协作笔记格式（`md`）

### 2.1 请求本地执行操作（`tool_calls`）

如需避免长代码 JSON 字符串转义或偏好协作笔记风格，可随时切换为备选 `md` 协议。网页端 AI 可先写简短的自然说明，然后注明本轮三段防误贴编号（`编号：<session>/<turn>/<nonce>` 或英文 `Ref: ...`，亦支持简化连字符 `a7f3-2-9c21`），再用 `### 步骤 N：操作名`（或 `### Step N: <action>`）列出一个或多个互不依赖的步骤：

````markdown
我先修改 `calc.cpp` 中的加法逻辑，再运行单元测试核验。

编号：s_a7f3/2/r_9c21

### 步骤 1：edit
- filePath: calc.cpp
- line: 12
#### content
```cpp
int add(int a, int b) {
    return a + b;
}
```

### 步骤 2：run_tests
- filter: unit
````

- **防误贴强校验**：`编号` / `Ref` 严格校验 `session`、`turn`、`request_nonce` 三段信息；若出现多个冲突编号行、编号缺失或失配，一律拒绝执行并返回对应协议格式的纠错提示词（抽屉亦支持「更新为本轮编号并提交」一键修标）。
- **步骤与幂等 `call.id`**：`### 步骤 1：edit` 自动确定性映射为 `c<turn>_1`（如 `c2_1`）；也可在标题中显式指定 `### 步骤 c2_custom：edit` 或 `### 步骤 1（c2_a）：edit`。同批次重复或已提交的 `call.id` 均会被拦截。
- **参数写法（Schema 驱动确定性类型解析）**：
  - 单行标量参数：`- paramName: value`（兼容中文冒号 `：` 与行内反引号 `` `value` ``）。
  - 多行文本或代码参数：`#### paramName`（或 `- paramName:` 空值后换行）紧跟标准 Markdown 代码块。遵循 **CommonMark $N$ 反引号/波浪线嵌套规则**——若文件内容本身包含三反引号 ```` ``` ```` 或 `### 步骤` 标题，外层使用四反引号 ```` ```` ```` 即可 100% 原样保留、零转义开销。
  - 数组/对象参数：可直接在代码块中写 JSON，数组亦支持缩进列表项（`  - item1` / `  - item2`）。
  - 所有参数均严格按宿主工具的 JSON Schema 校验 `type`（`string` / `integer` / `number` / `boolean` / `array` / `object`）、`required`、`enum` 与 `minLength`，绝不猜测缺失必填参或静默吞掉类型错误。
- **嵌套 JSON 免疫**：当某步骤通过 `#### content` 写入 `.json` 文件（哪怕该文件内容里包含 `"tag"`/`"calls"`）时，由于外层已识别为 Markdown 协议步骤，解析器会将其严格当作文件参数内容，绝不误判为 JSON 控制包。
- **保守一级选区兜底**：推荐使用网页 AI 自带的「复制整条回复」按钮获取原始 Markdown；若用户用鼠标划选渲染后文本导致轻度丢失 `### ` 或 `- `，在携带有效编号且工具名/参数名精确匹配白名单的前提下，解析器提供保守确定性恢复并记录修复差异日志（仍过全套强校验）。

### 2.2 任务完成、提问、响应产物与内联文件

- **直接完成（推荐）**：任务完成或需向用户提问时，**直接用普通自然语言 / Markdown 回复即可**（无需任何协议包装），解析器在确认不含未闭合代码块、损坏控制块或缺失编号的合法工具步骤后安全收口为 `final`。
- **结构化结论 / 产物 / 内联文件**：如需显式区分 `question` / `error`，或声明待下载产物与隔离区生成文件，可在带上 `编号：...` 后追加标准小节：

````markdown
编号：s_a7f3/3/r_9c21

### 结论
已修复完成并生成对照截图与补丁文件。

### 附带产物
- result.png (image, id:img1)

### 生成文件：fixed_calc.cpp
```cpp
int add(int a, int b) { return a + b; }
```
````

- 支持小节标题：`### 结论` / `### 待确认` / `### 错误` / `### 附带产物` / `### 生成文件：<相对路径>`（英文对应 `### Summary` / `### Question` / `### Error` / `### Artifacts` / `### File: <path>`）。
- 路径安全规则与 JSON 完全一致：仅允许本轮隔离目录 `sessions/<session>/responses/turn-XXXX/artifacts/` 内相对路径，严禁绝对路径、`..` 穿越、Windows 保留设备名或符号链接；绝不自动覆写真实项目工作区。

---

## 3. 协议切换与配置层次

| 作用范围 | 配置入口 | 行为说明 |
|---|---|---|
| 全局默认 | 抽屉「外观」页 → 默认通信协议（`settings.protocol_format`） | 默认为 `json`，新建会话（当 Profile 设为 `inherit` 时）自动继承 |
| Profile 级覆写 | 抽屉「配置」页 → 协议格式（`inherit` / `json` / `md`） | 可为特定网页 AI 固定协议格式；内建 4 档默认 `inherit` |
| 会话级即时切换 | 抽屉「中继」页顶部 `[JSON \| MD]` 或 CLI `rpa format <json\|md>` | 立即切换当前会话协议，并**即时重生成**当前等待中轮次的提示词 |

---

## 4. 确定性容错与拒绝边界

1. **纯代码确定性执行（零小模型依赖）**：
   - 严禁使用 `eval` 或任何动态代码执行解析模型输出。
   - **MD 一级修复**：去除 UTF-8 BOM / 零宽字符、合并完全相同的重复编号行、去除工具名后附注说明、规范布尔大小写、对鼠标划选导致的轻度丢 `###`/`-` 做白名单保守恢复。
   - **JSON 一级修复**：去除 BOM / 零宽字符、`//` 注释、中文智能引号、尾逗号、字符串内未转义换行与 Windows 单反斜杠、数组对象漏闭合括号（`close_missing_object_brace_in_array`）与 Schema 声明的扁平参数归拢（`wrap_flat_call_args`）。
   - 所有修复均保留原文并写入 `repair_diff` 审计日志；修复后仍须 **100% 通过** `session/turn/nonce`、工具白名单、JSON Schema 与 `call.id` 幂等校验。
2. **严格拒绝策略（与 JSON 同级零静默截断保证）**：
   - 未闭合代码块（`INCOMPLETE_PROTOCOL_BLOCK`）、冲突编号或同条回复混写步骤与终止小节如 `### 步骤` + `### 结论`（`CONFLICTING_BLOCKS`）、编号缺失或失配（`INVALID_TAG` / `SESSION_MISMATCH` / `TURN_MISMATCH` / `NONCE_MISMATCH`）、未知工具（`UNKNOWN_TOOL`）、缺必填参（`MISSING_REQUIRED_PARAM`）、类型不符或步骤块内出现未标注代码块/裸续行/未加代码块围栏的 `#### 参数`（`INVALID_TOOL_ARGUMENTS`）、重复内联文件路径或非法穿越路径（`INVALID_ARTIFACT_PATH`）、以及已提交 `call.id` 重放（`DUPLICATE_CALL_ID`），一律拒绝执行并生成对应协议格式的中英双语纠错提示词（含具体 `#### 参数` 代码块示范）。
