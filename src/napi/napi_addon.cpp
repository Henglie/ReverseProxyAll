// ReverseProxyAll (RPA) — In-Process Node-API (N-API v8) Native Addon
// Dynamically resolves napi_* symbols from the host executable (node.exe or Electron/DSH Desktop.exe)
// so a single compiled rpa_core.node works across Node/Electron versions with zero .lib coupling.

#define NAPI_VERSION 8
#include "node_api_types.h"

#include "app/api_router.h"
#include "app/version.h"
#include "core/json.h"
#include "core/relay_engine.h"
#include "platform/windows/http_server.h"
#include "platform/windows/win_util.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <mutex>
#include <set>
#include <string>

namespace {

#ifndef NAPI_AUTO_LENGTH
#define NAPI_AUTO_LENGTH SIZE_MAX
#endif

// ── Dynamic Node-API symbol table ────────────────────────────────────────
struct NapiApi {
    napi_status(NAPI_CDECL* get_cb_info)(napi_env, napi_callback_info, size_t*, napi_value*, napi_value*, void**) = nullptr;
    napi_status(NAPI_CDECL* typeof_val)(napi_env, napi_value, napi_valuetype*) = nullptr;
    napi_status(NAPI_CDECL* get_value_string_utf8)(napi_env, napi_value, char*, size_t, size_t*) = nullptr;
    napi_status(NAPI_CDECL* get_value_int32)(napi_env, napi_value, int32_t*) = nullptr;
    napi_status(NAPI_CDECL* get_value_double)(napi_env, napi_value, double*) = nullptr;
    napi_status(NAPI_CDECL* create_object)(napi_env, napi_value*) = nullptr;
    napi_status(NAPI_CDECL* create_string_utf8)(napi_env, const char*, size_t, napi_value*) = nullptr;
    napi_status(NAPI_CDECL* create_int32)(napi_env, int32_t, napi_value*) = nullptr;
    napi_status(NAPI_CDECL* get_boolean)(napi_env, bool, napi_value*) = nullptr;
    napi_status(NAPI_CDECL* get_undefined)(napi_env, napi_value*) = nullptr;
    napi_status(NAPI_CDECL* set_named_property)(napi_env, napi_value, const char*, napi_value) = nullptr;
    napi_status(NAPI_CDECL* create_function)(napi_env, const char*, size_t, napi_callback, void*, napi_value*) = nullptr;
    napi_status(NAPI_CDECL* throw_error)(napi_env, const char*, const char*) = nullptr;
    napi_status(NAPI_CDECL* create_promise)(napi_env, napi_deferred*, napi_value*) = nullptr;
    napi_status(NAPI_CDECL* resolve_deferred)(napi_env, napi_deferred, napi_value) = nullptr;
    napi_status(NAPI_CDECL* reject_deferred)(napi_env, napi_deferred, napi_value) = nullptr;
    napi_status(NAPI_CDECL* create_error)(napi_env, napi_value, napi_value, napi_value*) = nullptr;
    napi_status(NAPI_CDECL* create_async_work)(napi_env, napi_value, napi_value,
                                               napi_async_execute_callback, napi_async_complete_callback,
                                               void*, napi_async_work*) = nullptr;
    napi_status(NAPI_CDECL* queue_async_work)(node_api_basic_env, napi_async_work) = nullptr;
    napi_status(NAPI_CDECL* delete_async_work)(napi_env, napi_async_work) = nullptr;
    napi_status(NAPI_CDECL* add_env_cleanup_hook)(node_api_basic_env, napi_cleanup_hook, void*) = nullptr;
    bool resolved = false;
};

NapiApi gNapi;
std::once_flag gNapiOnce;

template <typename Fn>
bool LoadSym(HMODULE mod, const char* name, Fn& out) {
    FARPROC p = ::GetProcAddress(mod, name);
    if (!p) return false;
    out = reinterpret_cast<Fn>(p);
    return true;
}

bool EnsureNapiResolved() {
    std::call_once(gNapiOnce, []() {
        HMODULE mod = ::GetModuleHandleW(nullptr);
        if (!mod || !::GetProcAddress(mod, "napi_create_string_utf8")) {
            HMODULE nodeDll = ::GetModuleHandleW(L"node.dll");
            if (nodeDll && ::GetProcAddress(nodeDll, "napi_create_string_utf8")) {
                mod = nodeDll;
            }
        }
        if (!mod) return;

        bool ok = true;
        ok &= LoadSym(mod, "napi_get_cb_info", gNapi.get_cb_info);
        ok &= LoadSym(mod, "napi_typeof", gNapi.typeof_val);
        ok &= LoadSym(mod, "napi_get_value_string_utf8", gNapi.get_value_string_utf8);
        ok &= LoadSym(mod, "napi_get_value_int32", gNapi.get_value_int32);
        ok &= LoadSym(mod, "napi_get_value_double", gNapi.get_value_double);
        ok &= LoadSym(mod, "napi_create_object", gNapi.create_object);
        ok &= LoadSym(mod, "napi_create_string_utf8", gNapi.create_string_utf8);
        ok &= LoadSym(mod, "napi_create_int32", gNapi.create_int32);
        ok &= LoadSym(mod, "napi_get_boolean", gNapi.get_boolean);
        ok &= LoadSym(mod, "napi_get_undefined", gNapi.get_undefined);
        ok &= LoadSym(mod, "napi_set_named_property", gNapi.set_named_property);
        ok &= LoadSym(mod, "napi_create_function", gNapi.create_function);
        ok &= LoadSym(mod, "napi_throw_error", gNapi.throw_error);
        ok &= LoadSym(mod, "napi_create_promise", gNapi.create_promise);
        ok &= LoadSym(mod, "napi_resolve_deferred", gNapi.resolve_deferred);
        ok &= LoadSym(mod, "napi_reject_deferred", gNapi.reject_deferred);
        ok &= LoadSym(mod, "napi_create_error", gNapi.create_error);
        ok &= LoadSym(mod, "napi_create_async_work", gNapi.create_async_work);
        ok &= LoadSym(mod, "napi_queue_async_work", gNapi.queue_async_work);
        ok &= LoadSym(mod, "napi_delete_async_work", gNapi.delete_async_work);
        // Optional: cleanup hook (present in N-API >= 3)
        LoadSym(mod, "napi_add_env_cleanup_hook", gNapi.add_env_cleanup_hook);

        gNapi.resolved = ok;
    });
    return gNapi.resolved;
}

// ── Engine singleton holder (shared_ptr for async worker lifetime safety) ─
// NOTE: `router` is immutable once initialized and destroyed ONLY in ~AddonInstance(),
// so concurrent callers holding a shared_ptr can never experience router UAF.
struct AddonInstance {
    std::filesystem::path dataDir;
    rpa::RelayEngine engine;
    std::unique_ptr<rpa::app::ApiRouter> router;

