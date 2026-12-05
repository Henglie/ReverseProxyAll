# Reverse Proxy All (RPA) · 反代一切

[中文](README.md) | [English](README.en.md)

**An embedded, human-in-the-loop LLM relay plugin that connects any web-based AI chat to open-source Agent hosts (starting with DeepSeek Harness / DSH Desktop) via copy-paste — letting web models drive native host tools, filesystem, terminal, MCP servers, and permission approvals without API keys.**

- **True Embedded Plugin (Zero Standalone Browser App)**: Compiles the C++17 core + SQLite WAL directly into an in-process Node-API native addon (`rpa_core.node`, ~2.2 MB) and mounts a Shadow-DOM-isolated Material 3 Indigo slide-over drawer directly inside DSH Desktop — **0 extra processes, 0 extra browser engines, 0 extra ports, and only ~3.7 MB RSS delta inside `DSH Desktop.exe`**.
- **Minimal Stealth Prompts**: Zero self-identity declarations and zero proxy/relay/agent/harness terminology in outbound prompts; uses natural collaboration wording + a standard ```` ```json ```` action block (~350–640 chars on Init, ~120–190 chars on Delta) and allows plain natural-language replies when done.
- **Zero Mandatory API Keys or Sidecar LLMs**: Deterministic pure-code parsing, repair, and validation work completely offline out of the box.
- **Strict Safety Boundary**: Pure manual copy-paste only — no browser injection, no cookie harvesting, no scraping. All tool calls go through the host's native permission system.

---

## Key Capabilities

1. **Compact Stealth Protocol & Deterministic Validation** ([docs/protocol-rpa-v1.md](docs/protocol-rpa-v1.md)):
   - Primary output uses a standard ```` ```json ```` block with compact `"tag":"<session>/<turn>/<nonce>"` and `"calls":[...]`; plain text completions cleanly resolve to `final`.
   - Enforces session/turn/nonce binding, tool allowlist, JSON Schema required/type checks, and `call.id` idempotency; performs Level-1 deterministic syntax repair (BOM/ZWSP, comments, smart quotes, trailing commas, unclosed array-object call braces, and schema-declared flat call arguments) while rejecting conflicting/truncated/unknown/missing-arg payloads with a bilingual retry prompt.
2. **Optional Smart Route Mode (`rpa-smart`)**:
   - Classic pure-manual profiles remain 100% API-key-free and small-model-free; the dedicated `rpa-smart` profile reuses any configured DSH host small model (or an OpenAI-compatible local/API endpoint such as Ollama / LM Studio).
   - **The Web Large Model stays the sole intelligent brain**: the small model never takes over complex reasoning or independent design decisions, strictly handling toggleable read-only workspace recon (escalating gathered context to the Web AI), natural-language/malformed reply translation + verbose log compression (still validated strictly by C++), and mechanical execution of approved Web AI plans with step limits, consecutive-error circuit breakers, and one-click manual escalation.
3. **Session Sync & SQLite Persistence**:
   - 1-to-1 local session binding with **Delta**, **Full Sync** (automatic on new web chat or profile switch), and **Checkpoint** modes; SQLite WAL crash recovery and Call ID deduplication.
4. **Three File Packaging Modes + Isolated Response Import**:
   - **Mode A (Plain Text Batched)** with code-fence escaping and zero silent truncation.
   - **Mode B (`n-1` Standalone + 1 Aggregate Text Slot)** cleanly supporting `n=1`.
   - **Mode C (Uncompressed Store ZIP Bundle)** with unified `manifest.json`, SHA-256 delta dedup, and magic-byte MIME detection.
   - **Isolated Response Import** with strict ZIP security (blocks Zip Slip, absolute paths, symlinks, case-insensitive duplicates, zip bombs, and warns on executables).
5. **Fail-Closed Embedded DSH Plugin (`adapters/dsh-rpa`)**:
   - Registers `webserver/index-inject` synchronously at boot, mounts fail-closed 3-layer trust-fenced `/dsh-rpa/*` UI & RPC routes, and exposes `ctx.llm.registerAdapter(['rpa'], adapter)` with `maxRetries = 0` and non-blocking libuv `pollTurnAsync` supporting unbounded human waits with instant `AbortSignal` cancellation.

---

## Quick Start (Windows x64 + DSH Desktop)

```powershell
# 1. Build in-process rpa_core.node, lightweight CLI rpa.exe, and C++ test suite
cmd.exe /c build_x64.bat
.\build\release\bin\rpa_tests.exe

# 2. Build & test the embedded DSH plugin (bundles rpa_core.node + M3 drawer)
cd adapters\dsh-rpa
node scripts\build.mjs
node --test tests\dsh-adapter.test.mjs

# 3. Install into local DSH Desktop profile (use --dry-run to preview)
node scripts\install-dsh-desktop.mjs
```

Restart **DSH Desktop** (no external app to launch!): click the bottom-right **RPA** pill or select one of the four built-in profiles under **Reverse Proxy All (RPA)**:
- `rpa-text` (Text Only)
- `rpa-files` (Multi-File)
- `rpa-zip` (ZIP Bundle)
- `rpa-smart` (Smart Route — optional small-model recon, translation & mechanical execution handoff)

See [docs/install-dsh.md](docs/install-dsh.md) and [docs/security.md](docs/security.md) for details.

## Latest Release Notes (v0.0.1)

- Built as a pure embedded DSH Desktop plugin powered by an in-process C++17 Node-API addon (`rpa_core.node`, +3.74 MB RSS in `DSH Desktop.exe`), Shadow-DOM Material 3 Indigo slide-over drawer, four built-in profiles (`rpa-text` / `rpa-files` / `rpa-zip` / `rpa-smart`), optional dual-source small-model smart routing (DSH host reuse + OpenAI-compatible endpoints) for read-only recon, protocol translation, and mechanical plan execution with step/error circuit breakers, hardened deterministic JSON repairs & security checks, and verified across 9 C++ test suites, dual-runtime plugin tests, and Playwright UI tests. See [CHANGELOG.md](CHANGELOG.md).

## License & Notices

Licensed under [Apache License 2.0](LICENSE). All third-party components use permissive open-source licenses (Public Domain / MIT / Apache-2.0); see [NOTICE](NOTICE).
