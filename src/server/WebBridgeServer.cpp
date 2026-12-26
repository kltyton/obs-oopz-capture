#include "server/WebBridgeServer.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <nlohmann/json.hpp>
#include <sstream>

namespace oopz {

namespace {

std::string ToLower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string Trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

bool IsAllowedOrigin(const std::string& origin) {
    if (origin.empty()) return true;
    const std::string o = ToLower(origin);
    return o == "https://web.oopz.cn" ||
           o == "https://oopz.cn" ||
           (o.rfind("https://", 0) == 0 && o.find(".oopz.cn") != std::string::npos);
}

} // namespace

WebBridgeServer::WebBridgeServer(ConfigManager& config, MemberAudioHub& hub)
    : config_(config), hub_(hub) {}

WebBridgeServer::~WebBridgeServer() {
    Stop();
}

bool WebBridgeServer::Start(uint16_t preferredPort) {
    if (running_.exchange(true)) return true;

    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        running_.store(false);
        return false;
    }

    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(preferredPort);

    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        addr.sin_port = 0;
        if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
            closesocket(s);
            running_.store(false);
            return false;
        }
    }

    int addrLen = sizeof(addr);
    if (getsockname(s, reinterpret_cast<sockaddr*>(&addr), &addrLen) == 0) {
        boundPort_.store(ntohs(addr.sin_port));
    }

    if (listen(s, SOMAXCONN) == SOCKET_ERROR) {
        closesocket(s);
        running_.store(false);
        return false;
    }

    listenSock_ = static_cast<uintptr_t>(s);
    acceptThread_ = std::thread(&WebBridgeServer::AcceptLoop, this);
    return true;
}

void WebBridgeServer::Stop() {
    if (!running_.exchange(false)) return;
    if (listenSock_ != ~static_cast<uintptr_t>(0)) {
        closesocket(static_cast<SOCKET>(listenSock_));
        listenSock_ = ~static_cast<uintptr_t>(0);
    }
    if (acceptThread_.joinable()) {
        acceptThread_.join();
    }
}

