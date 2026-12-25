#include "capture/DesktopOverlayWsClient.h"
#include "server/WsCodec.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <chrono>
#include <cstdio>
#include <nlohmann/json.hpp>
#include <sstream>

namespace oopz {

DesktopOverlayWsClient::DesktopOverlayWsClient(ConfigManager& config, MemberAudioHub& hub,
                                               MembersCallback onMembers)
    : config_(config), hub_(hub), onMembers_(std::move(onMembers)) {}

DesktopOverlayWsClient::~DesktopOverlayWsClient() {
    Stop();
}

void DesktopOverlayWsClient::Start() {
    if (running_.exchange(true)) return;
    thread_ = std::thread(&DesktopOverlayWsClient::RunLoop, this);
}

void DesktopOverlayWsClient::Stop() {
    if (!running_.exchange(false)) return;
    if (thread_.joinable()) {
        thread_.join();
    }
}

void DesktopOverlayWsClient::Restart() {
    reconnectRequested_.store(true);
}

std::string DesktopOverlayWsClient::UrlEncode(const std::string& s) {
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out.append(buf);
        }
    }
    return out;
}

bool DesktopOverlayWsClient::ParseMembersJson(const std::string& jsonText, bool& outInVoice,
                                              std::vector<MemberInfo>& outMembers) {
    try {
        auto j = nlohmann::json::parse(jsonText);
        if (!j.is_object()) return false;
        if (j.value("cmd", "") != "members") return false;

        outInVoice = j.value("voice", false);
        outMembers.clear();

        if (j.contains("members") && j["members"].is_array()) {
            int idx = 0;
            for (const auto& item : j["members"]) {
                ++idx;
                if (!item.is_object()) continue;
                std::string name = item.value("name", "");
                if (name.empty()) name = "OOPZ User " + std::to_string(idx);

                std::string rawId;
                if (item.contains("uid") && item["uid"].is_string()) rawId = item["uid"].get<std::string>();
                else if (item.contains("id") && item["id"].is_string()) rawId = item["id"].get<std::string>();
                if (rawId.empty()) rawId = "desktop_" + name;

                MemberInfo m;
                m.id = rawId;
                m.name = name;
                m.localAvatarPath = item.value("avatar", "");
                if (!m.localAvatarPath.empty()) {
                    m.avatarUrl = "/api/avatar?path=" + UrlEncode(m.localAvatarPath);
                }
                m.sourceKind = SourceKind::DesktopClient;
                m.talking = item.value("talking", false);
                m.muted = item.value("muted", false);
                m.active = true;
                outMembers.push_back(std::move(m));
            }
        }
        return true;
    } catch (...) {
        return false;
    }
}

