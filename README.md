# 反代一切 · Reverse Proxy All (RPA)

[中文](README.md) | [English](README.en.md)

**纯内嵌式人工复制粘贴 Agent 模型反代插件：将任意网页版 AI 无缝接入开源 Agent 框架（首版 DeepSeek Harness / DSH Desktop），让网页模型直接驱动宿主原生工具、文件系统、终端、MCP 与权限审批系统。**

- **真正零独立应用的纯插件形态**：C++17 核心直接编译为进程内 Node-API 原生模块（`rpa_core.node`，~2.2 MB），复用 DSH Desktop 自身界面渲染 Shadow DOM 隔离的轻量 Material 3 Indigo 侧滑抽屉——**0 额外进程、0 额外浏览器引擎、0 额外端口，进程内增量内存仅 ~3.7 MB**。
- **极简防封号提示词设计**：发往网页端 AI 的提示词**零自我身份声明、零反代/代理/中继/Agent 敏感词**；仅用几行自然协作说明 + 标准 ```` ```json ```` 代码块，已完成任务支持直接自然语言回复，首轮提示词精简至 ~350–640 字符，后续增量轮次仅 ~120–190 字符。
- **零强制 API Key / 零强制小模型**：纯代码确定性解析、容错修复与 SQLite WAL 状态机即可离线完整运行。
- **严守平台与安全边界**：纯人工复制粘贴通信，不做网页注入、逆向接口、抓 Cookie 或自动绕过；所有工具执行与项目文件写入必须经过宿主原生权限审批。

---

## 核心特性

1. **极简防封号协议与确定性校验**（见 [docs/protocol-rpa-v1.md](docs/protocol-rpa-v1.md)）：
   - 主格式采用标准 ```` ```json ```` 代码块 + 紧凑防误贴标签 `"tag":"<session>/<turn>/<nonce>"` 与 `"calls":[...]`；已完成任务直接用自然语言回复即可安全收口为 `final`。
   - 严格校验 `session` / `turn` / `nonce` / 工具白名单 / JSON Schema 必填与类型 / `call.id` 幂等去重；内置一级确定性语法修复（BOM/零宽字符、注释、智能引号、尾逗号、数组对象漏闭合括号与扁平参数归拢）并保留原文；遇到冲突块、截断 JSON、未知工具或缺失参数时拒绝执行并自动生成中英双语纠错提示。
2. **智能路由模式（`rpa-smart` · 可选小模型转接）**：
   - 原有三档纯人工模式保持 0 强制小模型与 0 强制 API Key；新增独立档位 `rpa-smart`（**反代一切-智能路由**），支持优先直接复用 DSH 宿主内已配小模型，或接入任意本地/远端 OpenAI 兼容接口（如 Ollama / LM Studio）。
   - **网页端大模型始终是唯一智能决策者**；小模型绝不接管复杂推理与方案决策，仅负责三类可开关的转接任务：① 只读侦察（自动 `ls`/`grep`/`read` 收集上下文后强制升级交网页大模型）、② 协议转译与超长日志压缩（网页自然语言或畸形回复无损转 `calls` 并仍过 C++ 强校验）、③ 按网页大模型已拍板方案执行机械落地与编译测试循环，配步数上限、连续报错熔断与抽屉一键「立即转交网页大模型」。
3. **会话绑定与三种上下文同步模式**：
   - 本地 Agent 会话 1-to-1 绑定网页对话；默认 **Delta 增量模式**（仅传本轮工具输出，不重复回显冗余规则与未变动文件）；支持一键 **Full Sync 全量重建**（切换新网页对话或切换模型配置时自动触发）与基于本地权威日志的 **Checkpoint 检查点模式**。
   - SQLite WAL 持久化，支持进程重启恢复未完成轮次与 Call ID 幂等防重放。
4. **三档输入文件模式 + 统一 Manifest + 响应隔离导入**：
   - **模式 A（纯文本分批）**：清晰文件边界与代码块转义、按字符预算分批且不静默截断。
   - **模式 B（有限附件 `n-1` + 聚合槽）**：针对附件数受限的网页 AI，自动分配 `n-1` 个独立文件槽 + 1 个聚合文本槽（完整兼容 `n=1`）。
   - **模式 C（ZIP Store 整包）**：无压缩 Store ZIP 打包 `manifest.json`、上下文、媒体与文本文件。
   - **响应文件安全导入**：每轮独立隔离目录 + 自动监听/手动重扫 + 拦截 Zip Slip / 绝对路径 / 符号链接 / 重复名 / 解包炸弹。
5. **严格安全模型**（见 [docs/security.md](docs/security.md)）：
   - 所有内嵌 `/dsh-rpa/*` 路由均经三层 fail-closed 信任栅栏校验（严格回环 `Host` + 拒 `Sec-Fetch-Site: cross-site` + 拒 `Origin: null` 与非同源/非 `dsh-app:` + 委托宿主 `connection.requestRejection`）。
   - 本地执行权限与外部导出权限分离；默认拦截 `.env`、私钥/证书、`.ssh`、凭证文件、内容密钥与工作区外路径；日志线性脱敏；剪贴板自动读取默认关闭；可选小模型 API Key 仅存本机且对界面脱敏不回显明文。
