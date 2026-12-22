#include "platform/windows/dir_watcher.h"

#include <windows.h>

#include <vector>

namespace rpa::win {

DirectoryWatcher::~DirectoryWatcher() {
    stop();
}

void DirectoryWatcher::watch(const std::filesystem::path& dir, ChangeCallback cb) {
    std::lock_guard<std::mutex> lk(lifecycleMu_);
    // Stop any previous worker cleanly before starting a new one.
    active_.store(false);
    if (stopEvent_) {
        ::SetEvent(static_cast<HANDLE>(stopEvent_));
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    if (stopEvent_) {
        ::CloseHandle(static_cast<HANDLE>(stopEvent_));
        stopEvent_ = nullptr;
    }

    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    currentDir_ = dir;
    HANDLE ev = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) {
        currentDir_.clear();
        return;
    }
    stopEvent_ = ev;
    active_.store(true);
    worker_ = std::thread([this, dir, cb = std::move(cb), ev]() {
        runLoop(dir, cb, ev);
    });
}

void DirectoryWatcher::stop() {
    std::lock_guard<std::mutex> lk(lifecycleMu_);
    active_.store(false);
    if (stopEvent_) {
        ::SetEvent(static_cast<HANDLE>(stopEvent_));
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    if (stopEvent_) {
        ::CloseHandle(static_cast<HANDLE>(stopEvent_));
        stopEvent_ = nullptr;
    }
    currentDir_.clear();
}

void DirectoryWatcher::runLoop(std::filesystem::path dir, ChangeCallback cb, void* stopEventRaw) {
    HANDLE stopEvent = static_cast<HANDLE>(stopEventRaw);
    HANDLE hDir = ::CreateFileW(
        dir.c_str(),
        FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
        nullptr);
    if (hDir == INVALID_HANDLE_VALUE) {
        active_.store(false);
        return;
    }

    HANDLE ioEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ioEvent) {
        ::CloseHandle(hDir);
        active_.store(false);
        return;
    }
    std::vector<BYTE> buffer(16384);

    auto cancelAndDrainIo = [&](OVERLAPPED& ov) {
        if (::CancelIoEx(hDir, &ov) || ::GetLastError() != ERROR_NOT_FOUND) {
            DWORD ignored = 0;
            ::GetOverlappedResult(hDir, &ov, &ignored, TRUE);
        }
    };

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

        HANDLE handles[2] = {stopEvent, ioEvent};
        DWORD w = ::WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (w == WAIT_OBJECT_0) {
            cancelAndDrainIo(ov);
            break;
        }
        if (w == WAIT_OBJECT_0 + 1) {
            DWORD transferred = 0;
            // Trigger callback even when transferred == 0 (buffer overflow), since cb() performs a full rescan.
            if (::GetOverlappedResult(hDir, &ov, &transferred, FALSE)) {
                // Debounce slightly so Windows browser downloads finish flushing handles.
                if (::WaitForSingleObject(stopEvent, 300) == WAIT_OBJECT_0) {
                    break;
                }
                if (cb && active_.load()) cb();
            }
        } else {
            // WAIT_FAILED or unexpected wait status: cancel and wait for IRP completion before destroying ov/buffer.
            cancelAndDrainIo(ov);
            break;
        }
    }

    active_.store(false);
    ::CloseHandle(ioEvent);
    ::CloseHandle(hDir);
}

}  // namespace rpa::win
