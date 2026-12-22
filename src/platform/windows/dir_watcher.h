#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace rpa::win {

// Watches a turn's isolated response artifacts directory using ReadDirectoryChangesW.
// Cleanly stoppable with zero leaked handles. Always pairs with manual rescan fallback.
class DirectoryWatcher {
public:
    using ChangeCallback = std::function<void()>;

    DirectoryWatcher() = default;
    ~DirectoryWatcher();
    DirectoryWatcher(const DirectoryWatcher&) = delete;
    DirectoryWatcher& operator=(const DirectoryWatcher&) = delete;

    void watch(const std::filesystem::path& dir, ChangeCallback cb);
    void stop();
    bool isActive() const { return active_.load(); }

private:
    void runLoop(std::filesystem::path dir, ChangeCallback cb, void* stopEvent);

    std::mutex lifecycleMu_;
    std::atomic<bool> active_{false};
    void* stopEvent_ = nullptr;
    std::thread worker_;
    std::filesystem::path currentDir_;
};

}  // namespace rpa::win