bool WebBridgeServer::SendAll(uintptr_t sock, const void* data, size_t len) {
    const auto* ptr = static_cast<const char*>(data);
    size_t sent = 0;
    while (sent < len) {
        int n = send(static_cast<SOCKET>(sock), ptr + sent, static_cast<int>(len - sent), 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

void WebBridgeServer::AcceptLoop() {
    while (running_.load()) {
        SOCKET client = accept(static_cast<SOCKET>(listenSock_), nullptr, nullptr);
        if (client == INVALID_SOCKET) {
            if (!running_.load()) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }
        int nodelay = 1;
        setsockopt(client, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));

        std::thread([this, sock = static_cast<uintptr_t>(client)]() {
            HandleConnection(sock);
        }).detach();
    }
}

void WebBridgeServer::HandleConnection(uintptr_t clientSock) {
    SOCKET sock = static_cast<SOCKET>(clientSock);
    DWORD timeoutMs = 4000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    std::vector<uint8_t> raw;
    raw.reserve(4096);
    char tmp[16384];
    size_t headerEnd = std::string::npos;

    while (raw.size() < 32 * 1024) {
        int n = recv(sock, tmp, sizeof(tmp), 0);
        if (n <= 0) {
            closesocket(sock);
            return;
        }
        raw.insert(raw.end(), tmp, tmp + n);
        std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());
        headerEnd = sv.find("\r\n\r\n");
        if (headerEnd != std::string_view::npos) break;
    }

    if (headerEnd == std::string::npos) {
        closesocket(sock);
        return;
    }

    std::string headerStr(reinterpret_cast<const char*>(raw.data()), headerEnd);
    std::vector<uint8_t> buf(raw.begin() + static_cast<ptrdiff_t>(headerEnd + 4), raw.end());

    std::istringstream iss(headerStr);
    std::string reqLine;
    std::getline(iss, reqLine);

    std::map<std::string, std::string> headers;
    std::string line;
    while (std::getline(iss, line)) {
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        headers[ToLower(Trim(line.substr(0, colon)))] = Trim(line.substr(colon + 1));
    }

    if (ToLower(headers["upgrade"]) != "websocket" || headers["sec-websocket-key"].empty() ||
        !IsAllowedOrigin(headers["origin"])) {
        const std::string resp = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        SendAll(clientSock, resp.data(), resp.size());
        closesocket(sock);
        return;
    }

    const std::string acceptKey = WsCodec::ComputeAcceptKey(headers["sec-websocket-key"]);
    std::ostringstream oss;
    oss << "HTTP/1.1 101 Switching Protocols\r\n"
        << "Upgrade: websocket\r\n"
        << "Connection: Upgrade\r\n"
        << "Sec-WebSocket-Accept: " << acceptKey << "\r\n\r\n";
    const std::string hs = oss.str();
    if (!SendAll(clientSock, hs.data(), hs.size())) {
        closesocket(sock);
        return;
    }

    clientCount_.fetch_add(1);
    hub_.SetWebBridgeStatus(true, false, "", 0);

    auto sendBridgeConfig = [&]() {
        const auto cfg = config_.Get();
        const bool isCompanion = (cfg.captureMode == CaptureMode::CompanionWebDesktop);
        const auto cfgFrame = WsCodec::EncodeServerText(nlohmann::json{
            {"type", "bridge_config"},
            {"muteOriginalPage", isCompanion ? true : cfg.webMuteOriginalPage},
            {"companionMode", isCompanion},
        }.dump());
        SendAll(clientSock, cfgFrame.data(), cfgFrame.size());
    };
    sendBridgeConfig();
    CaptureMode lastSentMode = config_.Get().captureMode;
    bool lastSentMute = config_.Get().webMuteOriginalPage;

    DWORD readTimeout = 1000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&readTimeout), sizeof(readTimeout));

    std::vector<uint8_t> fragBuf;
    WsOpcode fragOpcode = WsOpcode::Text;
    bool inFrag = false;

    while (running_.load()) {
        while (!buf.empty()) {
            WsFrame frame;
            int consumed = WsCodec::TryDecodeFrame(buf.data(), buf.size(), frame, true);
            if (consumed == 0) break;
            if (consumed < 0) goto disconnect;
            buf.erase(buf.begin(), buf.begin() + consumed);

            if (frame.opcode == WsOpcode::Close) {
                auto cf = WsCodec::EncodeServerFrame(WsOpcode::Close, nullptr, 0);
                SendAll(clientSock, cf.data(), cf.size());
                goto disconnect;
            }
            if (frame.opcode == WsOpcode::Ping) {
                auto pf = WsCodec::EncodeServerFrame(WsOpcode::Pong, frame.payload.data(), frame.payload.size());
                SendAll(clientSock, pf.data(), pf.size());
                continue;
            }
            if (frame.opcode == WsOpcode::Pong) continue;

            if (frame.opcode != WsOpcode::Continuation) {
                fragOpcode = frame.opcode;
                fragBuf = std::move(frame.payload);
                inFrag = !frame.fin;
            } else if (inFrag) {
                fragBuf.insert(fragBuf.end(), frame.payload.begin(), frame.payload.end());
                if (frame.fin) inFrag = false;
            }

            if (!inFrag) {
                if (fragOpcode == WsOpcode::Binary) {
                    HandleWebBridgeBinary(fragBuf);
                } else if (fragOpcode == WsOpcode::Text) {
                    std::string txt(reinterpret_cast<const char*>(fragBuf.data()), fragBuf.size());
                    HandleWebBridgeText(txt);
                }
                fragBuf.clear();
            }
        }

        int n = recv(sock, tmp, sizeof(tmp), 0);
        if (n > 0) {
            buf.insert(buf.end(), tmp, tmp + n);
        } else if (n == 0) {
            break;
        } else {
            if (WSAGetLastError() == WSAETIMEDOUT) {
                const auto curCfg = config_.Get();
                if (curCfg.captureMode != lastSentMode || curCfg.webMuteOriginalPage != lastSentMute) {
                    sendBridgeConfig();
                    lastSentMode = curCfg.captureMode;
                    lastSentMute = curCfg.webMuteOriginalPage;
                }
                continue;
            }
            break;
        }
    }

disconnect:
    closesocket(sock);
    if (clientCount_.fetch_sub(1) <= 1) {
        hub_.SetWebBridgeStatus(false, false, "", 0);
    }
}

