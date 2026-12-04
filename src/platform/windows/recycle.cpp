#include "platform/windows/recycle.h"

#include <windows.h>
#include <shellapi.h>

namespace rpa::win {

bool SendToRecycleBin(const std::filesystem::path& path, std::string* err) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return true;

    std::wstring wpath = path.wstring();
    // SHFileOperationW requires double-null-terminated string.
    wpath.push_back(L'\0');
    wpath.push_back(L'\0');

    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = wpath.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;

    int rc = ::SHFileOperationW(&op);
    if (rc != 0 || op.fAnyOperationsAborted) {
        if (err) *err = "SHFileOperationW SendToRecycleBin failed with code " + std::to_string(rc);
        return false;
    }
    return true;
}

}  // namespace rpa::win
