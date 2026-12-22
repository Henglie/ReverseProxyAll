<p align="center">
  <img src="assets/rpa-icon.png" alt="RPA Logo" width="108" />
</p>

<h1 align="center">RPA · 反代一切</h1>

<p align="center">
  <a href="README.md">中文</a> | <a href="README.en.md">English</a>
</p>

<p align="center">
  <strong>An embedded, human-in-the-loop LLM relay plugin for DeepSeek Harness (DSH Desktop)</strong><br/>
  Connect any web-based AI chat to native Agent tools, filesystem, terminal, MCP servers, and host permission approvals via copy-paste — zero API keys, zero standalone browser app, zero extra background processes.
</p>

---

## Highlights

- **Native DSH Plugin Bundle (Zero `.exe`, Zero Extra Processes)**: Compiles the C++17 core + SQLite WAL engine directly into a single in-process Node-API addon (`rpa_core.node`, ~2.2 MB), shipped as a standard DSH `.tgz` bundle with a Shadow-DOM-isolated Material 3 slide-over drawer — **0 extra processes, 0 extra ports, 0 extra browser runtimes, ~3.7 MB RSS delta inside `DSH Desktop.exe`**.
- **Dual Protocol (Compact JSON Default + Optional Natural Markdown)**: Outbound prompts contain **zero proxy/relay/agent/harness terminology**; defaults to a strict compact ```` ```json ```` block protocol (with automatic recovery of rich-text copy-escaped fences and hard line breaks), plus an optional bare Markdown collaboration-notes format (`md`) switchable live via `[JSON | MD]` in the drawer.
- **Configurable Model Context & Output Limits**: Edit both built-in and custom model profiles directly in the drawer's **Profiles** tab — configure `contextWindow` (up to `10M` tokens, with `32K / 64K / 128K / 200K / 1M / 2M` quick presets) and `maxOutputTokens` — propagated live to DSH via `listModels()` / `resolveModel()` to prevent premature auto-compaction or artificial context truncation on long-context web models.
- **Zero Mandatory API Keys + Optional Smart Route (`rpa-smart`)**: Classic pure-manual profiles run 100% offline with deterministic pure-code parsing; the optional `rpa-smart` profile can reuse a configured DSH host small model or an OpenAI-compatible local/API endpoint (e.g. Ollama / LM Studio) for read-only workspace recon, protocol translation & log compression, and mechanical plan execution — keeping the Web Large Model as the sole intelligent decision-maker.
- **Strict Security Boundary**: Pure manual copy-paste only — no browser injection, no cookie harvesting, no scraping. All tool calls pass through DSH's native permission system, with separate local-read and external-export security boundaries.

---

## Built-in Profiles

All four built-in profiles are editable in-place (context window, max output tokens, sync mode, batch budget, protocol format):

- `rpa-text` (Text Only): Plain-text batched export (Mode A) with UTF-8 boundary-safe splitting and zero silent truncation.
- `rpa-files` (Multi-File): `n-1` standalone file slots + `1` aggregate text slot for attachment-limited web chats (supports `n=1`).
- `rpa-zip` (ZIP Bundle): Uncompressed Store ZIP archive with unified `manifest.json`, SHA-256 delta deduplication, and MIME detection.
- `rpa-smart` (Smart Route): Optional small-model handoff with step caps, consecutive-error circuit breaker, and one-click manual escalation back to the Web AI.

---

## Quick Install (DSH Desktop · Windows x64)

### Option 1: Install Standard DSH Plugin Bundle (Recommended)

With the release bundle `dsh-rpa-0.1.1.tgz`, **no Node.js installation and no `.exe` is required**:

1. Open **DSH Desktop**, go to **Plugins** in the sidebar, and click **Add Plugin**.
2. Paste the absolute local path to the `.tgz` package, for example:
   ```text
   C:\Users\<YourUser>\Desktop\dsh-rpa-0.1.1.tgz
   ```
3. Click **Install**, then restart **DSH Desktop**. The plugin appears natively with its icon, localized metadata, and built-in toggle/uninstall controls.

> Using DSH CLI: `dsh plugin add C:\path\to\dsh-rpa-0.1.1.tgz`. See [docs/install-dsh.md](docs/install-dsh.md) and [docs/security.md](docs/security.md) for details.

### Usage

1. Select a profile under **反代一切 (RPA)** in DSH's model picker (`rpa-text`, `rpa-files`, `rpa-zip`, or `rpa-smart`).
2. *(Optional)* Open the drawer's **Profiles** tab -> **Edit** to match the context window & max output limits of your target web model (e.g. `200K` / `1M` / `2M`) so DSH does not compact prematurely.
3. Submit a task as usual: the slide-over drawer opens automatically with a compact prompt. Copy it to your web AI, paste the reply back, press `Ctrl+Enter`, and let DSH execute native tool calls in minimal Delta loops until completion.

---

## Build & Pack from Source

Requirements: Windows 10/11 x64, MSVC 2022/2026 (CMake ≥ 3.20 + Ninja), Node.js ≥ 22.

```powershell
# 1. Build in-process rpa_core.node and C++ test suite
cmd.exe /c build_x64.bat
.\build\release\bin\rpa_tests.exe

# 2. Build & test the DSH plugin
cd adapters\dsh-rpa
node scripts\build.mjs
node --test tests\dsh-adapter.test.mjs

# 3. Pack standard DSH plugin bundle (.tgz) with whitelist & version checks
node scripts\pack-dsh-plugin.mjs --out-dir ..\..\dist
```

---

## Latest Release Notes (v0.1.1)

- **Standard DSH Plugin Bundle & Official Branding**: Finalized English product name **RPA**, integrated the official badge icon across DSH plugin metadata (`icon.png`, `locale/{zh,en}.json`, `dsh.bundle`), drawer header, FAB pill, and About card, and added whitelisted `.tgz` bundle packaging directly installable via DSH Desktop's Plugins page (zero `.exe`).
- **Configurable Model Context & Output Limits**: Added editable `context_window_estimate` (up to `10M` tokens, with `32K/64K/128K/200K/1M/2M` quick presets) and `max_output_tokens` across the C++ core, `/api/v1/models`, DSH adapter (`context.contextWindow` / `context.maxOutputTokens`), and drawer Profiles UI to prevent premature host auto-compaction.
- **Full-Codebase Hardening & Verification**: Fixed rich-text copy fence/break recovery, 48px desktop titlebar clearance, stale error cleanup on turn rebuilds, built-in profile delete protection, `rpa-smart` escaped-fence passthrough & map cleanup, and UI focus/error handling. Verified across **12 C++ test suites**, **3 dual-runtime adapter suites** (system Node & `DSH Desktop.exe` Electron Node), headless Edge Playwright UI checks, and clean-room DSH `pnpm` bundle installation. See [CHANGELOG.md](CHANGELOG.md).

## License & Notices

Licensed under [Apache License 2.0](LICENSE). All third-party components use permissive open-source licenses (Public Domain / MIT / Apache-2.0); see [NOTICE](NOTICE).
