# DSH Desktop 内嵌插件安装、使用与排错指南

## 1. 前置条件

- Windows 10 / 11 x64
- 已安装 DeepSeek Harness Desktop（本机实测版本 `DSH Desktop 0.14.0`，内置 Electron Node `v24.21.0`）
- 已完成本仓库构建：
  - `build\release\bin\rpa_core.node`（已由 `build.mjs` 自动复制到 `adapters\dsh-rpa\dist\rpa_core.node`）
  - `adapters\dsh-rpa\dist\index.js` 与 `adapters\dsh-rpa\dist\ui\widget.{js,css}`

> **无需安装独立桌面客户端，也无需运行额外的 WebView2 进程。** 插件与 C++17 核心直接运行在 DSH Desktop 进程内（实测额外内存仅 ~3.7 MB）。

## 2. 安装内嵌插件 (`dsh-rpa`)

```powershell
# 1. 预览将要修改的 DSH profile 路径（默认 %APPDATA%\dsh-desktop\harness\profiles\desktop）
node adapters\dsh-rpa\scripts\install-dsh-desktop.mjs --dry-run

# 2. 正式安装（写入用户层 cordis.patch.yml，不改动市场托管 package.json，自动备份原文件）
node adapters\dsh-rpa\scripts\install-dsh-desktop.mjs
```

如需指定自定义 DSH profile 目录：

```powershell
node adapters\dsh-rpa\scripts\install-dsh-desktop.mjs --profile-dir "C:\path\to\dsh\profile"
```

## 3. 在 DSH Desktop 中直接运行任务

1. 启动或重启 **DSH Desktop**。
2. 观察窗口右下角会出现轻量 **RPA** 悬浮按钮（使用 Shadow DOM 隔离的 Material 3 Indigo 界面）。
3. 在 DSH 模型选择器中选中 **Reverse Proxy All (RPA)** 下的三档配置之一：
   - `rpa-text`（**反代一切-仅文本**）
   - `rpa-files`（**反代一切-多文件**）
   - `rpa-zip`（**反代一切-ZIP打包**）
4. 在 DSH 对话框正常输入开发任务：
   - 当轮次需要网页 AI 回复时，右下角悬浮按钮会高亮闪烁并**自动滑出右侧 RPA 抽屉**。
   - 点击「复制提示词」（如有外发附件，先在顶部确认清单），粘贴到任意网页端 AI 发送。
   - 将网页端 AI 的完整回复粘贴到抽屉输入框，点击「校验并提交」（或按 `Ctrl+Enter`）。
   - 若网页 AI 输出了可下载文件，点击「产物目录」放入对应文件并点击「重新扫描」。
5. DSH 收到原生工具调用后自动执行并弹出原生权限审批，随后进入下一轮极简 Delta 增量循环，直至网页 AI 直接用自然语言汇报结果。

## 4. 卸载插件

```powershell
node adapters\dsh-rpa\scripts\uninstall-dsh-desktop.mjs
```

卸载脚本会干净移除 `cordis.patch.yml` 中的 `dsh-rpa` 区块并删除 `local-plugins\dsh-rpa`，重启 DSH 即可恢复原状。

## 5. 常见故障排查

| 现象 | 原因 | 处理方式 |
|---|---|---|
| 重启 DSH 后右下角未出现 RPA 按钮 | 确认是否刚安装后尚未重启 DSH Desktop（桌面端在启动时一次性收集 `webserver/index-inject`） | 完全退出并重新打开 DSH Desktop |
| 粘贴回复提示 `NONCE_MISMATCH` / `SESSION_MISMATCH` | 粘贴了旧轮次、其他对话窗口或未携带本轮 `tag` 的回复 | 核对抽屉顶部显示的 `tag`，或点击「复制纠错提示词」发回网页 AI |
| 抽屉停在「等待产物文件」 | 网页 AI 在 `artifacts` 声明了文件，但本轮 `artifacts/` 目录尚未放入对应文件名 | 点击「产物目录」放入下载完成的文件后点击「重新扫描」 |
| 切换了新的网页对话导致网页 AI 忘记上下文 | 新空白对话缺少前文历史 | 点击抽屉顶部「新网页对话 (Full)」，自动重建完整上下文提示词 |
| 长时间等待是否会超时或触发重复请求 | 插件固定 `providerRetryPolicy(maxRetries=0)` 且由 libuv 工作线程执行非阻塞轮询 | 不会超时或重复触发；如需中止直接点击 DSH 停止按钮或抽屉「取消等待」即可毫秒级取消 |
| 如何在无 GUI 环境下使用 | 可通过轻量命令行 `build\release\bin\rpa.exe serve` + `rpa.exe copy/paste/status` 运行 | 详见 `rpa.exe --help` |
