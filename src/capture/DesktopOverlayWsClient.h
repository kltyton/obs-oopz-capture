#pragma once

#include "config/ConfigManager.h"
#include "core/MemberAudioHub.h"

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace oopz {

// Read-only client for the OOPZ desktop client's built-in overlay WebSocket
// (default ws://127.0.0.1:10274/). Zero memory inspection or process injection.
class DesktopOverlayWsClient {
public:
    using MembersCallback = std::function<void(bool inVoice, const std::vector<MemberInfo>&)>;

    DesktopOverlayWsClient(ConfigManager& config, MemberAudioHub& hub, MembersCallback onMembers);
    ~DesktopOverlayWsClient();

    void Start();
    void Stop();
    void Restart();

    // Exposed for unit tests
    static bool ParseMembersJson(const std::string& jsonText, bool& outInVoice,
                                 std::vector<MemberInfo>& outMembers);

    // Ensures OOPZ desktop local game_overlay has open_config="true" so 127.0.0.1:10274 streams
    // room members automatically. Returns true if any config file was changed from disabled -> enabled.
    static bool EnsureDesktopOverlayEnabled();
    static void HideDesktopOverlayWindowIfRunning();

private:
    void RunLoop();
    void RefreshLocalDesktopProfile();
    static std::string UrlEncode(const std::string& s);

    ConfigManager& config_;
    MemberAudioHub& hub_;
    MembersCallback onMembers_;

    std::atomic<bool> running_{false};
    std::atomic<bool> reconnectRequested_{false};
    std::thread thread_;
};

} // namespace oopz