void WebBridgeServer::HandleWebBridgeText(const std::string& jsonText) {
    try {
        auto j = nlohmann::json::parse(jsonText);
        if (j.value("type", "") != "state") return;

        const bool inVoice = j.value("inVoice", false);
        const std::string channelName = j.value("channelName", "");
        const std::string selfUid = j.value("selfUid", "");
        const std::string selfPid = j.value("selfPid", "");
        const std::string selfName = j.value("selfName", "");
        const std::string selfAvatar = j.value("selfAvatar", "");
        const bool isCompanion = (config_.Get().captureMode == CaptureMode::CompanionWebDesktop);

        // In Companion mode, the companion account is NOT the main user (do NOT overwrite main user's self profile!)
        if (!isCompanion && (!selfUid.empty() || !selfPid.empty() || !selfName.empty() || !selfAvatar.empty())) {
            std::vector<std::string> selfAliases;
            if (!selfPid.empty()) selfAliases.push_back(selfPid);
            hub_.SetAutoDetectedSelfProfile(selfUid, selfName, selfAvatar, "", selfAliases);
        }

        std::vector<MemberInfo> members;
        std::map<uint16_t, std::string> slotMap;

        if (j.contains("tracks") && j["tracks"].is_array()) {
            for (const auto& t : j["tracks"]) {
                if (!t.is_object()) continue;
                const uint16_t slot = static_cast<uint16_t>(t.value("slot", 0));
                std::string uid = t.value("uid", "");
                std::string name = t.value("name", "");
                const bool muted = t.value("muted", false);
                const bool talking = t.value("talking", false);

                // Defense-in-depth: ignore unresolved muted placeholder tracks (no real UID and muted)
                const bool isPlaceholderUid = uid.empty() ||
                                              uid.rfind("slot_", 0) == 0 ||
                                              uid.rfind("web_slot_", 0) == 0;
                if (isPlaceholderUid && muted && !talking) {
                    continue;
                }

                if (uid.empty()) uid = "web_slot_" + std::to_string(slot);
                if (name.empty()) name = "OOPZ 好友 " + std::to_string(slot);

                MemberInfo m;
                m.id = uid;
                m.name = name;
                m.avatarUrl = t.value("avatar", "");
                m.sourceKind = SourceKind::WebBridge;
                m.talking = talking;
                m.muted = muted;
                if (t.contains("aliases") && t["aliases"].is_array()) {
                    for (const auto& a : t["aliases"]) {
                        if (a.is_string()) {
                            std::string s = a.get<std::string>();
                            if (!s.empty()) m.aliases.push_back(std::move(s));
                        }
                    }
                }

                auto matchesIdOrAlias = [&](const std::string& target) -> bool {
                    if (target.empty()) return false;
                    if (uid == target) return true;
                    for (const auto& a : m.aliases) {
                        if (a == target) return true;
                    }
                    return false;
                };

                // In Companion mode: exclude the companion's own account if echoed, AND let MemberAudioHub
                // match the main desktop user via IsSelfMatchLocked so main user isn't duplicated as a remote track!
                if (isCompanion) {
                    if (matchesIdOrAlias(selfUid) || matchesIdOrAlias(selfPid) ||
                        (!selfName.empty() && name == selfName)) {
                        continue;
                    }
                    bool isMainSelf = hub_.IsSelfMember(uid, name);
                    if (!isMainSelf) {
                        for (const auto& a : m.aliases) {
                            if (hub_.IsSelfMember(a, "")) {
                                isMainSelf = true;
                                break;
                            }
                        }
                    }
                    m.isSelf = isMainSelf;
                } else {
                    m.isSelf = matchesIdOrAlias(selfUid) || matchesIdOrAlias(selfPid) ||
                               (!selfName.empty() && name == selfName);
                }
                m.active = true;

                if (slot > 0) slotMap[slot] = uid;
                members.push_back(std::move(m));
            }
        }

        hub_.SetWebBridgeStatus(true, inVoice, channelName, static_cast<int>(slotMap.size()));
        hub_.UpsertWebTracks(members, slotMap);
    } catch (...) {
    }
}

void WebBridgeServer::HandleWebBridgeBinary(const std::vector<uint8_t>& payload) {
    Ooc1AudioFrame frame;
    if (!WsCodec::ParseOoc1Packet(payload.data(), payload.size(), frame)) return;
    hub_.PushWebAudioFrame(frame.trackSlot, frame.samples.data(), frame.frameCount,
                           frame.sampleRate, frame.channels, NowSteadyNs());
}

} // namespace oopz
