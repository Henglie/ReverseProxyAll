<p align="center">
  <img src="assets/rpa-icon.png" alt="RPA Logo" width="108" />
</p>

<h1 align="center">反代一切 · RPA</h1>

<p align="center">
  <a href="README.md">中文</a> | <a href="README.en.md">English</a>
</p>

<p align="center">
  <strong>面向 DeepSeek Harness (DSH Desktop) 的纯内嵌式人工协同大模型中继插件</strong><br/>
  将任意网页版 AI 通过复制粘贴无缝接入开源 Agent 宿主，直接驱动本地文件、终端、MCP 工具与原生权限审批——零 API Key、零独立客户端、零额外后台进程。
</p>

---

## 为什么选择 RPA？

- **标准 DSH 插件包形态（无 `.exe`、零外部进程）**：C++17 核心与 SQLite WAL 状态机直接编译为单个进程内 Node-API 模块（`rpa_core.node`，~2.2 MB），随标准 DSH 插件包（`.tgz`）原生安装进 DSH Desktop，并在宿主界面内渲染 Shadow DOM 隔离的 Material 3 侧滑抽屉——**0 额外进程、0 额外端口、0 额外浏览器内核，进程内增量内存仅 ~3.7 MB**。
- **紧凑 JSON（默认）+ 自然 Markdown（备选）双协议**：发往网页端 AI 的提示词**完全不含反代/代理/中继/Agent 等敏感术语**；默认采用结构最稳的紧凑 ```` ```json ```` 代码块协议（同时兼容网页富文本整段复制的转义围栏与硬换行自动还原），也支持在抽屉顶部 `[JSON | MD]` 一键切为无转义开销的自然 Markdown 协作笔记协议，C++ 解析器双协议确定性兼容。
- **可自定义模型上下文与输出上限**：在抽屉「配置」页可直接编辑四档内置模型与自定义模型配置的**上下文窗口上限（支持 `32K / 64K / 128K / 200K / 1M / 2M` 快捷预设，最高 `10M`）**与**最大输出上限**，并实时同步给 DSH 宿主，避免高容量网页模型在长对话中因默认上限偏小而过早触发 DSH 自动压缩或上下文截断。
- **零强制 API Key / 可选智能路由 (`rpa-smart`)**：三档经典模式纯本地确定性解析，开箱即用；另提供可选 `rpa-smart` 档位，可复用 DSH 宿主内已配小模型或本地 OpenAI 兼容接口（如 Ollama / LM Studio）分担只读侦察、协议转译、超长日志压缩与已拍板方案的机械执行，网页端大模型始终保持唯一智能决策权。
- **严守安全与平台边界**：纯人工复制粘贴协作，不做网页脚本注入、逆向接口或 Cookie 抓取；全部工具执行走宿主原生权限审批，外部文件导出与本地读写权限严格分离。

---

## 核心功能一览

1. **四档内置模型配置（均支持在线编辑参数与上下文上限）**
   - `rpa-text`（**反代一切-仅文本**）：纯文本分批传输（Mode A），按字符预算安全分片、绝不静默截断。
   - `rpa-files`（**反代一切-多文件**）：适配附件数受限的网页 AI，自动分配 `n-1` 个独立文件槽 + `1` 个聚合文本槽（兼容 `n=1`）。
   - `rpa-zip`（**反代一切-ZIP打包**）：无压缩 Store ZIP 整包导出 `manifest.json`、上下文、图片与源码文件。
   - `rpa-smart`（**反代一切-智能路由**）：可选小模型转接（只读侦察 / 协议转译与日志压缩 / 机械落地执行），支持步数上限、连续报错熔断与抽屉一键「立即转交网页大模型」。
2. **模型上下文窗口与输出上限配置**
   - 每个模型配置独立维护 `context_window_estimate`（8,000 ~ 10,000,000 tokens）与 `max_output_tokens`（1,024 ~ 1,000,000 tokens），通过 DSH 原生 `listModels()` / `resolveModel()` 上报为 `context.contextWindow` 与 `context.maxOutputTokens`。
   - 同步支持自定义默认同步模式（`delta` / `full` / `checkpoint`）、单批字符上限、最大附件数、单文件体积上限、图片/检查点/导出确认开关。
3. **双协议确定性解析与网页富文本复制还原**（见 [docs/protocol-rpa-v1.md](docs/protocol-rpa-v1.md)）
   - 严格校验 `session` / `turn` / `request_nonce` 三段防误贴锚点、工具白名单、JSON Schema 类型与必填字段，以及 SQLite 事务级 `call.id` 幂等防重放。
   - 内置纯代码一级确定性容错：自动还原网页端富文本复制产生的转义围栏（`\`\`\`json`）、行尾硬换行与 `&#x20;` 缩进，并兼容 BOM、注释、尾逗号、数组对象漏括号与扁平参数归拢；异常或冲突载荷一律 fail-closed 拒绝并生成中英双语纠错提示词，支持抽屉围栏感知一键「更新为本轮编号并提交」。
