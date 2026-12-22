# dsh-rpa · 反代一切 (RPA)

Standard DeepSeek Harness (DSH Desktop) bundle plugin connecting DSH to the in-process **RPA** C++17 Node-API core (`rpa_core.node`), with a Shadow-DOM-isolated Material 3 slide-over drawer.

## Install in DSH Desktop

1. Open **DSH Desktop** -> sidebar **Plugins (插件)** -> **Add Plugin (添加插件)**.
2. Enter the absolute path to `dsh-rpa-0.1.1.tgz` (or run `dsh plugin add <path-to-tgz>`).
3. Restart **DSH Desktop** to activate.

## Built-in Profiles

All built-in profiles support editing context window limits (`32K` ~ `10M` tokens) and max output tokens inside the drawer's **Profiles (配置)** tab:

- `rpa-text` (Text Only)
- `rpa-files` (Multi-File, `n-1` standalone + 1 aggregate slot)
- `rpa-zip` (ZIP Store Bundle)
- `rpa-smart` (Smart Route — optional small-model read-only recon, protocol translation & mechanical plan execution)

## Developer Build, Test & Pack

```bash
node scripts/build.mjs
node --test tests/dsh-adapter.test.mjs
node scripts/pack-dsh-plugin.mjs --out-dir ../../dist
```
