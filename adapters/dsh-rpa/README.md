# dsh-rpa

Embedded Cordis plugin connecting **DeepSeek Harness (DSH Desktop)** to the in-process **Reverse Proxy All (RPA)** C++17 Node-API core (`rpa_core.node`), with a Shadow-DOM-isolated Material 3 Indigo slide-over drawer.

## Built-in Profiles

- `rpa-text` (Text Only)
- `rpa-files` (Multi-File, `n-1` standalone + 1 aggregate slot)
- `rpa-zip` (ZIP Store Bundle)
- `rpa-smart` (Smart Route — optional small-model read-only recon, protocol translation & mechanical plan execution)

## Build & Test

```bash
node scripts/build.mjs
node --test tests/dsh-adapter.test.mjs
```

## Install / Uninstall for DSH Desktop

```bash
node scripts/install-dsh-desktop.mjs --dry-run
node scripts/install-dsh-desktop.mjs
node scripts/uninstall-dsh-desktop.mjs
```
