#include "capture/DesktopOverlayWsClient.h"
#include "server/WsCodec.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <tlhelp32.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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
                m.avatarUrl = m.localAvatarPath;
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

namespace {

bool IsHex32(const std::string& s) {
    if (s.size() != 32) return false;
    for (char c : s) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!ok) return false;
    }
    return true;
}

bool UpdateGameOverlayFile(const std::filesystem::path& overlayPath) {
    std::error_code ec;
    nlohmann::json j = nlohmann::json::object();
    if (std::filesystem::is_regular_file(overlayPath, ec)) {
        try {
            std::ifstream ifs(overlayPath, std::ios::binary);
            if (ifs) {
                auto parsed = nlohmann::json::parse(ifs);
                if (parsed.is_object()) j = std::move(parsed);
            }
        } catch (...) {
            j = nlohmann::json::object();
        }
    }

    const std::string curOpen = j.contains("open_config") && j["open_config"].is_string()
                                    ? j["open_config"].get<std::string>()
                                    : "";
    if (curOpen == "true") {
        return false; // Already enabled
    }

    if (!j.contains("config_config") || !j["config_config"].is_string()) {
        j["config_config"] = "";
    }
    j["open_config"] = "true";
    if (!j.contains("show_all_user_config") || !j["show_all_user_config"].is_string()) {
        j["show_all_user_config"] = "true";
    }

    try {
        auto tmpPath = overlayPath;
        tmpPath += L".obs_oopz.tmp";
        {
            std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
            if (!ofs) return false;
            ofs << j.dump();
            ofs.flush();
            if (!ofs) return false;
        }
        std::filesystem::rename(tmpPath, overlayPath, ec);
        if (ec) {
            std::filesystem::copy_file(tmpPath, overlayPath,
                std::filesystem::copy_options::overwrite_existing, ec);
            std::filesystem::remove(tmpPath, ec);
            if (ec) return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

BOOL CALLBACK HideOverlayWindowEnum(HWND hwnd, LPARAM lParam) {
    const DWORD targetPid = static_cast<DWORD>(lParam);
    DWORD winPid = 0;
    GetWindowThreadProcessId(hwnd, &winPid);
    if (winPid == targetPid && IsWindowVisible(hwnd)) {
        RECT r{};
        if (GetWindowRect(hwnd, &r)) {
            if (std::abs(r.left) < 28000 && std::abs(r.top) < 28000) {
                SetWindowPos(hwnd, nullptr, -32000, -32000, 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
    }
    return TRUE;
}

} // namespace

bool DesktopOverlayWsClient::EnsureDesktopOverlayEnabled() {
    bool changedAny = false;
    std::vector<std::filesystem::path> roots;
    if (const char* appData = std::getenv("APPDATA"); appData && *appData) {
        roots.push_back(Utf8ToPath(appData) / "oopz");
    }
    if (const char* localApp = std::getenv("LOCALAPPDATA"); localApp && *localApp) {
        roots.push_back(Utf8ToPath(localApp) / "oopz" / "sandbox");
    }

    std::error_code ec;
    for (const auto& root : roots) {
        if (!std::filesystem::is_directory(root, ec)) continue;
        for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
            if (!entry.is_directory(ec)) continue;
            const std::string dirName = PathToUtf8(entry.path().filename());
            if (!IsHex32(dirName)) continue;
            if (UpdateGameOverlayFile(entry.path() / "game_overlay")) {
                changedAny = true;
            }
        }
    }
    return changedAny;
}

void DesktopOverlayWsClient::HideDesktopOverlayWindowIfRunning() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"oopz-overlay2.exe") == 0) {
                EnumWindows(HideOverlayWindowEnum, static_cast<LPARAM>(pe.th32ProcessID));
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
}

void DesktopOverlayWsClient::RefreshLocalDesktopProfile() {
    const char* appData = std::getenv("APPDATA");
    if (!appData || !*appData) return;

    const std::filesystem::path oopzRoot = Utf8ToPath(appData) / "oopz";
    std::error_code ec;
    if (!std::filesystem::exists(oopzRoot, ec) || !std::filesystem::is_directory(oopzRoot, ec)) {
        return;
    }

    std::filesystem::path bestAccountDir;
    std::filesystem::file_time_type bestTime{};
    bool foundAny = false;

    for (const auto& entry : std::filesystem::directory_iterator(oopzRoot, ec)) {
        if (!entry.is_directory(ec)) continue;
        const auto profileFile = entry.path() / "user_detail_cache_key" / "user_detail_cache_key";
        if (!std::filesystem::is_regular_file(profileFile, ec)) continue;
        const auto ft = std::filesystem::last_write_time(profileFile, ec);
        if (!ec && (!foundAny || ft > bestTime)) {
            bestTime = ft;
            bestAccountDir = entry.path();
            foundAny = true;
        }
    }

    if (!foundAny) return;

    // Read only public display fields (uid, name, avatar)
    try {
        const auto profileFile = bestAccountDir / "user_detail_cache_key" / "user_detail_cache_key";
        std::ifstream ifs(profileFile, std::ios::binary);
        if (ifs) {
            auto outer = nlohmann::json::parse(ifs);
            if (outer.is_object() && outer.contains("user_detail_cache_key") &&
                outer["user_detail_cache_key"].is_string()) {
                auto inner = nlohmann::json::parse(outer["user_detail_cache_key"].get<std::string>());
                if (inner.is_object() && inner.contains("data") && inner["data"].is_object()) {
                    const auto& d = inner["data"];
                    const std::string uid = d.value("uid", "");
                    std::string pid;
                    if (d.contains("pid")) {
                        if (d["pid"].is_string()) pid = d["pid"].get<std::string>();
                        else if (d["pid"].is_number_integer()) pid = std::to_string(d["pid"].get<int64_t>());
                    }
                    const std::string name = d.value("name", "");
                    const std::string avatar = d.value("avatar", "");
                    if (!uid.empty() || !pid.empty() || !name.empty() || !avatar.empty()) {
                        std::vector<std::string> aliases;
                        if (!pid.empty()) aliases.push_back(pid);
                        hub_.SetAutoDetectedSelfProfile(uid, name, avatar, "", aliases);
                    }
                }
            }
        }
    } catch (...) {
    }

    // Check whether OOPZ desktop is currently inside a voice room
    try {
        const auto roomFile = bestAccountDir / "voiceRoomEnterStateScope" / "voiceRoomEnterStateKey";
        if (std::filesystem::is_regular_file(roomFile, ec)) {
            std::ifstream ifs(roomFile, std::ios::binary);
            if (ifs) {
                auto rj = nlohmann::json::parse(ifs);
                if (rj.is_object() && rj.contains("voiceRoomEntered") && rj["voiceRoomEntered"].is_boolean()) {
                    hub_.SetDesktopLocalVoiceState(rj["voiceRoomEntered"].get<bool>());
                }
            }
        }
    } catch (...) {
    }
}

void DesktopOverlayWsClient::RunLoop() {
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    if (config_.Get().autoEnableDesktopOverlay) {
        if (EnsureDesktopOverlayEnabled()) {
            hub_.SetDesktopOverlayPendingRestart(true);
        }
    }
    if (config_.Get().autoHideDesktopOverlay) {
        HideDesktopOverlayWindowIfRunning();
    }

    RefreshLocalDesktopProfile();
    auto lastProfileScan = std::chrono::steady_clock::now();
    bool webOnlyDisconnectedSent = false;

    while (running_.load()) {
        reconnectRequested_.store(false);
        const auto cfg = config_.Get();
        const auto nowTp = std::chrono::steady_clock::now();
        if (nowTp - lastProfileScan >= std::chrono::seconds(4)) {
            if (cfg.autoEnableDesktopOverlay && EnsureDesktopOverlayEnabled()) {
                hub_.SetDesktopOverlayPendingRestart(true);
            }
            if (cfg.autoHideDesktopOverlay) {
                HideDesktopOverlayWindowIfRunning();
            }
            RefreshLocalDesktopProfile();
            lastProfileScan = nowTp;
        }

        // Skip connecting when WebOnly mode is active
        if (cfg.captureMode == CaptureMode::WebOnly) {
            if (!webOnlyDisconnectedSent) {
                hub_.SetDesktopWsStatus(false, false, "");
                webOnlyDisconnectedSent = true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }
        webOnlyDisconnectedSent = false;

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
                        hub_.SetDesktopWsStatus(true, inVoice, "", true);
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
                if (err == WSAETIMEDOUT) {
                    const auto t = std::chrono::steady_clock::now();
                    if (t - lastProfileScan >= std::chrono::seconds(4)) {
                        const auto latestCfg = config_.Get();
                        if (latestCfg.autoHideDesktopOverlay) {
                            HideDesktopOverlayWindowIfRunning();
                        }
                        RefreshLocalDesktopProfile();
                        lastProfileScan = t;
                    }
                    continue;
                }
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
