# third_party · vendored 依赖

全部随源码携带，C++ 编译无需联网、无需 NuGet 或 `node-gyp` 下载，且均为纯宽松开源许可。

| 目录 | 内容 | 版本 | 许可 | 说明 |
|---|---|---|---|---|
| `sqlite/` | SQLite amalgamation 单文件源 | 3.53.4 | 公有领域 | 静态编入 `rpa_core`，开启 JSON1 / FTS5 / 线程安全 |
| `node_api/` | Node-API (N-API v8) 官方 C 头文件 | N-API v8 (from Node 26 headers) | MIT | 仅提供类型定义；`rpa_core.node` 运行时通过 `GetModuleHandleW(nullptr)` 动态解析宿主 `napi_*` 符号，跨 Node/Electron 版本通用 |
