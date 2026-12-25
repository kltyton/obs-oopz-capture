#pragma once

#include "config/ConfigManager.h"
#include "core/MemberAudioHub.h"
#include "server/WsCodec.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace oopz {

struct ProcessInfoItem {
    uint32_t pid = 0;
    std::string name;
};

struct LocalServerCallbacks {
    std::function<void(bool enable)> onToggleMock;
    std::function<bool(bool start)> onToggleManualRecording;
    std::function<std::vector<ProcessInfoItem>()> onListProcesses;
    std::function<void(const std::string& path)> onOpenFolder;
    std::function<void()> onRestartDesktopCapture;
};

class LocalServer {
public:
    LocalServer(ConfigManager& config, MemberAudioHub& hub,
                std::filesystem::path dataRootDir,
                LocalServerCallbacks callbacks);
    ~LocalServer();

    bool Start(uint16_t port);
    void Stop();
    uint16_t BoundPort() const { return boundPort_.load(); }
    bool IsRunning() const { return running_.load(); }

private:
    struct WsClient;

    void AcceptLoop();
    void BroadcastLoop();
    void HandleConnection(uintptr_t clientSock);

    void HandleHttpRequest(uintptr_t sock, const std::string& method,
                           const std::string& rawTarget,
                           const std::map<std::string, std::string>& headers,
                           const std::string& body);
    void HandleWebSocket(uintptr_t sock, const std::string& path,
                         const std::string& origin,
                         const std::string& wsKey,
                         const std::vector<uint8_t>& leftover);

    void HandleWebBridgeText(const std::string& jsonText);
    void HandleWebBridgeBinary(const std::vector<uint8_t>& payload);

    static bool SendAll(uintptr_t sock, const void* data, size_t len);
    static void SendHttpResponse(uintptr_t sock, int status, const std::string& statusText,
                                 const std::string& contentType, const std::string& body,
                                 const std::string& extraHeaders = "");
    std::string BuildStatusPayloadJson() const;
    std::string BuildOverlayPayloadJson() const;
    bool IsAllowedAvatarPath(const std::filesystem::path& p) const;

    ConfigManager& config_;
    MemberAudioHub& hub_;
    std::filesystem::path dataRootDir_;
    LocalServerCallbacks callbacks_;

    std::atomic<bool> running_{false};
    std::atomic<uint16_t> boundPort_{0};
    uintptr_t listenSock_ = ~static_cast<uintptr_t>(0);

    std::thread acceptThread_;
    std::thread broadcastThread_;

    std::mutex wsClientsMutex_;
    std::vector<std::shared_ptr<WsClient>> uiClients_;
    std::vector<std::shared_ptr<WsClient>> overlayClients_;
    std::atomic<int> webBridgeClientCount_{0};
};

} // namespace oopz
