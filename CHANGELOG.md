# 更新日志 · RPA（反代一切）

本文件记录所有版本的变更内容；同一锁定版本内的所有开发、修复与收尾均合并在同一版本段下。

## [0.1.1] - 2026-12-22（当前锁定）

### 标准 DSH 插件包、正式图标与模型上下文设置
- **标准 DSH 插件包（`.tgz`）与正式品牌落地**：
  - 正式定名英文 **RPA**，全面接入官方倒挂奇趣树徽章图标（DSH 插件页 `icon.png`、抽屉顶栏、悬浮胶囊、关于卡片与 `assets/rpa-icon.png` / `assets/rpa.ico`）。
  - 完善 `adapters/dsh-rpa/package.json`（`icon`、`exports`、`dsh.bundle`、`platforms: ["win32"]`）与 `locale/{zh,en}.json`，新增白名单打包脚本 `adapters/dsh-rpa/scripts/pack-dsh-plugin.mjs`，直接产出标准 DSH 插件包 `dsh-rpa-0.1.1.tgz`（无 `.exe`、无外部依赖），支持在 DSH Desktop「插件 → 添加插件」一键安装并原生显示图标与简介。
- **模型上下文窗口与输出上限可配置**：
  - C++ 核心 `WebProfile` 新增 `max_output_tokens`（默认 `16384`，支持 `1024..1000000`），将 `context_window_estimate` 上限提升至 `10,000,000` tokens，并通过 `/api/v1/models` 与 DSH 适配器 `listModels()` / `resolveModel()` 实时透传 `context.contextWindow` 与 `context.maxOutputTokens`，防止 DSH 对长上下文网页模型过早触发自动压缩或超限。
  - 抽屉「配置」页开放所有内置与自定义模型的在线编辑（含 `32K / 64K / 128K / 200K / 1M / 2M` 上下文快捷按钮、最大输出上限、默认同步模式、协议格式、输入模式、分批字符预算与附件限制），并禁止删除内置 4 档预设 ID。
- **深度缺陷补充修复**：
  - 修复轮次经 `new-web-chat` / `context-mode` / `protocol-format` / `profile` 重建时未清空残留 `errorCode` / `errorMessage` / `retryPrompt` 导致界面误显旧报错。
  - 修复 `rpa-smart` 对网页富文本转义 JSON 围栏（`\`\`\`json`）未零毫秒直通的问题，并清理已完成轮次的 `turnIdToHostSession` 映射避免长会话内存累积。
  - 修复抽屉 `fixTurnTagFenceAware` 未覆盖转义围栏与无围栏 JSON 控制对象、新轮次自动展开时停留在非「中继」页签、`renderBody` 缓存键漏掉错误码/产物状态/配置变化以及异步点击未捕获异常等问题；安装脚本自动清理旧版残留 `.d.ts` 与过期 `.old-*` 备份。

### 全仓稳定性、安全与双协议 Bug 修复
- **网页复制与宿主窗口布局修复**：
  - 补齐整段富文本复制序列化兼容：同时还原行尾反斜杠硬换行、行首 `&#x20;` / `&#32;` 空格、ASCII 标点 Markdown 转义和额外一层 JSON 引号转义；仅在明确的转义 JSON 围栏与硬换行特征下解码一层，正文实体与合法 JSON 保真。完整真实回复经 N-API 隔离校验，全部工具参数逐字比对通过。
  - 修复无代码框回复内非法反引号转义被固化为正文反斜杠；支持还原成对的 Markdown 转义 JSON 围栏，保留合法 JSON 反斜杠、Windows 路径与正则内容，未闭合/冲突/过期回复仍拒绝执行。
  - 抽屉和遮罩顶部统一预留至少 `48px`（兼容标题栏与安全区环境变量），顶部按钮避开宿主关闭/最大化/最小化区域；补齐小窗口内部滚动。
