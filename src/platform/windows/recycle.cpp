#include "platform/windows/recycle.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>

namespace rpa::win {

bool SendToRecycleBin(const std::filesystem::path& path, std::string* err) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return true;

    // SHFileOperationW/IFileOperation MUST receive an absolute, backslash-normalized path;
    // passing a relative path to SHFileOperationW silently ignores FOF_ALLOWUNDO and hard-deletes!
    std::filesystem::path absPath = std::filesystem::absolute(path, ec);
    if (ec || !absPath.is_absolute()) {
        if (err) *err = "SendToRecycleBin requires a resolvable absolute path";
        return false;
    }
    absPath = absPath.lexically_normal();
    absPath.make_preferred();

    std::wstring wpath = absPath.wstring();
    // Strip Win32 extended-length prefix if present (not accepted by Shell APIs).
    if (wpath.rfind(L"\\\\?\\UNC\\", 0) == 0) {
        wpath = L"\\\\" + wpath.substr(8);
    } else if (wpath.rfind(L"\\\\?\\", 0) == 0) {
        wpath = wpath.substr(4);
    }
    if (wpath.empty()) {
        if (err) *err = "SendToRecycleBin resolved to empty path";
        return false;
    }

    // Prefer IFileOperation + FOFX_RECYCLEONDELETE (Win8+): fails closed if item cannot be recycled
    // instead of silently permanently deleting it.
    HRESULT hrCom = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool didInitCom = SUCCEEDED(hrCom);
    if (SUCCEEDED(hrCom) || hrCom == RPC_E_CHANGED_MODE) {
        IFileOperation* fop = nullptr;
        HRESULT hr = ::CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&fop));
        if (SUCCEEDED(hr) && fop) {
            // FOFX_RECYCLEONDELETE = 0x00080000 (fail closed if Recycle Bin unavailable)
            constexpr DWORD kRecycleFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT
                                            | FOF_NOERRORUI | FOFX_RECYCLEONDELETE;
            hr = fop->SetOperationFlags(kRecycleFlags);
            IShellItem* item = nullptr;
            if (SUCCEEDED(hr)) {
                hr = ::SHCreateItemFromParsingName(wpath.c_str(), nullptr, IID_PPV_ARGS(&item));
            }
            if (SUCCEEDED(hr) && item) {
                hr = fop->DeleteItem(item, nullptr);
                item->Release();
            }
            if (SUCCEEDED(hr)) {
                hr = fop->PerformOperations();
            }
            BOOL aborted = FALSE;
            if (SUCCEEDED(hr)) {
                fop->GetAnyOperationsAborted(&aborted);
            }
            fop->Release();
            if (didInitCom) ::CoUninitialize();
            if (SUCCEEDED(hr) && !aborted) {
                return true;
            }
            if (err) {
                *err = "IFileOperation SendToRecycleBin failed (fail-closed, item preserved) hr="
                       + std::to_string(static_cast<long>(hr));
            }
            return false;
        }
        if (didInitCom) ::CoUninitialize();
    }

    // Fallback: SHFileOperationW with verified absolute normalized path & FOF_WANTNUKEWARNING.
    wpath.push_back(L'\0');
    wpath.push_back(L'\0');

    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = wpath.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_WANTNUKEWARNING;

    int rc = ::SHFileOperationW(&op);
    if (rc != 0 || op.fAnyOperationsAborted) {
        if (err) *err = "SHFileOperationW SendToRecycleBin failed with code " + std::to_string(rc);
        return false;
    }
    return true;
}

}  // namespace rpa::win
