#pragma once

#include "core/relay_engine.h"
#include "platform/windows/dir_watcher.h"
#include "platform/windows/http_server.h"

#include <memory>
#include <string>

namespace rpa::app {

class ApiRouter {
public:
    explicit ApiRouter(RelayEngine& engine);
    ~ApiRouter();

    win::HttpResponse handle(const win::HttpRequest& req);

private:
    void watchActiveTurnArtifacts(const std::string& turnId);

    RelayEngine& engine_;
    win::DirectoryWatcher watcher_;
    std::string watchedTurnId_;
};

}  // namespace rpa::app
