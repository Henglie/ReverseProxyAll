# 安全模型与边界说明 · RPA（反代一切）

网页版 AI、导入附件、工具输出均视为**不可信输入**。真正控制权始终由用户、本地确定性安全策略与宿主原生权限系统掌握。

## 1. 核心安全保证

1. **宿主原生权限边界**：RPA 仅将验证后的工具调用转换为宿主原生 Tool Call，绝不绕过宿主自行执行 Shell 或直接覆写项目工作区。
2. **本地执行与外部导出权限分离**：即使某文件允许本地工具读取，也不代表可以自动复制/打包给网页 AI。每次文件导出均经过敏感文件筛查、工作区边界校验与导出前清单确认。
3. **敏感文件默认拦截**：
   - `.env` / `.env.*`（`.env.example` / `.env.sample` / `.env.template` 除外）
   - 私钥与证书：`*.pem`, `*.key`, `*.p12`, `*.pfx`, `*.jks`, `*.keystore`, `id_rsa`, `id_ed25519`, `id_ecdsa`
   - 敏感目录：`.ssh/`, `.aws/`, `.gnupg/`, `.kube/`, `.git/` 凭证与配置
   - 凭证文件：`*credentials*`, `*secret*`, `*token*`, `.npmrc`, `.pypirc`, `.netrc`, `auth.json`
   - 工作区外绝对路径与非白名单隐藏文件
   - 内容启发式扫描（检测 PEM 私钥头、`sk-...` / `ghp_...` / `AKIA...` 等高风险密钥模式），在日志与导出预览中自动告警与脱敏。
4. **内嵌路由与本地回环端点安全**：
   - **默认内嵌模式（`dsh-rpa` + `rpa_core.node`）**：核心引擎直接运行在 DSH 进程内，**零额外开放端口**；挂载于 DSH 内部的 `/dsh-rpa/{widget.js,widget.css,icon.png,dashboard.json,rpc}` 路由全部受三层 fail-closed 信任栅栏保护（强制回环 `Host`、拒 `Sec-Fetch-Site: cross-site`、`Origin` 同源或 `dsh-app:`、委托宿主 `connection.requestRejection` 且异常即拒），并禁止经前端 RPC 调用阻塞轮询接口。
   - **开发调试无头模式（`rpa.exe serve`）**：仅绑定 `127.0.0.1` 回环地址，生成 256-bit 随机 `X-RPA-Token`（写入 `%USERPROFILE%\.rpa\runtime.json`），严格校验 `Host` 与 `Origin`，防范 DNS Rebinding 与跨站请求。
5. **响应导入与 ZIP 安全**：
   - 响应附件与文本生成文件一律隔离在 `sessions/<session>/responses/turn-XXXX/artifacts/`。
   - ZIP 解包强制校验：禁止绝对路径、`..` 路径穿越、反斜杠越界、符号链接（Unix mode `0120000`）、重名覆盖、异常控制字符文件名、单文件超限（默认 20 MB）、总解包体积超限（默认 100 MB）、压缩比异常（解包炸弹阈值）与文件数量超限（默认 500 个），并对可执行扩展名（`.exe/.bat/.cmd/.ps1/.vbs/.js/.msi/.dll/.sh`）发出显式安全告警且绝不自动执行。
6. **防误粘贴与幂等防重放**：
   - 严格核对 `session`、`turn`、`request_nonce`。
   - 同一 `turn` 最多提交一次已生效工具调用批次；已记录的 `call.id` 重复响应自动拦截，防止进程重启或重复粘贴触发二次副作用。
7. **剪贴板安全**：
   - 剪贴板自动读取默认关闭；即使手动触发粘贴，也会先校验会话与 Nonce，绝不把其他程序的无关剪贴板内容静默提交。
8. **安全删除红线**：
   - 任何本地清理或删除动作经由规范化绝对路径通过 Windows 回收站（优先 `IFileOperation` + `FOFX_RECYCLEONDELETE` fail-closed）送入回收站，绝不静默硬删。