4. **会话绑定、三种同步模式与响应隔离导入**
   - 本地会话 1-to-1 绑定网页对话，默认 **Delta 增量模式**节省上下文，切换新网页对话或更换配置时自动触发 **Full Sync 全量重建**，支持基于本地权威日志的 **Checkpoint 检查点**。
   - 网页 AI 返回的文件统一落入每轮独立隔离目录 `artifacts/`，内置 ZIP 安全防线（拦截 Zip Slip、绝对路径、符号链接、重名覆盖、解包炸弹与保留设备名，并对可执行文件显式告警）。
5. **严格安全防线**（见 [docs/security.md](docs/security.md)）
   - 内嵌 `/dsh-rpa/*` 路由全部经三层 fail-closed 信任栅栏校验（严格回环 `Host` + 拒 `Sec-Fetch-Site: cross-site` + 拒 `Origin: null` 与非同源/非 `dsh-app:` + 委托宿主 `connection.requestRejection`）。
   - 默认拦截 `.env`、私钥证书、`.ssh`/凭证目录、内容密钥与工作区外路径；审计日志线性脱敏；剪贴板自动读取默认关闭；本地删除走 Windows 回收站（`IFileOperation` / `FOFX_RECYCLEONDELETE`）。
6. **Material 3 侧滑抽屉 UI**
   - Shadow DOM 完全隔离宿主样式，顶部预留 `48px` 避让桌面标题栏与窗口控制按钮；支持自定义种子色、浅/深/跟随系统主题持久化、中英双语与离线矢量图标。

---

## 快速安装与使用（DSH Desktop · Windows x64）

### 方式一：直接安装标准 DSH 插件包（推荐）

获取到发布包 `dsh-rpa-0.1.1.tgz` 后，**无需安装 Node.js，也无需运行任何 `.exe`**：

1. 打开 **DSH Desktop**，在左侧栏进入 **「插件」** 页面，点击 **「添加插件」**。
2. 在输入框粘贴插件包的完整本地路径，例如：
   ```text
   C:\Users\你的用户名\Desktop\dsh-rpa-0.1.1.tgz
   ```
3. 点击 **「安装」**，等待安装完成后重启 **DSH Desktop** 即可生效（插件列表会直接显示 RPA 图标与中英文简介，并支持原生启停与卸载）。

> 如使用 DSH CLI，也可直接执行：`dsh plugin add C:\path\to\dsh-rpa-0.1.1.tgz`。完整说明与排错见 [docs/install-dsh.md](docs/install-dsh.md)。

### 开始对话

1. 重启 **DSH Desktop** 后，窗口右下角会出现带 RPA 图标的悬浮胶囊。
2. 在模型选择器中切换到 **反代一切 (RPA)** 下的任意档位（推荐先用 `rpa-text` 或 `rpa-files`）。
3. **（可选）调整上下文上限**：若目标网页端模型支持 200K / 1M / 2M 超长上下文，点击右下角胶囊切到「配置」页，点对应模型的「编辑」，选择合适的上下文窗口上限与最大输出上限并保存，即可防止 DSH 过早触发自动压缩。
4. 正常向 DSH 发送任务，右侧抽屉会自动滑出并生成精简提示词；点击「复制提示词」发给网页端 AI，将回复粘贴回抽屉按 `Ctrl+Enter` 提交，DSH 即自动执行工具并进入下一轮增量循环。