void DesktopOverlayWsClient::RunLoop() {
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    while (running_.load()) {
        reconnectRequested_.store(false);
        const auto cfg = config_.Get();

        // Skip connecting when WebOnly mode is active
        if (cfg.captureMode == CaptureMode::WebOnly) {
            hub_.SetDesktopWsStatus(false, false, "");
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }

        const std::string host = cfg.desktopWsHost.empty() ? "127.0.0.1" : cfg.desktopWsHost;
        const uint16_t port = cfg.desktopWsPort == 0 ? kDefaultDesktopWsPort : cfg.desktopWsPort;

        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* res = nullptr;
        const std::string portStr = std::to_string(port);

        if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
            hub_.SetDesktopWsStatus(false, false, "无法解析桌面端覆盖层地址");
            std::this_thread::sleep_for(std::chrono::seconds(2));
            continue;
        }

        SOCKET sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (sock == INVALID_SOCKET) {
            freeaddrinfo(res);
            std::this_thread::sleep_for(std::chrono::seconds(2));
            continue;
        }

        DWORD tv = 2000;
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));

        if (connect(sock, res->ai_addr, static_cast<int>(res->ai_addrlen)) == SOCKET_ERROR) {
            freeaddrinfo(res);
            closesocket(sock);
            hub_.SetDesktopWsStatus(false, false, "未检测到 OOPZ 桌面端本地状态通道 (127.0.0.1:" + portStr + ")");
            for (int i = 0; i < 20 && running_.load() && !reconnectRequested_.load(); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            continue;
        }
        freeaddrinfo(res);

        // Perform RFC6455 client handshake
        const std::string key = WsCodec::GenerateClientKey();
        std::ostringstream req;
        req << "GET / HTTP/1.1\r\n"
            << "Host: " << host << ":" << port << "\r\n"
            << "Upgrade: websocket\r\n"
            << "Connection: Upgrade\r\n"
            << "Sec-WebSocket-Key: " << key << "\r\n"
            << "Sec-WebSocket-Version: 13\r\n"
            << "Origin: http://127.0.0.1\r\n\r\n";
        const std::string reqStr = req.str();
        if (send(sock, reqStr.data(), static_cast<int>(reqStr.size()), 0) <= 0) {
            closesocket(sock);
            std::this_thread::sleep_for(std::chrono::seconds(2));
            continue;
        }

        std::vector<uint8_t> buf;
        char tmp[4096];
        size_t hdrEnd = std::string::npos;
        while (running_.load() && buf.size() < 16384) {
            int n = recv(sock, tmp, sizeof(tmp), 0);
            if (n <= 0) break;
            buf.insert(buf.end(), tmp, tmp + n);
            std::string_view sv(reinterpret_cast<const char*>(buf.data()), buf.size());
            hdrEnd = sv.find("\r\n\r\n");
            if (hdrEnd != std::string_view::npos) break;
        }

        if (hdrEnd == std::string::npos) {
            closesocket(sock);
            std::this_thread::sleep_for(std::chrono::seconds(2));
            continue;
        }

        std::string respHdr(reinterpret_cast<const char*>(buf.data()), hdrEnd);
        if (respHdr.find(" 101 ") == std::string::npos) {
            closesocket(sock);
            hub_.SetDesktopWsStatus(false, false, "OOPZ 本地 WebSocket 握手被拒绝");
            std::this_thread::sleep_for(std::chrono::seconds(2));
            continue;
        }

        buf.erase(buf.begin(), buf.begin() + static_cast<ptrdiff_t>(hdrEnd + 4));
        hub_.SetDesktopWsStatus(true, false, "");

        DWORD readTimeout = 1000;
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&readTimeout), sizeof(readTimeout));

        while (running_.load() && !reconnectRequested_.load()) {
            while (!buf.empty()) {
                WsFrame frame;
                int consumed = WsCodec::TryDecodeFrame(buf.data(), buf.size(), frame, false);
                if (consumed == 0) break;
                if (consumed < 0) goto disconnect;
                buf.erase(buf.begin(), buf.begin() + consumed);

                if (frame.opcode == WsOpcode::Close) {
                    goto disconnect;
                } else if (frame.opcode == WsOpcode::Ping) {
                    auto pong = WsCodec::EncodeClientFrame(WsOpcode::Pong, frame.payload.data(), frame.payload.size());
                    send(sock, reinterpret_cast<const char*>(pong.data()), static_cast<int>(pong.size()), 0);
                } else if (frame.opcode == WsOpcode::Text) {
                    std::string text(reinterpret_cast<const char*>(frame.payload.data()), frame.payload.size());
                    bool inVoice = false;
                    std::vector<MemberInfo> members;
                    if (ParseMembersJson(text, inVoice, members)) {
                        hub_.SetDesktopWsStatus(true, inVoice, "");
                        hub_.UpsertDesktopMembers(members);
                        if (onMembers_) {
                            onMembers_(inVoice, members);
                        }
                    }
                }
            }

            int n = recv(sock, tmp, sizeof(tmp), 0);
            if (n > 0) {
                buf.insert(buf.end(), tmp, tmp + n);
            } else if (n == 0) {
                break;
            } else {
                int err = WSAGetLastError();
                // OOPZ desktop does not emit heartbeats; idle timeout means unchanged state.
                if (err == WSAETIMEDOUT) continue;
                break;
            }
        }

disconnect:
        closesocket(sock);
        hub_.SetDesktopWsStatus(false, false, "OOPZ 桌面端状态通道已断开，正在重试...");
        for (int i = 0; i < 15 && running_.load() && !reconnectRequested_.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

} // namespace oopz