    ~AddonInstance() {
        router.reset();
        engine.shutdown();
    }
};

std::mutex gInstMu;
std::shared_ptr<AddonInstance> gInst;

std::mutex gCleanupMu;
std::set<napi_env> gRegisteredEnvs;

std::shared_ptr<AddonInstance> GetInstance() {
    std::lock_guard<std::mutex> lk(gInstMu);
    return gInst;
}

void ShutdownInstance() {
    std::shared_ptr<AddonInstance> old;
    {
        std::lock_guard<std::mutex> lk(gInstMu);
        old = std::move(gInst);
    }
    if (old) {
        if (old->router) old->router->stopWatcher();
        old->engine.shutdown();
    }
}

void NAPI_CDECL OnEnvCleanup(void* arg) {
    bool shouldShutdown = false;
    {
        std::lock_guard<std::mutex> lk(gCleanupMu);
        gRegisteredEnvs.erase(static_cast<napi_env>(arg));
        shouldShutdown = gRegisteredEnvs.empty();
    }
    if (shouldShutdown) {
        ShutdownInstance();
    }
}

// ── JS conversion helpers ────────────────────────────────────────────────
bool ReadJsString(napi_env env, napi_value val, std::string& out) {
    napi_valuetype t = napi_undefined;
    if (gNapi.typeof_val(env, val, &t) != napi_ok || t != napi_string) return false;
    size_t len = 0;
    if (gNapi.get_value_string_utf8(env, val, nullptr, 0, &len) != napi_ok) return false;
    out.assign(len, '\0');
    if (len > 0) {
        size_t copied = 0;
        if (gNapi.get_value_string_utf8(env, val, out.data(), len + 1, &copied) != napi_ok) return false;
        out.resize(copied);
    }
    return true;
}

napi_value MakeJsString(napi_env env, const std::string& s) {
    napi_value v = nullptr;
    gNapi.create_string_utf8(env, s.data(), s.size(), &v);
    return v;
}

void SetPropStr(napi_env env, napi_value obj, const char* key, const std::string& s) {
    gNapi.set_named_property(env, obj, key, MakeJsString(env, s));
}

void SetPropBool(napi_env env, napi_value obj, const char* key, bool b) {
    napi_value v = nullptr;
    gNapi.get_boolean(env, b, &v);
    gNapi.set_named_property(env, obj, key, v);
}

void SetPropInt(napi_env env, napi_value obj, const char* key, int32_t n) {
    napi_value v = nullptr;
    gNapi.create_int32(env, n, &v);
    gNapi.set_named_property(env, obj, key, v);
}

std::string UrlDecode(const std::string& in, bool plusAsSpace = true) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()
            && std::isxdigit(static_cast<unsigned char>(in[i + 1]))
            && std::isxdigit(static_cast<unsigned char>(in[i + 2]))) {
            int hi = std::isdigit(static_cast<unsigned char>(in[i + 1]))
                         ? (in[i + 1] - '0')
                         : (std::tolower(static_cast<unsigned char>(in[i + 1])) - 'a' + 10);
            int lo = std::isdigit(static_cast<unsigned char>(in[i + 2]))
                         ? (in[i + 2] - '0')
                         : (std::tolower(static_cast<unsigned char>(in[i + 2])) - 'a' + 10);
            out.push_back(static_cast<char>((hi << 4) | lo));
            i += 2;
        } else if (plusAsSpace && in[i] == '+') {
            out.push_back(' ');
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

void ParsePathAndQuery(const std::string& rawPath,
                       std::string& outPath,
                       std::map<std::string, std::string>& outQuery) {
    auto qpos = rawPath.find('?');
    if (qpos == std::string::npos) {
        // Keep raw path percent-encoded so ApiRouter splits '/' BEFORE decoding each segment!
        outPath = rawPath;
        return;
    }
    outPath = rawPath.substr(0, qpos);
    std::string qs = rawPath.substr(qpos + 1);
    size_t start = 0;
    while (start < qs.size()) {
        size_t amp = qs.find('&', start);
        std::string pair = (amp == std::string::npos) ? qs.substr(start) : qs.substr(start, amp - start);
        if (!pair.empty()) {
            size_t eq = pair.find('=');
            if (eq == std::string::npos) {
                outQuery[UrlDecode(pair, true)] = "";
            } else {
                outQuery[UrlDecode(pair.substr(0, eq), true)] = UrlDecode(pair.substr(eq + 1), true);
            }
        }
        if (amp == std::string::npos) break;
        start = amp + 1;
    }
}

// ── Exported Method 1: init(dataDir?: string) ────────────────────────────
napi_value NAPI_CDECL JsInit(napi_env env, napi_callback_info info) {
    try {
        size_t argc = 1;
        napi_value argv[1] = {nullptr};
        gNapi.get_cb_info(env, info, &argc, argv, nullptr, nullptr);

        std::filesystem::path targetDir = rpa::win::GetDefaultDataDir();
        if (argc >= 1 && argv[0]) {
            std::string argStr;
            if (ReadJsString(env, argv[0], argStr) && !argStr.empty()) {
                targetDir = std::filesystem::u8path(argStr);
            }
        }

        std::string err;
        bool ok = false;
        std::string effectiveDir;
        std::shared_ptr<AddonInstance> oldInst;
        {
            std::lock_guard<std::mutex> lk(gInstMu);
            if (gInst && gInst->dataDir == targetDir) {
                ok = true;
                effectiveDir = gInst->dataDir.generic_u8string();
            } else {
                oldInst = std::move(gInst);
            }
        }
        if (oldInst) {
            if (oldInst->router) oldInst->router->stopWatcher();
            oldInst->engine.shutdown();
            oldInst.reset();
        }
        if (!ok) {
            auto inst = std::make_shared<AddonInstance>();
            inst->dataDir = targetDir;
            if (inst->engine.init(targetDir, &err)) {
                inst->router = std::make_unique<rpa::app::ApiRouter>(inst->engine);
                effectiveDir = targetDir.generic_u8string();
                std::shared_ptr<AddonInstance> raced;
                {
                    std::lock_guard<std::mutex> lk(gInstMu);
                    raced = std::move(gInst);
                    gInst = std::move(inst);
                }
                if (raced) {
                    if (raced->router) raced->router->stopWatcher();
                    raced->engine.shutdown();
                }
                ok = true;
            }
        }

        napi_value res = nullptr;
        gNapi.create_object(env, &res);
        SetPropBool(env, res, "ok", ok);
        SetPropStr(env, res, "version", rpa::kAppVersion);
        if (ok) {
            SetPropStr(env, res, "data_dir", effectiveDir);
        } else {
            SetPropStr(env, res, "error", err);
        }
        return res;
    } catch (const std::exception& e) {
        gNapi.throw_error(env, "ERR_NATIVE_EXCEPTION", e.what());
        return nullptr;
    } catch (...) {
        gNapi.throw_error(env, "ERR_NATIVE_EXCEPTION", "Unknown native exception in init()");
        return nullptr;
    }
}

// ── Exported Method 2: shutdown() ────────────────────────────────────────
napi_value NAPI_CDECL JsShutdown(napi_env env, napi_callback_info /*info*/) {
    try {
        ShutdownInstance();
        napi_value res = nullptr;
        gNapi.create_object(env, &res);
        SetPropBool(env, res, "ok", true);
        return res;
    } catch (const std::exception& e) {
        gNapi.throw_error(env, "ERR_NATIVE_EXCEPTION", e.what());
        return nullptr;
    } catch (...) {
        gNapi.throw_error(env, "ERR_NATIVE_EXCEPTION", "Unknown native exception in shutdown()");
        return nullptr;
    }
}

// ── Exported Method 3: call(method, path, bodyJson?) ─────────────────────
napi_value NAPI_CDECL JsCall(napi_env env, napi_callback_info info) {
    try {
        size_t argc = 3;
        napi_value argv[3] = {nullptr, nullptr, nullptr};
        gNapi.get_cb_info(env, info, &argc, argv, nullptr, nullptr);

        if (argc < 2) {
            gNapi.throw_error(env, "ERR_INVALID_ARGS", "call(method, path, bodyJson?) requires at least 2 arguments");
            return nullptr;
        }

        std::string method, rawPath, body;
        if (!ReadJsString(env, argv[0], method) || !ReadJsString(env, argv[1], rawPath)) {
            gNapi.throw_error(env, "ERR_INVALID_ARGS", "method and path must be strings");
            return nullptr;
        }
        if (argc >= 3 && argv[2]) {
            napi_valuetype t = napi_undefined;
            gNapi.typeof_val(env, argv[2], &t);
            if (t == napi_string) {
                ReadJsString(env, argv[2], body);
            }
        }

        auto inst = GetInstance();
        if (!inst || !inst->router) {
            napi_value out = nullptr;
            gNapi.create_object(env, &out);
            SetPropInt(env, out, "status", 503);
            SetPropStr(env, out, "contentType", "application/json; charset=utf-8");
            SetPropStr(env, out, "body", R"({"ok":false,"error_code":"NOT_INITIALIZED","error":"rpa_core.node not initialized; call init() first"})");
            return out;
        }

        rpa::win::HttpRequest req;
        req.method = method;
        ParsePathAndQuery(rawPath, req.path, req.query);
        req.body = std::move(body);

        rpa::win::HttpResponse resp = inst->router->handle(req);

        napi_value out = nullptr;
        gNapi.create_object(env, &out);
        SetPropInt(env, out, "status", resp.statusCode);
        SetPropStr(env, out, "contentType", resp.contentType);
        SetPropStr(env, out, "body", resp.body);
        return out;
    } catch (const std::exception& e) {
        gNapi.throw_error(env, "ERR_NATIVE_EXCEPTION", e.what());
        return nullptr;
    } catch (...) {
        gNapi.throw_error(env, "ERR_NATIVE_EXCEPTION", "Unknown native exception in call()");
        return nullptr;
    }
}

// ── Exported Method 4: pollTurnAsync(turnId, waitMs?) -> Promise<string> ─
struct PollAsyncWork {
    std::shared_ptr<AddonInstance> inst;
    std::string turnId;
    int waitMs = 20000;
    std::string resultJson;
    napi_deferred deferred = nullptr;
    napi_async_work work = nullptr;
};

void NAPI_CDECL PollExecute(napi_env /*env*/, void* data) {
    auto* job = static_cast<PollAsyncWork*>(data);
    try {
        if (!job->inst) {
            job->resultJson = R"({"ok":false,"error_code":"NOT_INITIALIZED","error":"Engine not initialized"})";
            return;
        }
        auto turnOpt = job->inst->engine.pollTurn(job->turnId, job->waitMs);
        if (!turnOpt.has_value()) {
            job->resultJson = R"({"ok":false,"error_code":"TURN_NOT_FOUND","error":"Turn not found or engine shutting down"})";
            return;
        }
        rpa::Json out = rpa::Json::MakeObject();
        out["ok"] = true;
        out["turn"] = turnOpt->toJson(true);
        job->resultJson = out.dump();
    } catch (const std::exception& e) {
        rpa::Json out = rpa::Json::MakeObject();
        out["ok"] = false;
        out["error_code"] = "NATIVE_EXCEPTION";
        out["error"] = e.what();
        job->resultJson = out.dump();
    } catch (...) {
        job->resultJson = R"({"ok":false,"error_code":"NATIVE_EXCEPTION","error":"Unknown native exception during pollTurnAsync"})";
    }
}

void NAPI_CDECL PollComplete(napi_env env, napi_status status, void* data) {
    std::unique_ptr<PollAsyncWork> job(static_cast<PollAsyncWork*>(data));
    if (job->deferred && status != napi_cancelled) {
        if (status == napi_ok) {
            napi_value val = nullptr;
            if (gNapi.create_string_utf8(env, job->resultJson.data(), job->resultJson.size(), &val) == napi_ok && val) {
                gNapi.resolve_deferred(env, job->deferred, val);
            }
        } else {
            napi_value codeVal = nullptr, msgVal = nullptr, errObj = nullptr;
            if (gNapi.create_string_utf8(env, "ERR_POLL_FAILED", NAPI_AUTO_LENGTH, &codeVal) == napi_ok
                && gNapi.create_string_utf8(env, "Async poll worker failed", NAPI_AUTO_LENGTH, &msgVal) == napi_ok
                && gNapi.create_error(env, codeVal, msgVal, &errObj) == napi_ok && errObj) {
                gNapi.reject_deferred(env, job->deferred, errObj);
            }
        }
    }
    if (job->work) {
        gNapi.delete_async_work(env, job->work);
    }
}

napi_value NAPI_CDECL JsPollTurnAsync(napi_env env, napi_callback_info info) {
    try {
        size_t argc = 2;
        napi_value argv[2] = {nullptr, nullptr};
        gNapi.get_cb_info(env, info, &argc, argv, nullptr, nullptr);

        if (argc < 1) {
            gNapi.throw_error(env, "ERR_INVALID_ARGS", "pollTurnAsync(turnId, waitMs?) requires turnId");
            return nullptr;
        }
        std::string turnId;
        if (!ReadJsString(env, argv[0], turnId)) {
            gNapi.throw_error(env, "ERR_INVALID_ARGS", "turnId must be a string");
            return nullptr;
        }
        int32_t waitMs = 20000;
        if (argc >= 2 && argv[1]) {
            napi_valuetype t = napi_undefined;
            gNapi.typeof_val(env, argv[1], &t);
            if (t == napi_number) {
                double d = 20000.0;
                if (gNapi.get_value_double(env, argv[1], &d) == napi_ok && !std::isnan(d)) {
                    if (d <= 0.0) waitMs = 0;
                    else if (d >= 25000.0) waitMs = 25000;
                    else waitMs = static_cast<int32_t>(d);
                }
            }
        }

        auto job = std::make_unique<PollAsyncWork>();
        job->inst = GetInstance();
        job->turnId = std::move(turnId);
        job->waitMs = waitMs;

        // Create async_work BEFORE creating the Promise so a create_async_work failure never leaks a napi_deferred!
        napi_value resourceName = MakeJsString(env, "rpa_core:pollTurnAsync");
        if (gNapi.create_async_work(env, nullptr, resourceName, PollExecute, PollComplete, job.get(), &job->work) != napi_ok) {
            gNapi.throw_error(env, "ERR_ASYNC_WORK", "Failed to create async work");
            return nullptr;
        }

        napi_value promise = nullptr;
        if (gNapi.create_promise(env, &job->deferred, &promise) != napi_ok) {
            gNapi.delete_async_work(env, job->work);
            gNapi.throw_error(env, "ERR_PROMISE", "Failed to create Promise");
            return nullptr;
        }

        PollAsyncWork* rawJob = job.release();
        if (gNapi.queue_async_work(env, rawJob->work) != napi_ok) {
            napi_value errObj = nullptr;
            if (gNapi.create_error(env, MakeJsString(env, "ERR_QUEUE_WORK"),
                                   MakeJsString(env, "Failed to queue async work"), &errObj) == napi_ok && errObj) {
                gNapi.reject_deferred(env, rawJob->deferred, errObj);
            }
            gNapi.delete_async_work(env, rawJob->work);
            delete rawJob;
            return promise;
        }

        return promise;
    } catch (const std::exception& e) {
        gNapi.throw_error(env, "ERR_NATIVE_EXCEPTION", e.what());
        return nullptr;
    } catch (...) {
        gNapi.throw_error(env, "ERR_NATIVE_EXCEPTION", "Unknown native exception in pollTurnAsync()");
        return nullptr;
    }
}

// ── Exported Method 5: version() ─────────────────────────────────────────
napi_value NAPI_CDECL JsVersion(napi_env env, napi_callback_info /*info*/) {
    return MakeJsString(env, rpa::kAppVersion);
}

void ExportFn(napi_env env, napi_value exports, const char* name, napi_callback cb) {
    napi_value fn = nullptr;
    if (gNapi.create_function(env, name, NAPI_AUTO_LENGTH, cb, nullptr, &fn) == napi_ok && fn) {
        gNapi.set_named_property(env, exports, name, fn);
    }
}

}  // namespace

extern "C" {

__declspec(dllexport) int32_t NAPI_CDECL node_api_module_get_api_version_v1(void) {
    return NAPI_VERSION;
}

__declspec(dllexport) napi_value NAPI_CDECL napi_register_module_v1(napi_env env, napi_value exports) {
    if (!EnsureNapiResolved()) {
        return nullptr;
    }
    ExportFn(env, exports, "init", JsInit);
    ExportFn(env, exports, "shutdown", JsShutdown);
    ExportFn(env, exports, "call", JsCall);
    ExportFn(env, exports, "pollTurnAsync", JsPollTurnAsync);
    ExportFn(env, exports, "version", JsVersion);
    if (gNapi.add_env_cleanup_hook) {
        bool shouldRegister = false;
        {
            std::lock_guard<std::mutex> lk(gCleanupMu);
            shouldRegister = gRegisteredEnvs.insert(env).second;
        }
        if (shouldRegister) {
            gNapi.add_env_cleanup_hook(env, OnEnvCleanup, env);
        }
    }
    return exports;
}

}  // extern "C"
