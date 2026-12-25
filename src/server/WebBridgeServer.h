#pragma once

#include "config/ConfigManager.h"
#include "core/MemberAudioHub.h"
#include "server/WsCodec.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

namespace oopz {

// Minimal local-only WebSocket receiver for per-speaker PCM frames (OOC1) and member state
// pushed from the managed OOPZ web window. Serves NO HTML pages.
class WebBridgeServer {
public:
    WebBridgeServer(ConfigManager& config, MemberAudioHub& hub);
    ~WebBridgeServer();

    bool Start(uint16_t preferredPort = 0);
    void Stop();

    uint16_t BoundPort() const { return boundPort_.load(); }
    bool IsRunning() const { return running_.load(); }

private:
    void AcceptLoop();
    void HandleConnection(uintptr_t clientSock);
    void HandleWebBridgeText(const std::string& jsonText);
    void HandleWebBridgeBinary(const std::vector<uint8_t>& payload);
    static bool SendAll(uintptr_t sock, const void* data, size_t len);

    ConfigManager& config_;
    MemberAudioHub& hub_;

    std::atomic<bool> running_{false};
    std::atomic<uint16_t> boundPort_{0};
    uintptr_t listenSock_ = ~static_cast<uintptr_t>(0);
    std::thread acceptThread_;
    std::atomic<int> clientCount_{0};
};

} // namespace oopz