- **默认协议回切为紧凑 JSON（`json`），自然 Markdown（`md`）保留为备选**：
  - 将全局默认协议、SQLite `sessions`/`turns` 列默认值、C++ 核心默认值、CLI 与抽屉 UI 统一切回结构更稳定的紧凑 ```` ```json ```` 协议；抽屉顶部 `[JSON | MD]` 即时切换、配置页 Profile 级覆写、外观页默认协议与 C++ 双协议兼容解析完整保留，随时可按需启用自然 Markdown 协议。
- **自然 Markdown / JSON 协议与核心状态机修复**：
  - 修复 MD 参数无条件剥离 `**` 导致 `glob` 参数 `**/*.cpp` 损坏的问题（仅在键存在未闭合 `**` 时剥离）；同步 Pass 1 与 Pass 2 围栏缩进规则（`maxIndent=4`）并保护 `### 附带产物` / `### 生成文件：` 内围栏，杜绝示例围栏内 `### 步骤` 误执行。
  - 修复 `- ref:` / `- tag:` 工具参数被误判为轮次编号、普通正文标题 `### Step 1: read the README file` 与无锚点 `### File:` 误拦截、4 空格缩进数组项误拆参、中文逗号 `，` 产物元数据漏读、以及 JSON 修复误改字符串内中文引号 `“...”`、漏读 `"error"` 字段、漏检重复 `inline_files`、`1e-400` 浮点下溢拒收、`asInt` / `WebProfile` 大整数越界与 `std::atoi` 溢出。
  - 推迟 `session.sentMessageCount` 与 `session_file_hashes` 至轮次真正提交（`READY`）后落库，彻底修复 Delta 轮次实时 `[JSON | MD]` 切换重复历史/漏传文件、切换新对话冗余 Full Sync 与取消轮次文件哈希未回滚问题；`committed_calls` 与轮次提交合并为单一 SQLite 事务防部分中毒；Mode A 多批导出持久化溢出批次 `batch_N_of_M.txt` 不再丢批；修复 `rescanTurnArtifacts` 误清空已提交产物元数据。
  - 修复 8 KB 边界截断多字节 UTF-8 导致 >8 KB 中文文件误判为二进制并绕过密钥扫描；修复 JSON 审计日志脱敏失效与截断 PEM 私钥漏脱敏；补齐工作区外导出对 `.git`/`.rpa`/隐藏目录的拦截、ZIP 条目尾部空格/点与 `nul .txt` 保留设备名防线、同名外部文件打包防碰撞与 `inline_files`+`artifacts` 重叠路径的 SHA-256/ZIP 强检；非抛异常目录遍历避免不可读目录崩溃。
- **N-API、路由、CLI、Windows 平台与构建元数据修复**：
  - 修复 `rpa_core.node` 重复加载（如路径大小写差异）触发 `napi_add_env_cleanup_hook` 导致 Node/Electron 进程中止（SIGABRT）；修复 `AddonInstance::router` 并发释放 UAF、`EnsureNapiResolved` 并发初始化竞态、跨 `extern "C"` 异常捕获、`pollTurnAsync` 句柄泄漏与 `waitMs` 整数回绕。
  - 修复 `DirectoryWatcher` 取消异步 I/O 未等待 `GetOverlappedResult` 导致的栈/堆内存风险、并发 `watch/stop` 句柄竞争、`transferred==0` 溢出丢事件及 ZIP 300ms 死循环；修复 `LoopbackHttpServer::stop()` 脱离线程 UAF、静态路由 `///host/share` SMB/UNC SSRF、分块 `send()` 与 `SO_SNDTIMEO`/`SO_EXCLUSIVEADDRUSE`、`Content-Length`/`Transfer-Encoding` 严格校验、`422` 状态短语与 `SendLocalHttpRequest` 截断误报 200。
  - 修复 `SendToRecycleBin` 相对路径静默硬删问题（强制规范化绝对路径并优先 `IFileOperation` + `FOFX_RECYCLEONDELETE` fail-closed）；修复 `ReadClipboardUtf8` `GlobalSize` 越界读、`WriteRuntimeEndpoint` 错误码覆盖与 `OpenFolderInExplorer` COM 初始化；CLI 改用 `wmain` 彻底修复中文/Unicode 路径乱码，并修复 `rpa paste` 选项解析、`--stdin` 二进制模式、`CTRL_CLOSE_EVENT` 清理与 `ResolveActiveTurnId` 优先等待轮次；`ApiRouter` 改为先切段再 URL 解码并补齐各路由字段与状态码校验。
  - 拆分 `version_cli.rc`（`VFT_APP` / `rpa.exe`）与 `version_node.rc`（`VFT_DLL` / `rpa_core.node`）PE 资源，版本号统一升级至 `0.1.1` 并由 `build.mjs` 强校验 `CMakeLists.txt` 与 `package.json` 一致。
- **DSH 插件、`rpa-smart`、M3 抽屉 UI 与安装/卸载脚本修复**：
  - 修复 `extractFirstJsonBlock` 遇内嵌 ```` ``` ```` 截断、`hasExplicitProtocolEnvelope` 误匹配代码块内 `"tag":"v1.2.3"`、Path A 误将 `WAITING_ARTIFACTS` 或可修复校验错降级为 `final`、并行工具部分报错清零连续错误计数并绕过 `PLAN_VERIFIED`、`escalateToWebBrain` 无法中断译文、`markDispatched` 在 `yield finish` 后执行及 `AbortSignal` 竞态、`maxTokens` 超 DeepSeek 8192 上限、OpenAI HTTP 200 错误体误报 `OK · pong` 与数组 `content` 丢失、`listAvailableDshModels` 轮询风暴（新增 30s TTL 并发缓存）、`translate.ts` 多块 `<system-reminder>` 误删与 `developer` 角色透传，以及 `/dsh-rpa/rpc` 拦截 `/%70oll` 编码绕过与 `null` 请求体。
  - 抽屉 UI：`fix-tag-submit` 升级为围栏感知（保护代码块内 `"tag"`/`ref:`，补齐 `SESSION_MISMATCH` 与无 tag JSON 注入）；新增 `smartDraft`/`profileDraft` 表单草稿保护（点测试连通性/切源/轮询失焦不再清空输入）；`WAITING_ARTIFACTS` 不再误弹红框校验失败；补齐 `refreshSeq` 防乱序覆盖、色盘拖动保活、异步页签渲染防抢焦与失败 Toast 提示。
  - 安装/卸载脚本共用行缩进感知的 `cordis-patch-util.mjs`（保留标记内 `agent-default-model` 与合并 `- insert:` 同级插件），卸载在 Windows 占用 `rpa_core.node` 时平滑降级提示不再崩溃；移除 `build.mjs` 错误复制的原始 `.ts` `.d.ts` 文件。

### 自动化测试与验证（v0.1.1）
- C++ 自动化单元测试、安全防线、对抗性二义性与 v0.1.1 全仓回归套件（`rpa_tests.exe` **12/12 通过**，26/26 目标零警告）。
- 系统 Node v26 与 `DSH Desktop.exe` Node v24 双运行时插件测试 **3/3 全部通过**（含 `rpa_core.node` 大小写路径重复加载防崩溃实测、/%70oll 拦截、围栏 JSON/MD 识别、OpenAI 200 错误体拦截与 YAML 补丁保活）。
- Playwright 无头 Edge 验证抽屉 `v0.1.1` 显示、默认 JSON 提示词、`[JSON | MD]` 实时切换、外观页默认 JSON 按钮激活、Smart 表单测试连通性草稿保留与围栏感知 MD 一键修标（0 控制台/页面/HTTP 报错）。

---

## [0.0.1] - 内测开发基线

### 核心架构与功能
- **C++17 跨平台核心库 (`rpa_core`) 与进程内 Node-API 模块 (`rpa_core.node`)**：
  - 将完整 C++17 核心与 SQLite 3.53.4 WAL 编译为单个进程内 N-API v8 原生模块（`rpa_core.node`，~2.2 MB），运行时动态解析宿主 `napi_*` 符号，同时兼容 `DSH Desktop.exe`（Node v24）与系统 `node.exe`（v26+），进程内增量内存仅约 **+3.7 MB**，零额外进程与端口。
  - `pollTurnAsync` 运行于 libuv 工作线程，支持超长人工等待零虚假 Token，并可在 `AbortSignal` 触发时毫秒级唤醒取消。
- **四档内置模型配置与智能路由模式 (`rpa-smart`)**：
  - 内置 `rpa-text`（**反代一切-仅文本**）、`rpa-files`（**反代一切-多文件**）、`rpa-zip`（**反代一切-ZIP打包**）与 `rpa-smart`（**反代一切-智能路由**），并支持从旧 ID 自动平滑迁移。
  - `rpa-smart` 在保持原有三档零小模型/零 API Key 体验不变的前提下，支持优先复用 DSH 宿主内已配模型或接入 OpenAI 兼容接口（Ollama / LM Studio / API，Key 仅存本机 `<dataDir>/smart_router.json` 且对界面脱敏不回显明文）；网页端大模型始终为唯一智能大脑，小模型仅负责可开关的只读侦察、网页自然语言/畸形输出协议转译与超长日志压缩、以及按网页已拍板方案执行机械落地与编译测试循环，配步数上限、连错熔断与一键「立即转交网页大模型」。
- **紧凑 JSON（默认）与自然 Markdown（备选）双协议体系**：
  - 新增**裸自然 Markdown 协作笔记协议（`md`，备选）**，与默认 ```` ```json ```` 协议（`json`）正交共存，保持 4 档内置模型不变；支持在抽屉顶部 `[JSON | MD]` 即时切换并重建本轮提示词、配置页按 Profile 覆写（`inherit`/`json`/`md`）、外观页设置全局默认协议，以及 CLI `rpa format <json|md>` 切换；SQLite `sessions`/`turns` 表新增 `protocol_format` 列并自动平滑迁移旧库。
  - **双端自然 Markdown 化**：发往网页端的首轮提示词、工具清单、工具输出（自适应反引号围栏防碰撞）、Delta 续轮、Checkpoint 摘要与纠错重试提示词均使用自然协作笔记写法；回包采用 `编号：<session>/<turn>/<nonce>`（兼 `Ref:` 与简化连字符 `a7f3-2-9c21`）+ `### 步骤 N：操作名` + 单行 `- 参数: 值` / 多行 `#### 参数` 紧跟 CommonMark $N$ 反引号代码块（原生规避长代码 JSON 转义失误，且免疫写入 `.json` 文件时的嵌套控制键误判）；完成回复直接用自然语言，并支持 `### 结论`/`### 待确认`/`### 错误`/`### 附带产物`/`### 生成文件：<path>`。
  - **严格确定性校验与保守兜底**：C++17 解析器同时确定性识别 MD、JSON 与历史 `<<<RPA/1>>>`；MD 路径全量复用三段 `session/turn/nonce` 校验、工具白名单、Schema 驱动参数类型与必填检查（`string`/`integer`/`number`/`boolean`/`array`/`object`）、`call.id` 幂等与产物路径安全防线，拦截未闭合代码块与冲突编号，并对鼠标划选丢 `###`/`-` 提供白名单保守一级恢复；抽屉「更新为本轮编号并提交」与 `rpa-smart` 原生 MD 直通同步适配。
- **极简防封号提示词与协议解析器**：
  - 彻底剥离发往网页端 AI 提示词与 Manifest 中的自我身份声明与反代/代理/中继/Agent/Harness/`RPA/1` 敏感词；主格式采用自然协作说明 + 标准 ```` ```json ```` 双分支块（`"calls"` / `"done"`）与紧凑 `"tag":"<session>/<turn>/<nonce>"`，同时保留纯自然语言完成兜底。
  - 递归压缩大工具目录 Schema（56 工具首轮提示词精简 44%）；自动附带经安全策略过滤的工作区顶层目录与真实工具调用示例；强化中英文“严禁编造未读本地文件”规则；在 Delta 轮次及多轮 Full / Checkpoint 文末追加当前 `tag` 强锚点。
  - 严格校验 `session` / `turn` / `nonce` / 工具白名单 / JSON Schema / 跨会话隔离幂等 `PRIMARY KEY(session_id, call_id)`；内置平衡括号提取（支持 `"done"` 内嵌 ```` ```python ```` 代码块、无围栏浏览器选区粘贴与注释跳过）与确定性修复（BOM/零宽字符、注释、智能引号、尾逗号、原始换行/制表符、Windows 单反斜杠路径、数组对象闭合漏括号 `close_missing_object_brace_in_array` 与 Schema 声明的扁平参数归拢 `wrap_flat_call_args`）；支持中英双语纠错提示词，并自动按必填与路径优先顺序重排工具参数。
  - 超长工具输出摘要、工具描述、项目背景、Checkpoint 目标与 Mode A 大文件分批均按 UTF-8 码点边界安全截断与分片，修正分片计数一致性。
- **纯内嵌 DSH 插件 (`adapters/dsh-rpa`) 与 Shadow DOM Material 3 Indigo 侧滑抽屉**：
  - 直接通过 DSH 原生 `webserver/index-inject`（同步首行注册 + 安全内联加载器）与 `ctx.webServer`（三层 fail-closed 信任栅栏保护）内嵌轻量 Material 3 Indigo 侧滑抽屉 UI（默认靛蓝 `#3f51b5`、动态种子色、浅/深/跟随系统持久化、中英双语、离线 Material Symbols Rounded 400 图标、新轮次自动弹出、一键「更新为本轮 tag 并提交」）。
  - 0 ms 本地拦截 DSH 后台会话标题生成请求，自动净化 DSH 内部 `<system-reminder>` 与时钟遥测噪音消息（提取真实工作目录路径），对 `tool-result` 内容块提供防御性兜底提取。
  - 注册原生 `ctx.llm.registerAdapter(['rpa'], adapter)`，`maxRetries = 0` 禁用宿主自动重试；提供不修改市场 `package.json`、保留默认模型配置且支持 Windows 占用 DLL 热更新的 `cordis.patch.yml` 一键安装/卸载脚本。
- **文件打包、安全防线与 CLI 备用**：
  - 三档输入文件模式（Mode A 纯文本分批 / Mode B `n-1` + 聚合文本槽 / Mode C ZIP Store 无压缩整包）、每轮独立响应隔离目录与 ZIP 安全解包防线、敏感文件筛查与日志脱敏、回收站安全删除（`FOF_ALLOWUNDO`）。
  - 保留轻量无头 CLI `rpa.exe`（~2.2 MB）供无 GUI / 脚本环境使用。

  - 抽屉修复等待产物列表字段读取（`missing_declared` + `incomplete_downloads`）、修复「更新为本轮 tag 并提交」避免全局替换破坏代码载荷、保护配置页与智能路由页表单在 1.5s 轮询时不丢焦点，并新增 5 标签导航与智能路由实时状态横幅/配置面板。
  - 安全与稳定性加固：Trust Fence 拦截 `Origin: null`；移除译文中的 `[RPA Isolated Artifacts]` 改用 `[Local Artifacts]` 防止回流泄漏；消除 `estimateTokens` 虚拟大串分配；原生 `pollTurn` 增加 `AbortSignal` 竞态瞬时中止；三处目录包含校验补齐分隔符防兄弟目录前缀逃逸；PEM 脱敏改为线性 O(N) 扫描并扩充 `github_pat_`/`AIza`/`xox*-` 密钥规则与 Windows 保留设备名/尾部点空格路径拦截；修正 CRC32 查表线程安全、`ApiRouter` watcher 互斥锁、未提交轮次取消回滚、URL 路径 `%XX` 解码、HTTP 超大 `Content-Length` 立即 413 与截断请求体 400 处理。

### 自动化测试与验证
- C++ 自动化单元测试、安全防线、对抗性二义性与字节保真测试集、双协议（MD + JSON）泄露审计与 UTF-8 边界/可靠性测试（`rpa_tests.exe` 11/11 通过）。
- 系统 Node v26 与 `DSH Desktop.exe` Node v24 双运行时插件集成测试全部通过（覆盖默认 MD 协议、实时 `[MD | JSON]` 切换、经典三档、智能路由原生 MD 直通与三阶段闭环、连错熔断、Key 脱敏与本地 OpenAI 兼容端点）。
- Playwright 无头 Edge 验证 5 标签抽屉浅/深色渲染、`[MD | JSON]` 实时切换、配置/外观页协议控件、MD 一键修标与经典抽屉回归（0 控制台/页面/HTTP 报错），并通过多轮纯文本端到端闭环实测验证。
