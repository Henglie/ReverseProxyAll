#include "platform/windows/dir_watcher.h"

#include <windows.h>

#include <vector>

namespace rpa::win {

DirectoryWatcher::~DirectoryWatcher() {
    stop();
}

void DirectoryWatcher::watch(const std::filesystem::path& dir, ChangeCallback cb) {
    stop();
    std::lock_guard<std::mutex> lk(mu_);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    currentDir_ = dir;
    stopEvent_ = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    active_.store(true);
    worker_ = std::thread([this, dir, cb = std::move(cb)]() { runLoop(dir, cb); });
}

void DirectoryWatcher::stop() {
    std::thread toJoin;
    {
        std::lock_guard<std::mutex> lk(mu_);
        active_.store(false);
        if (stopEvent_) {
            ::SetEvent(static_cast<HANDLE>(stopEvent_));
        }
        toJoin = std::move(worker_);
    }
    if (toJoin.joinable()) {
        toJoin.join();
    }
    std::lock_guard<std::mutex> lk(mu_);
    if (stopEvent_) {
        ::CloseHandle(static_cast<HANDLE>(stopEvent_));
        stopEvent_ = nullptr;
    }
    currentDir_.clear();
}

void DirectoryWatcher::runLoop(std::filesystem::path dir, ChangeCallback cb) {
    HANDLE hDir = ::CreateFileW(
        dir.c_str(),
        FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
        nullptr);
    if (hDir == INVALID_HANDLE_VALUE) return;

    HANDLE ioEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::vector<BYTE> buffer(16384);

    while (active_.load()) {
        ::ResetEvent(ioEvent);
        OVERLAPPED ov{};
        ov.hEvent = ioEvent;
        DWORD bytesReturned = 0;
        BOOL ok = ::ReadDirectoryChangesW(
            hDir,
            buffer.data(),
            static_cast<DWORD>(buffer.size()),
            TRUE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE,
            &bytesReturned,
            &ov,
            nullptr);
        if (!ok) break;

        HANDLE handles[2] = {static_cast<HANDLE>(stopEvent_), ioEvent};
        DWORD w = ::WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (w == WAIT_OBJECT_0) {
            ::CancelIoEx(hDir, &ov);
            break;
        }
        if (w == WAIT_OBJECT_0 + 1) {
            DWORD transferred = 0;
            if (::GetOverlappedResult(hDir, &ov, &transferred, FALSE) && transferred > 0) {
                // Debounce slightly so Windows browser downloads finish flushing handles.
                if (::WaitForSingleObject(static_cast<HANDLE>(stopEvent_), 300) == WAIT_OBJECT_0) {
                    break;
                }
                if (cb && active_.load()) cb();
            }
        }
    }

    ::CloseHandle(ioEvent);
    ::CloseHandle(hDir);
}

}  // namespace rpa::win
