#pragma once

#include "core/MemberAudioHub.h"
#include "server/WebBridgeServer.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace oopz {

enum class WebLaunchProfile : int {
    MainWeb = 0,   // Plan 1: user's primary OOPZ account in standalone app window
    Companion = 1  // Plan 2: separate companion account profile running alongside OOPZ Desktop
};

// Launches system Microsoft Edge / Chrome in standalone app-window mode for https://web.oopz.cn
// using an isolated persistent profile (remembers login) and injects the per-speaker audio
// capture bridge (Agora Iris + TRTC + WebRTC) over local Chrome DevTools Protocol (CDP).
class WebAppLauncher {
public:
    WebAppLauncher(MemberAudioHub& hub, WebBridgeServer& bridgeServer);
    ~WebAppLauncher();

    bool Launch(WebLaunchProfile profile = WebLaunchProfile::MainWeb, bool startMinimized = false);
    void Stop();
    bool IsRunning() const;
    WebLaunchProfile ActiveProfile() const { return activeProfile_.load(); }
    std::string GetLastError() const;

    static std::wstring FindInstalledChromiumBrowser();

private:
    void MonitorAndInjectLoop(uint16_t cdpPort);
    bool MaintainCdpSession(const std::string& wsPath, uint16_t cdpPort,
                            const std::string& jsCode, bool& hasReloadedOnce);
    std::string BuildEmbeddedCaptureScript(uint16_t bridgePort) const;
    static uint16_t PickFreeLocalPort();
    static bool HttpGetLocal(uint16_t port, const std::string& path, std::string& outBody);

    MemberAudioHub& hub_;
    WebBridgeServer& bridgeServer_;

    std::atomic<bool> running_{false};
    std::atomic<uint32_t> browserPid_{0};
    std::atomic<WebLaunchProfile> activeProfile_{WebLaunchProfile::MainWeb};
    std::thread monitorThread_;
    mutable std::mutex errMutex_;
    std::string lastError_;
};

} // namespace oopz