---

## 开发者从源码构建与打包

环境要求：Windows 10/11 x64、MSVC 2022/2026（含 CMake ≥ 3.20 与 Ninja）、Node.js ≥ 22。

```powershell
# 1. 编译进程内原生模块 (rpa_core.node) 与 C++ 测试套件
cmd.exe /c build_x64.bat

# 2. 运行 C++ 自动化与安全回归测试（12 组套件）
.\build\release\bin\rpa_tests.exe

# 3. 构建 DSH 插件并运行双运行时集成测试
cd adapters\dsh-rpa
node scripts\build.mjs
node --test tests\dsh-adapter.test.mjs

# 4. 打包标准 DSH 插件包 (.tgz，自动执行白名单与版本一致性校验)
node scripts\pack-dsh-plugin.mjs --out-dir ..\..\dist
```

> 仓库亦保留无头命令行工具 `build\release\bin\rpa.exe`（仅供开发者无 GUI 调试与脚本场景使用，不包含在 DSH 插件包中）。

---

## 项目结构

```text
ReverseProxyAll/
├── src/
│   ├── core/            # 跨平台 C++17 核心（协议双解析、状态机、SQLite WAL、安全策略、ZIP 打包与导入）
│   ├── napi/            # 进程内 Node-API v8 原生扩展（rpa_core.node）
│   ├── app/             # API 路由器与无头 CLI 调试入口
│   ├── platform/windows/# Windows 回收站、目录监听、剪贴板与回环 HTTP 工具
│   └── tests/           # 12 组 C++ 自动化与安全对抗测试套件
├── adapters/dsh-rpa/    # 标准 DSH 插件包源码、M3 侧滑抽屉 UI、多语言元数据与打包脚本
├── assets/              # 官方 RPA 图标资源
├── docs/                # 安装指南、RPA/1 双协议规范与安全模型说明
└── third_party/         # SQLite 3.53.4（Public Domain）与 Node-API 头文件（MIT）
```

---

## 已知限制与后续规划

- **当前版本（v0.1.1）**：专注 Windows x64 + DSH Desktop 标准插件包闭环（`src/core` 为纯跨平台 C++17）。
- **后续规划（v0.2.0+）**：macOS / Linux 预编译 `rpa_core.node`、多宿主扩展适配。

## 最近更新（v0.1.1）

- **标准 DSH 插件包与品牌落地**：正式定名英文 **RPA**，接入官方倒挂奇趣树徽章图标（DSH 插件页、抽屉顶栏、悬浮胶囊与关于卡片全覆盖），补齐 `icon`、`locale/{zh,en}.json` 与 `dsh.bundle` 元数据，支持直接产出可由 DSH Desktop「插件 → 添加插件」一键安装的标准 `.tgz` 插件包（零 `.exe`）。
- **模型上下文与输出上限可配置**：在 C++ 核心、`/api/v1/models`、DSH 适配器（`context.contextWindow` / `context.maxOutputTokens`）与抽屉「配置」页全面开放内置及自定义模型的上下文窗口（最高 `10M`，附 `32K/64K/128K/200K/1M/2M` 快捷预设）与最大输出上限编辑，防止 DSH 过早触发自动压缩或上下文超限。
- **全仓 Bug 审计与双协议/富文本/布局加固**：修复网页富文本复制转义还原、窗口顶部 `48px` 标题栏避让、轮次重建残留错误清理、内置预设防误删、智能路由转义围栏零毫秒直通与内存表清理、抽屉焦点保护与错误感知缓存刷新等全链路缺陷；通过 C++ **12 组单测**、系统 Node & `DSH Desktop.exe` Electron Node **双运行时集成测试**、Playwright 无头 Edge UI 验证与真实 DSH `pnpm` 独立环境装包验包。完整变更见 [CHANGELOG.md](CHANGELOG.md)。

## 开源许可与第三方署名

本项目自有源码采用 [Apache License 2.0](LICENSE) 开源；全部第三方依赖均为宽松开源许可（Public Domain / MIT / Apache-2.0），详见 [NOTICE](NOTICE)。
