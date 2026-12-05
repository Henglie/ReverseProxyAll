# 更新日志 · ReverseProxyAll（反代一切）

本文件记录所有版本的变更内容；同一锁定版本内的所有开发、修复与收尾均合并在同一版本段下。

## [0.0.1] - 内测开发版（当前锁定）

### 核心架构与功能
- **C++17 跨平台核心库 (`rpa_core`) 与进程内 Node-API 模块 (`rpa_core.node`)**：
  - 将完整 C++17 核心与 SQLite 3.53.4 WAL 编译为单个进程内 N-API v8 原生模块（`rpa_core.node`，~2.2 MB），运行时动态解析宿主 `napi_*` 符号，同时兼容 `DSH Desktop.exe`（Node v24）与系统 `node.exe`（v26+），进程内增量内存仅约 **+3.7 MB**，零额外进程与端口。
  - `pollTurnAsync` 运行于 libuv 工作线程，支持超长人工等待零虚假 Token，并可在 `AbortSignal` 触发时毫秒级唤醒取消。
- **四档内置模型配置与智能路由模式 (`rpa-smart`)**：
  - 内置 `rpa-text`（**反代一切-仅文本**）、`rpa-files`（**反代一切-多文件**）、`rpa-zip`（**反代一切-ZIP打包**）与 `rpa-smart`（**反代一切-智能路由**），并支持从旧 ID 自动平滑迁移。
  - `rpa-smart` 在保持原有三档零小模型/零 API Key 体验不变的前提下，支持优先复用 DSH 宿主内已配模型或接入 OpenAI 兼容接口（Ollama / LM Studio / API，Key 仅存本机 `<dataDir>/smart_router.json` 且对界面脱敏不回显明文）；网页端大模型始终为唯一智能大脑，小模型仅负责可开关的只读侦察、网页自然语言/畸形输出协议转译与超长日志压缩、以及按网页已拍板方案执行机械落地与编译测试循环，配步数上限、连错熔断与一键「立即转交网页大模型」。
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
- C++ 自动化单元测试、安全防线、防封号泄露扫描与 UTF-8 边界/可靠性测试（`rpa_tests.exe` 9/9 通过）。
- 系统 Node v26 与 `DSH Desktop.exe` Node v24 双运行时插件集成测试全部通过（覆盖经典三档、智能路由三阶段闭环、连错熔断、Key 脱敏与本地 OpenAI 兼容端点）。
- Playwright 无头 Edge 验证 5 标签抽屉浅/深色渲染、智能路由交互与经典抽屉回归（0 控制台/页面/HTTP 报错）。
