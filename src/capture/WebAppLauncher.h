#pragma once

#include "core/MemberAudioHub.h"
#include "server/WebBridgeServer.h"

#include <atomic>
#include <cstdint>
#include <set>
#include <string>
#include <thread>

namespace oopz {

// Launches system Microsoft Edge / Chrome in standalone app-window mode for https://web.oopz.cn
// using a dedicated profile (remembers login) and automatically injects the per-speaker audio
// capture bridge over local Chrome DevTools Protocol (CDP). Requires NO browser extensions or Tampermonkey.
class WebAppLauncher {
public:
    WebAppLauncher(MemberAudioHub& hub, WebBridgeServer& bridgeServer);
    ~WebAppLauncher();

    bool Launch();
    void Stop();
    bool IsRunning() const;
    std::string GetLastError() const;

    static std::wstring FindInstalledChromiumBrowser();

private:
    void MonitorAndInjectLoop(uint16_t cdpPort);
    bool InjectIntoTarget(const std::string& wsPath, uint16_t cdpPort, const std::string& jsCode);
    std::string BuildEmbeddedCaptureScript(uint16_t bridgePort) const;
    static uint16_t PickFreeLocalPort();
    static bool HttpGetLocal(uint16_t port, const std::string& path, std::string& outBody);

    MemberAudioHub& hub_;
    WebBridgeServer& bridgeServer_;

    std::atomic<bool> running_{false};
    std::atomic<uint32_t> browserPid_{0};
    std::thread monitorThread_;
    mutable std::mutex errMutex_;
    std::string lastError_;
};

} // namespace oopz