6. **内嵌 Material 3 Indigo 侧滑抽屉 + 轻量 CLI 备用 (`rpa.exe`)**：
   - Shadow DOM 完全隔离于宿主样式；右下角悬浮胶囊在新轮次到来时自动弹出；支持动态种子色（默认靛蓝 `#3f51b5`）、浅/深/跟随系统持久化、中英双语、离线 Material Symbols 图标（零 emoji）。
   - 保留轻量无头命令行工具 `rpa.exe`（~2.2 MB），满足无 GUI / 自动化脚本场景。

---

## 快速上手（Windows x64 + DSH Desktop）

### 1. 编译原生核心与 DSH 内嵌插件

需要 Windows 10/11、MSVC 2022/2026（含 CMake ≥ 3.20 与 Ninja）及 Node.js ≥ 22：

```powershell
# 1. 编译进程内原生模块 (rpa_core.node)、轻量 CLI (rpa.exe) 与 C++ 测试套件 (rpa_tests.exe)
cmd.exe /c build_x64.bat

# 2. 运行 C++ 单元测试、安全边界与防封号泄露审计（9 组套件）
.\build\release\bin\rpa_tests.exe

# 3. 构建内嵌插件（自动打包 rpa_core.node 与 M3 抽屉资源）并运行插件测试
cd adapters\dsh-rpa
node scripts\build.mjs
node --test tests\dsh-adapter.test.mjs
```

### 2. 安装到本机 DSH Desktop

详细说明与排错见 [docs/install-dsh.md](docs/install-dsh.md)：

```powershell
# 预览安装路径（不写入）
node adapters\dsh-rpa\scripts\install-dsh-desktop.mjs --dry-run

# 正式安装（仅写入用户层 cordis.patch.yml 与 local-plugins/dsh-rpa，不改动市场托管 package.json）
node adapters\dsh-rpa\scripts\install-dsh-desktop.mjs

# 如需卸载
node adapters\dsh-rpa\scripts\uninstall-dsh-desktop.mjs
```

### 3. 直接在 DSH Desktop 中使用（无需启动任何独立程序）

1. 重启 **DSH Desktop**，右下角会自动出现轻量 `RPA` 悬浮按钮（插件与 `rpa_core.node` 已在 DSH 进程内就绪）。
2. 在模型选择器中选用 **Reverse Proxy All (RPA)** 下的四档配置之一：
   - `rpa-text`（**反代一切-仅文本**）
   - `rpa-files`（**反代一切-多文件**）
   - `rpa-zip`（**反代一切-ZIP打包**）
   - `rpa-smart`（**反代一切-智能路由**，可在抽屉「智能」页选择 DSH 宿主小模型或配置本地 Ollama / OpenAI 兼容接口）
3. 正常输入任务后，右侧 Material 3 Indigo 抽屉会自动滑出，展示本轮精简提示词。
4. 点击「复制提示词」发给任意网页端 AI，将回复粘贴回抽屉并按 `Ctrl+Enter`（或点击「校验并提交」）。
5. DSH 原生执行工具并进入下一轮极简 Delta 循环，直至网页 AI 直接用自然语言完成任务。

---

## CLI 备用命令（无 GUI 场景）

```powershell
rpa.exe serve                  # 无 GUI 启动轻量本地回环服务
rpa.exe status                 # 查看活跃轮次与持久化会话
rpa.exe copy [turn_id]         # 复制本轮提示词到剪贴板
rpa.exe paste [turn_id]        # 从剪贴板提交回复（支持 --file / --stdin）
rpa.exe new-chat [session_id]  # 切换新网页对话（自动 Full Sync）
rpa.exe cancel [turn_id]       # 取消当前等待
```

---

## 已知限制与后续规划

- **当前版本（0.0.1 内测）**：聚焦 Windows x64 + DSH Desktop 纯内嵌闭环（`src/core` 为纯跨平台 C++17）。
- **延期至 0.2.0+**：OpenCode V2 适配、macOS / Linux 预编译 `.node` 产物。

## 最近更新（v0.0.1）

- 落地纯内嵌插件架构与智能路由模式：通过进程内 C++17 Node-API 原生模块（`rpa_core.node`，`DSH Desktop.exe` 实测增量内存仅 +3.74 MB）+ Shadow DOM 隔离 Material 3 Indigo 内嵌抽屉接入宿主，内置四档配置（`rpa-text` / `rpa-files` / `rpa-zip` / `rpa-smart` 智能路由）；新增双源小模型转接（优先复用 DSH 宿主小模型 + OpenAI 兼容接口）完成只读侦察、协议转译/日志压缩与按网页方案机械落地并配步数/连错熔断；强化确定性 JSON 修复（数组对象漏括号与扁平参数归拢）、双语纠错提示、全链路 UTF-8 截断安全与目录边界/Trust Fence 加固，通过 C++ 9 组单测、双运行时插件单测与 Playwright UI 实测。完整记录见 [CHANGELOG.md](CHANGELOG.md)。

## 开源许可与第三方署名

本项目自有源码采用 [Apache License 2.0](LICENSE) 开源；全部第三方依赖均为纯宽松开源许可（Public Domain / MIT / Apache-2.0），详见 [NOTICE](NOTICE)。
