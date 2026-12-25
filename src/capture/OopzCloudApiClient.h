#pragma once

#include "config/ConfigManager.h"
#include "core/MemberAudioHub.h"

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace oopz {

struct CloudLoginResult {
    bool ok = false;
    std::string personUid;
    std::string jwtToken;
    std::string deviceId;
    std::string displayName;
    std::string avatarUrl;
    std::string errorMessage;
};

// Optional OOPZ Cloud Account / Token API client implementing the Oopzbot-SDK HTTP + WS protocol.
// Uses Windows native WinHTTP (HTTP + WebSocket) and Windows CNG RSA/MD5 signing.
class OopzCloudApiClient {
public:
    OopzCloudApiClient(ConfigManager& config, MemberAudioHub& hub);
    ~OopzCloudApiClient();

    void Start();
    void Stop();
    void Restart();

    // Performs password login via POST /client/v1/login/v2/login and updates config on success.
    CloudLoginResult LoginWithPassword(const std::string& phone, const std::string& password);

    // Validates and persists direct Token + UID credentials and triggers immediate reconnect.
    CloudLoginResult ConnectWithToken(const std::string& jwtToken,
                                      const std::string& personUid,
                                      const std::string& deviceId,
                                      const std::string& privateKeyPem,
                                      const std::string& baseUrl);

    void ClearCredentials();

    // Pure URL helper exposed for unit testing
    static std::string ResolveWsUrlForBaseUrl(const std::string& baseUrl);

private:
    struct HttpResult {
        int statusCode = 0;
        std::string body;
        std::string error;
    };

    void RunLoop();
    void RunGatewayWsLoop(const PluginConfig& cfg, const std::vector<std::string>& areaIds);
    bool SyncVoiceRoomMembers(const PluginConfig& cfg, std::vector<std::string>& outAreaIds);

    HttpResult SendRawHttpsRequest(const std::string& method,
                                   const std::string& fullUrl,
                                   const std::string& bodyUtf8,
                                   const std::map<std::string, std::string>& headers) const;

    HttpResult SendSignedRequest(const PluginConfig& cfg,
                                 const std::string& method,
                                 const std::string& urlPathWithQuery,
                                 const std::string& bodyUtf8) const;

    ConfigManager& config_;
    MemberAudioHub& hub_;

    std::atomic<bool> running_{false};
    std::atomic<bool> reconnectRequested_{false};
    std::atomic<bool> refreshMembersNow_{false};
    std::thread thread_;

    struct CachedUser {
        std::string name;
        std::string avatar;
    };
    mutable std::mutex cacheMutex_;
    std::map<std::string, CachedUser> userCache_;
};

} // namespace oopz
