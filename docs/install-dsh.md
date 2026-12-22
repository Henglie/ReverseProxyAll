# DSH Desktop 插件安装、使用与排错指南

## 1. 前置条件

- Windows 10 / 11 x64
- 已安装 **DeepSeek Harness Desktop (DSH Desktop)**

> **无需安装独立客户端，无需运行 `.exe`，也无需另装 Node.js。** `dsh-rpa` 是标准 DSH 插件包，内含预编译进程内模块 `rpa_core.node`（~2.2 MB），直接在 DSH Desktop 进程内运行。

---

## 2. 安装插件（推荐：DSH 原生插件页安装 `.tgz` 包）

1. 获取标准 DSH 插件包 `dsh-rpa-0.1.1.tgz`（例如放在桌面 `C:\Users\<你的用户名>\Desktop\dsh-rpa-0.1.1.tgz`）。
2. 打开 **DSH Desktop**，点击左侧栏 **「插件」** → **「添加插件」**。
3. 在「包名或地址」输入框粘贴 `.tgz` 文件的完整绝对路径，点击 **「安装」**。
4. 安装完成后完全退出并重新打开 **DSH Desktop** 即可生效。

> 也可通过 DSH 命令行安装：`dsh plugin add C:\path\to\dsh-rpa-0.1.1.tgz`。
>
> **注意**：若本机此前曾通过开发脚本挂载过 `local-plugins/dsh-rpa`（即 `cordis.patch.yml` 中含有 `# BEGIN dsh-rpa` 区块），请先执行 `node adapters\dsh-rpa\scripts\uninstall-dsh-desktop.mjs` 移除旧挂载，再通过插件页安装 `.tgz`，避免重复注册同一个插件 ID。

### 开发者本地目录调试安装（源码开发场景）

从源码仓库开发调试时，可使用内置本地同步脚本（仅写入用户层 `cordis.patch.yml` 与 `local-plugins/dsh-rpa`，不修改市场托管 `package.json`）：

```powershell
# 预览将要修改的 DSH profile 路径
node adapters\dsh-rpa\scripts\install-dsh-desktop.mjs --dry-run

# 同步到本机 DSH Desktop profile
node adapters\dsh-rpa\scripts\install-dsh-desktop.mjs

# 移除本地开发挂载
node adapters\dsh-rpa\scripts\uninstall-dsh-desktop.mjs
```

---

## 3. 在 DSH Desktop 中使用

1. 重启 **DSH Desktop**，窗口右下角会出现带 RPA 图标的悬浮按钮。
2. 在 DSH 模型选择器中选中 **反代一切 (RPA)** 下的四档配置之一：
   - `rpa-text`（**反代一切-仅文本**）
   - `rpa-files`（**反代一切-多文件**）
   - `rpa-zip`（**反代一切-ZIP打包**）
   - `rpa-smart`（**反代一切-智能路由**）
3. **调整模型上下文与输出上限（防止 DSH 自动压缩）**：
   - 打开右侧抽屉并切换到 **「配置」** 页签，点击任意模型卡片上的 **「编辑」**。
   - 按目标网页端 AI 的真实上下文容量设置 **上下文窗口上限（tokens）**（内置 `32K / 64K / 128K / 200K / 1M / 2M` 快捷按钮，最高支持 `10M`）与 **最大输出上限（tokens）**，点击 **「保存配置」**。
   - 保存后实时通过 DSH 模型接口同步生效，可有效防止 DSH 对大容量网页模型过早触发自动压缩或上下文超限。
4. 在 DSH 对话框正常输入开发任务：
   - 轮次需要网页 AI 回复时，右下角悬浮按钮高亮并**自动滑出右侧 RPA 抽屉**。
   - 默认采用**紧凑 JSON 代码块协议（`JSON`）**，也可点击顶部 `[JSON | MD]` 随时切换为备选自然 Markdown 协议并即时重建提示词。
   - 点击「复制提示词」（如有外发附件，先在顶部确认清单）发给网页端 AI；复制网页 AI 的整条回复粘贴回抽屉并按 `Ctrl+Enter` 提交。
   - 若网页 AI 输出了可下载文件，点击「产物目录」放入对应文件后点击「重新扫描」。

---

## 4. 卸载插件

- 通过 `.tgz` 原生安装的插件：直接在 **DSH Desktop →「插件」→ 已安装列表** 找到 **反代一切 (RPA)** 点击「卸载」并重启即可。
- 通过开发脚本挂载的插件：运行 `node adapters\dsh-rpa\scripts\uninstall-dsh-desktop.mjs` 并重启。

---

## 5. 常见故障排查

| 现象 | 原因 | 处理方式 |
|---|---|---|
| 安装后右下角未出现 RPA 按钮 | DSH Desktop 启动时一次性收集界面注入脚本，新装插件需重启生效 | 完全退出并重新启动 DSH Desktop |
| 对话较长时 DSH 过早自动压缩上下文 | 默认模型配置上下文上限为 `128K`，低于目标网页模型实际容量 | 打开抽屉「配置」页 → 编辑当前模型 → 将上下文窗口上限调大至 `200K` / `1M` / `2M` 并保存 |
| 粘贴回复提示 `NONCE_MISMATCH` / `SESSION_MISMATCH` / `INVALID_TAG` | 粘贴了旧轮次、其他对话窗口或未携带本轮编号的回复 | 核对抽屉顶部显示的编号，点击「更新为本轮编号并提交」一键修标，或点击「复制纠错提示词」发回网页 AI |
| 抽屉停在「等待产物文件」 | 网页 AI 在 `artifacts` 声明了文件，但本轮 `artifacts/` 目录尚未放入对应文件名 | 点击「产物目录」放入下载完成的文件后点击「重新扫描」 |
| 切换了新的网页对话导致网页 AI 忘记上下文 | 新空白对话缺少前文历史 | 点击抽屉顶部「新网页对话 (Full)」，自动重建完整上下文提示词 |
| 长时间等待是否会超时或触发重复请求 | 插件固定 `providerRetryPolicy(maxRetries=0)` 且由 libuv 工作线程非阻塞轮询 | 不会超时或重复触发；如需中止直接点击 DSH 停止按钮或抽屉「取消等待」即可立即取消 |
