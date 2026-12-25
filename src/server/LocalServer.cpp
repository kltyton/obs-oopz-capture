#include "server/LocalServer.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

namespace oopz {

struct LocalServer::WsClient {
    SOCKET sock = INVALID_SOCKET;
    std::mutex sendMutex;
    std::atomic<bool> alive{true};
};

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

std::string UrlDecode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int hi = hex(in[i + 1]);
            int lo = hex(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        } else if (in[i] == '+') {
            out.push_back(' ');
            continue;
        }
        out.push_back(in[i]);
    }
    return out;
}

std::string GetQueryParam(const std::string& query, const std::string& key) {
    size_t pos = 0;
    while (pos < query.size()) {
        size_t amp = query.find('&', pos);
        if (amp == std::string::npos) amp = query.size();
        std::string pair = query.substr(pos, amp - pos);
        size_t eq = pair.find('=');
        if (eq != std::string::npos && pair.substr(0, eq) == key) {
            return UrlDecode(pair.substr(eq + 1));
        }
        pos = amp + 1;
    }
    return {};
}

std::string GuessMimeType(const std::filesystem::path& p) {
    const std::string ext = ToLower(p.extension().string());
    if (ext == ".html") return "text/html; charset=utf-8";
    if (ext == ".js") return "application/javascript; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".json") return "application/json; charset=utf-8";
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".webp") return "image/webp";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".ico") return "image/x-icon";
    return "application/octet-stream";
}

bool ReadFileToString(const std::filesystem::path& p, std::string& out) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return false;
    std::ostringstream ss;
    ss << ifs.rdbuf();
    out = ss.str();
    return true;
}

bool IsAllowedWebBridgeOrigin(const std::string& origin) {
    if (origin.empty()) return true; // Local testing / non-browser clients
    const std::string o = ToLower(origin);
    return o == "https://web.oopz.cn" ||
           o == "https://oopz.cn" ||
           o.rfind("https://", 0) == 0 && o.find(".oopz.cn") != std::string::npos ||
           o.rfind("chrome-extension://", 0) == 0 ||
           o.rfind("edge-extension://", 0) == 0 ||
           o.rfind("http://127.0.0.1", 0) == 0 ||
           o.rfind("http://localhost", 0) == 0;
}

} // namespace

LocalServer::LocalServer(ConfigManager& config, MemberAudioHub& hub,
                         std::filesystem::path dataRootDir,
                         LocalServerCallbacks callbacks)
    : config_(config),
      hub_(hub),
      dataRootDir_(std::move(dataRootDir)),
      callbacks_(std::move(callbacks)) {}

LocalServer::~LocalServer() {
    Stop();
}

bool LocalServer::Start(uint16_t port) {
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
    addr.sin_port = htons(port);

    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        // Fallback to ephemeral port if preferred port is occupied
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
    acceptThread_ = std::thread(&LocalServer::AcceptLoop, this);
    broadcastThread_ = std::thread(&LocalServer::BroadcastLoop, this);
    return true;
}

void LocalServer::Stop() {
    if (!running_.exchange(false)) return;

    if (listenSock_ != ~static_cast<uintptr_t>(0)) {
        closesocket(static_cast<SOCKET>(listenSock_));
        listenSock_ = ~static_cast<uintptr_t>(0);
    }

    {
        std::lock_guard<std::mutex> lock(wsClientsMutex_);
        for (auto& c : uiClients_) {
            c->alive.store(false);
            shutdown(c->sock, SD_BOTH);
        }
        for (auto& c : overlayClients_) {
            c->alive.store(false);
            shutdown(c->sock, SD_BOTH);
        }
        uiClients_.clear();
        overlayClients_.clear();
    }

    if (acceptThread_.joinable()) acceptThread_.join();
    if (broadcastThread_.joinable()) broadcastThread_.join();
}

void LocalServer::AcceptLoop() {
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

void LocalServer::BroadcastLoop() {
    while (running_.load()) {
        hub_.DecayLevels();

        std::vector<std::shared_ptr<WsClient>> uiCopy;
        std::vector<std::shared_ptr<WsClient>> ovCopy;
        {
            std::lock_guard<std::mutex> lock(wsClientsMutex_);
            uiClients_.erase(std::remove_if(uiClients_.begin(), uiClients_.end(),
                [](const auto& c) { return !c->alive.load(); }), uiClients_.end());
            overlayClients_.erase(std::remove_if(overlayClients_.begin(), overlayClients_.end(),
                [](const auto& c) { return !c->alive.load(); }), overlayClients_.end());
            uiCopy = uiClients_;
            ovCopy = overlayClients_;
        }

        if (!uiCopy.empty()) {
            const auto frame = WsCodec::EncodeServerText(BuildStatusPayloadJson());
            for (auto& c : uiCopy) {
                std::lock_guard<std::mutex> sl(c->sendMutex);
                if (!SendAll(static_cast<uintptr_t>(c->sock), frame.data(), frame.size())) {
                    c->alive.store(false);
                }
            }
        }

        if (!ovCopy.empty()) {
            const auto frame = WsCodec::EncodeServerText(BuildOverlayPayloadJson());
            for (auto& c : ovCopy) {
                std::lock_guard<std::mutex> sl(c->sendMutex);
                if (!SendAll(static_cast<uintptr_t>(c->sock), frame.data(), frame.size())) {
                    c->alive.store(false);
                }
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(50)); // 20Hz live UI & VU
    }
}

bool LocalServer::SendAll(uintptr_t sock, const void* data, size_t len) {
    const auto* ptr = static_cast<const char*>(data);
    size_t sent = 0;
    while (sent < len) {
        int n = send(static_cast<SOCKET>(sock), ptr + sent, static_cast<int>(len - sent), 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

void LocalServer::SendHttpResponse(uintptr_t sock, int status, const std::string& statusText,
                                   const std::string& contentType, const std::string& body,
                                   const std::string& extraHeaders) {
    std::ostringstream oss;
    oss << "HTTP/1.1 " << status << " " << statusText << "\r\n"
        << "Content-Type: " << contentType << "\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Cache-Control: no-store, no-cache, must-revalidate\r\n"
        << "Access-Control-Allow-Origin: *\r\n"
        << "Connection: close\r\n"
        << extraHeaders
        << "\r\n";
    const std::string hdr = oss.str();
    SendAll(sock, hdr.data(), hdr.size());
    if (!body.empty()) {
        SendAll(sock, body.data(), body.size());
    }
}

void LocalServer::HandleConnection(uintptr_t clientSock) {
    SOCKET sock = static_cast<SOCKET>(clientSock);
    DWORD timeoutMs = 5000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    std::vector<uint8_t> raw;
    raw.reserve(4096);
    char tmp[4096];
    size_t headerEnd = std::string::npos;

    while (raw.size() < 64 * 1024) {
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
    std::vector<uint8_t> bodyBytes(raw.begin() + static_cast<ptrdiff_t>(headerEnd + 4), raw.end());

    std::istringstream iss(headerStr);
    std::string requestLine;
    std::getline(iss, requestLine);
    requestLine = Trim(requestLine);

    std::string method, target;
    {
        std::istringstream rl(requestLine);
        rl >> method >> target;
    }

    std::map<std::string, std::string> headers;
    std::string line;
    while (std::getline(iss, line)) {
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        headers[ToLower(Trim(line.substr(0, colon)))] = Trim(line.substr(colon + 1));
    }

    // Check WebSocket upgrade
    if (ToLower(headers["upgrade"]) == "websocket" && !headers["sec-websocket-key"].empty()) {
        std::string path = target;
        size_t q = path.find('?');
        if (q != std::string::npos) path = path.substr(0, q);
        HandleWebSocket(clientSock, path, headers["origin"], headers["sec-websocket-key"], bodyBytes);
        closesocket(sock);
        return;
    }

    // Read remaining HTTP request body if Content-Length specified
    size_t contentLen = 0;
    if (headers.count("content-length")) {
        try {
            contentLen = std::min<size_t>(std::stoull(headers["content-length"]), 2 * 1024 * 1024);
        } catch (...) {
            contentLen = 0;
        }
    }
    while (bodyBytes.size() < contentLen) {
        int n = recv(sock, tmp, sizeof(tmp), 0);
        if (n <= 0) break;
        bodyBytes.insert(bodyBytes.end(), tmp, tmp + n);
    }
    if (bodyBytes.size() > contentLen && contentLen > 0) {
        bodyBytes.resize(contentLen);
    }

    std::string bodyStr(reinterpret_cast<const char*>(bodyBytes.data()), bodyBytes.size());
    HandleHttpRequest(clientSock, method, target, headers, bodyStr);
    closesocket(sock);
}

bool LocalServer::IsAllowedAvatarPath(const std::filesystem::path& p) const {
    std::error_code ec;
    auto canonical = std::filesystem::weakly_canonical(p, ec);
    if (ec || !std::filesystem::is_regular_file(canonical, ec)) return false;

    const std::string ext = ToLower(canonical.extension().string());
    if (ext != ".png" && ext != ".jpg" && ext != ".jpeg" && ext != ".webp") return false;

    std::vector<std::filesystem::path> allowedRoots;
    if (const char* localApp = std::getenv("LOCALAPPDATA")) {
        allowedRoots.push_back(Utf8ToPath(localApp) / "oopz_cache");
        allowedRoots.push_back(Utf8ToPath(localApp) / "Temp" / "oopz");
    }
    if (const char* tmpEnv = std::getenv("TEMP")) {
        allowedRoots.push_back(Utf8ToPath(tmpEnv) / "oopz");
    }

    const std::string canonStr = ToLower(PathToUtf8(canonical));
    for (const auto& root : allowedRoots) {
        auto cr = std::filesystem::weakly_canonical(root, ec);
        if (!ec) {
            const std::string rootStr = ToLower(PathToUtf8(cr));
            if (!rootStr.empty() && canonStr.rfind(rootStr, 0) == 0) {
                return true;
            }
        }
    }
    return false;
}

void LocalServer::HandleHttpRequest(uintptr_t sock, const std::string& method,
                                    const std::string& rawTarget,
                                    const std::map<std::string, std::string>&,
                                    const std::string& body) {
    if (method == "OPTIONS") {
        SendHttpResponse(sock, 204, "No Content", "text/plain", "",
            "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
            "Access-Control-Allow-Headers: Content-Type\r\n");
        return;
    }

    std::string path = rawTarget;
    std::string query;
    size_t q = rawTarget.find('?');
    if (q != std::string::npos) {
        path = rawTarget.substr(0, q);
        query = rawTarget.substr(q + 1);
    }

    if (method == "GET" && (path == "/" || path == "/index.html")) {
        std::string content;
        if (ReadFileToString(dataRootDir_ / "web" / "index.html", content)) {
            SendHttpResponse(sock, 200, "OK", "text/html; charset=utf-8", content);
        } else {
            SendHttpResponse(sock, 404, "Not Found", "text/plain; charset=utf-8",
                "Control panel web assets not found in: " + PathToUtf8(dataRootDir_));
        }
        return;
    }

    if (method == "GET" && (path == "/overlay" || path == "/overlay.html")) {
        std::string content;
        if (ReadFileToString(dataRootDir_ / "web" / "overlay.html", content)) {
            SendHttpResponse(sock, 200, "OK", "text/html; charset=utf-8", content);
        } else {
            SendHttpResponse(sock, 404, "Not Found", "text/plain", "overlay.html not found");
        }
        return;
    }

    if (method == "GET" && path.rfind("/assets/", 0) == 0) {
        std::string rel = path.substr(8);
        if (rel.find("..") != std::string::npos || rel.find('\\') != std::string::npos) {
            SendHttpResponse(sock, 403, "Forbidden", "text/plain", "Forbidden");
            return;
        }
        auto filePath = dataRootDir_ / "web" / Utf8ToPath(rel);
        std::string content;
        if (ReadFileToString(filePath, content)) {
            SendHttpResponse(sock, 200, "OK", GuessMimeType(filePath), content);
        } else {
            SendHttpResponse(sock, 404, "Not Found", "text/plain", "Asset not found");
        }
        return;
    }

    if (method == "GET" && (path == "/install/obs-oopz-capture.user.js" || path == "/install/obs-oopz-capture.meta.js")) {
        std::string script;
        if (ReadFileToString(dataRootDir_ / "userscript" / "obs-oopz-capture.user.js", script)) {
            // Patch active port dynamically so user's custom serverPort works out of the box
            const std::string token = "__OBS_OOPZ_PORT__";
            const std::string portStr = std::to_string(boundPort_.load());
            size_t pos = 0;
            while ((pos = script.find(token, pos)) != std::string::npos) {
                script.replace(pos, token.size(), portStr);
                pos += portStr.size();
            }
            SendHttpResponse(sock, 200, "OK", "text/javascript; charset=utf-8", script);
        } else {
            SendHttpResponse(sock, 404, "Not Found", "text/plain", "Userscript not found");
        }
        return;
    }

    if (method == "GET" && path == "/api/avatar") {
        std::string filePathStr = GetQueryParam(query, "path");
        std::filesystem::path p = Utf8ToPath(filePathStr);
        if (IsAllowedAvatarPath(p)) {
            std::string img;
            if (ReadFileToString(p, img)) {
                SendHttpResponse(sock, 200, "OK", GuessMimeType(p), img);
                return;
            }
        }
        SendHttpResponse(sock, 404, "Not Found", "text/plain", "Avatar not available");
        return;
    }

    if (method == "GET" && path == "/api/status") {
        SendHttpResponse(sock, 200, "OK", "application/json; charset=utf-8", BuildStatusPayloadJson());
        return;
    }

    if (method == "GET" && path == "/api/config") {
        SendHttpResponse(sock, 200, "OK", "application/json; charset=utf-8", config_.ToJson().dump());
        return;
    }

    if (method == "POST" && path == "/api/config") {
        try {
            auto j = nlohmann::json::parse(body);
            config_.UpdateFromJson(j, true);
            if (callbacks_.onRestartDesktopCapture) {
                callbacks_.onRestartDesktopCapture();
            }
            SendHttpResponse(sock, 200, "OK", "application/json; charset=utf-8",
                nlohmann::json{{"ok", true}, {"config", config_.ToJson()}}.dump());
        } catch (const std::exception& e) {
            SendHttpResponse(sock, 400, "Bad Request", "application/json; charset=utf-8",
                nlohmann::json{{"ok", false}, {"error", e.what()}}.dump());
        }
        return;
    }

    if (method == "GET" && path == "/api/processes") {
        nlohmann::json arr = nlohmann::json::array();
        if (callbacks_.onListProcesses) {
            for (const auto& p : callbacks_.onListProcesses()) {
                arr.push_back({{"pid", p.pid}, {"name", p.name}});
            }
        }
        SendHttpResponse(sock, 200, "OK", "application/json; charset=utf-8",
            nlohmann::json{{"processes", arr}}.dump());
        return;
    }

    if (method == "POST" && path == "/api/slot/bind") {
        try {
            auto j = nlohmann::json::parse(body);
            int slot = j.value("slotIndex", 1);
            std::string memberId = j.value("memberId", "");
            bool remember = j.value("remember", true);
            if (memberId.empty()) {
                hub_.ClearSlot(slot, true);
            } else {
                hub_.BindSlot(slot, memberId, remember);
            }
            SendHttpResponse(sock, 200, "OK", "application/json; charset=utf-8", "{\"ok\":true}");
        } catch (...) {
            SendHttpResponse(sock, 400, "Bad Request", "application/json", "{\"ok\":false}");
        }
        return;
    }

    if (method == "POST" && path == "/api/member/action") {
        try {
            auto j = nlohmann::json::parse(body);
            std::string action = j.value("action", "");
            std::string memberId = j.value("memberId", "");
            if (action == "gain") {
                hub_.SetMemberGainDb(memberId, j.value("gainDb", 0.0f));
            } else if (action == "mute") {
                hub_.SetMemberMuted(memberId, j.value("muted", false));
            } else if (action == "mark_self") {
                hub_.MarkMemberAsSelf(memberId, j.value("memberName", ""));
            } else if (action == "clear_self") {
                hub_.MarkMemberAsSelf("", "");
            }
            SendHttpResponse(sock, 200, "OK", "application/json; charset=utf-8", "{\"ok\":true}");
        } catch (...) {
            SendHttpResponse(sock, 400, "Bad Request", "application/json", "{\"ok\":false}");
        }
        return;
    }

    if (method == "POST" && path == "/api/mock/toggle") {
        try {
            auto j = nlohmann::json::parse(body);
            bool enable = j.value("enable", false);
            if (callbacks_.onToggleMock) callbacks_.onToggleMock(enable);
            SendHttpResponse(sock, 200, "OK", "application/json; charset=utf-8",
                nlohmann::json{{"ok", true}, {"mockActive", enable}}.dump());
        } catch (...) {
            SendHttpResponse(sock, 400, "Bad Request", "application/json", "{\"ok\":false}");
        }
        return;
    }

    if (method == "POST" && path == "/api/recording/manual") {
        try {
            auto j = nlohmann::json::parse(body);
            bool start = j.value("start", false);
            bool ok = callbacks_.onToggleManualRecording ? callbacks_.onToggleManualRecording(start) : false;
            SendHttpResponse(sock, 200, "OK", "application/json; charset=utf-8",
                nlohmann::json{{"ok", ok}}.dump());
        } catch (...) {
            SendHttpResponse(sock, 400, "Bad Request", "application/json", "{\"ok\":false}");
        }
        return;
    }

    if (method == "POST" && path == "/api/open-folder") {
        try {
            auto j = nlohmann::json::parse(body);
            std::string targetDir = j.value("path", "");
            if (targetDir == "__extension__") {
                targetDir = PathToUtf8(dataRootDir_ / "browser-extension");
            } else if (targetDir == "__recording__") {
                targetDir = hub_.GetSystemStatus().recording.sessionDir;
            }
            if (callbacks_.onOpenFolder && !targetDir.empty()) {
                callbacks_.onOpenFolder(targetDir);
            }
            SendHttpResponse(sock, 200, "OK", "application/json; charset=utf-8", "{\"ok\":true}");
        } catch (...) {
            SendHttpResponse(sock, 400, "Bad Request", "application/json", "{\"ok\":false}");
        }
        return;
    }

    SendHttpResponse(sock, 404, "Not Found", "text/plain", "Not Found");
}

void LocalServer::HandleWebSocket(uintptr_t sock, const std::string& path,
                                  const std::string& origin,
                                  const std::string& wsKey,
                                  const std::vector<uint8_t>& leftover) {
    const bool isWebBridge = (path == "/ws/web-bridge");
    const bool isUi = (path == "/ws/ui");
    const bool isOverlay = (path == "/ws/overlay");

    if (!isWebBridge && !isUi && !isOverlay) {
        SendHttpResponse(sock, 404, "Not Found", "text/plain", "Unknown WS path");
        return;
    }

    if (isWebBridge && !IsAllowedWebBridgeOrigin(origin)) {
        SendHttpResponse(sock, 403, "Forbidden", "text/plain", "Origin not allowed");
        return;
    }

    const std::string acceptKey = WsCodec::ComputeAcceptKey(wsKey);
    std::ostringstream oss;
    oss << "HTTP/1.1 101 Switching Protocols\r\n"
        << "Upgrade: websocket\r\n"
        << "Connection: Upgrade\r\n"
        << "Sec-WebSocket-Accept: " << acceptKey << "\r\n\r\n";
    const std::string hs = oss.str();
    if (!SendAll(sock, hs.data(), hs.size())) return;

    DWORD timeoutMs = 1500;
    setsockopt(static_cast<SOCKET>(sock), SOL_SOCKET, SO_RCVTIMEO,
               reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    std::shared_ptr<WsClient> client;
    if (isUi || isOverlay) {
        client = std::make_shared<WsClient>();
        client->sock = static_cast<SOCKET>(sock);
        std::lock_guard<std::mutex> lock(wsClientsMutex_);
        if (isUi) uiClients_.push_back(client);
        else overlayClients_.push_back(client);
    } else if (isWebBridge) {
        webBridgeClientCount_.fetch_add(1);
        hub_.SetWebBridgeStatus(true, false, "", 0);
        // Send initial config flags to browser bridge
        const auto cfg = config_.Get();
        const auto initFrame = WsCodec::EncodeServerText(nlohmann::json{
            {"type", "bridge_config"},
            {"muteOriginalPage", cfg.webMuteOriginalPage},
        }.dump());
        SendAll(sock, initFrame.data(), initFrame.size());
    }

    std::vector<uint8_t> buf = leftover;
    std::vector<uint8_t> fragBuf;
    WsOpcode fragOpcode = WsOpcode::Text;
    bool inFrag = false;
    char tmp[16384];

    while (running_.load()) {
        // Parse any buffered frames
        while (!buf.empty()) {
            WsFrame frame;
            int consumed = WsCodec::TryDecodeFrame(buf.data(), buf.size(), frame, true);
            if (consumed == 0) break;
            if (consumed < 0) {
                goto disconnect;
            }
            buf.erase(buf.begin(), buf.begin() + consumed);

            if (frame.opcode == WsOpcode::Close) {
                auto closeFrame = WsCodec::EncodeServerFrame(WsOpcode::Close, nullptr, 0);
                SendAll(sock, closeFrame.data(), closeFrame.size());
                goto disconnect;
            }
            if (frame.opcode == WsOpcode::Ping) {
                auto pong = WsCodec::EncodeServerFrame(WsOpcode::Pong, frame.payload.data(), frame.payload.size());
                SendAll(sock, pong.data(), pong.size());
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
                if (isWebBridge) {
                    if (fragOpcode == WsOpcode::Binary) {
                        HandleWebBridgeBinary(fragBuf);
                    } else if (fragOpcode == WsOpcode::Text) {
                        std::string txt(reinterpret_cast<const char*>(fragBuf.data()), fragBuf.size());
                        HandleWebBridgeText(txt);
                    }
                }
                fragBuf.clear();
            }
        }

        int n = recv(static_cast<SOCKET>(sock), tmp, sizeof(tmp), 0);
        if (n > 0) {
            buf.insert(buf.end(), tmp, tmp + n);
        } else if (n == 0) {
            break;
        } else {
            int err = WSAGetLastError();
            if (err == WSAETIMEDOUT) continue;
            break;
        }
    }

disconnect:
    if (client) {
        client->alive.store(false);
    }
    if (isWebBridge) {
        if (webBridgeClientCount_.fetch_sub(1) <= 1) {
            hub_.SetWebBridgeStatus(false, false, "", 0);
        }
    }
}

void LocalServer::HandleWebBridgeText(const std::string& jsonText) {
    try {
        auto j = nlohmann::json::parse(jsonText);
        const std::string type = j.value("type", "");
        if (type != "state") return;

        const bool inVoice = j.value("inVoice", false);
        const std::string channelName = j.value("channelName", "");
        const std::string selfUid = j.value("selfUid", "");
        const std::string selfName = j.value("selfName", "");

        std::vector<MemberInfo> members;
        std::map<uint16_t, std::string> slotMap;

        if (j.contains("tracks") && j["tracks"].is_array()) {
            for (const auto& t : j["tracks"]) {
                if (!t.is_object()) continue;
                const uint16_t slot = static_cast<uint16_t>(t.value("slot", 0));
                std::string uid = t.value("uid", "");
                std::string name = t.value("name", "");
                if (uid.empty()) uid = "web_slot_" + std::to_string(slot);
                if (name.empty()) name = "OOPZ 成员 " + std::to_string(slot);

                MemberInfo m;
                m.id = uid;
                m.name = name;
                m.avatarUrl = t.value("avatar", "");
                m.sourceKind = SourceKind::WebBridge;
                m.talking = t.value("talking", false);
                m.muted = t.value("muted", false);
                m.isSelf = (!selfUid.empty() && uid == selfUid) || (!selfName.empty() && name == selfName);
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

void LocalServer::HandleWebBridgeBinary(const std::vector<uint8_t>& payload) {
    Ooc1AudioFrame frame;
    if (!WsCodec::ParseOoc1Packet(payload.data(), payload.size(), frame)) return;
    hub_.PushWebAudioFrame(frame.trackSlot, frame.samples.data(), frame.frameCount,
                           frame.sampleRate, frame.channels, NowSteadyNs());
}

std::string LocalServer::BuildStatusPayloadJson() const {
    const auto st = hub_.GetSystemStatus();
    const auto members = hub_.GetMembers();
    const auto slots = hub_.GetEffectiveSlotBindings();

    nlohmann::json jMembers = nlohmann::json::array();
    for (const auto& m : members) {
        jMembers.push_back({
            {"id", m.id},
            {"name", m.name},
            {"avatarUrl", m.avatarUrl},
            {"sourceKind", static_cast<int>(m.sourceKind)},
            {"talking", m.talking},
            {"muted", m.muted},
            {"isSelf", m.isSelf},
            {"assignedSlot", m.assignedSlot},
            {"rmsLevel", m.rmsLevel},
            {"peakLevel", m.peakLevel},
            {"gainDb", m.gainDb},
            {"userMuted", m.userMuted},
        });
    }

    nlohmann::json jSlots = nlohmann::json::array();
    for (const auto& s : slots) {
        jSlots.push_back({
            {"slotIndex", s.slotIndex},
            {"memberId", s.memberId},
            {"memberName", s.memberName},
            {"remembered", s.remembered},
        });
    }

    return nlohmann::json{
        {"type", "status"},
        {"port", boundPort_.load()},
        {"status", {
            {"webBridgeConnected", st.webBridgeConnected},
            {"webInVoice", st.webInVoice},
            {"webChannelName", st.webChannelName},
            {"webTrackCount", st.webTrackCount},
            {"desktopWsConnected", st.desktopWsConnected},
            {"desktopInVoice", st.desktopInVoice},
            {"desktopWasapiActive", st.desktopWasapiActive},
            {"desktopCapturedPid", st.desktopCapturedPid},
            {"desktopLastError", st.desktopLastError},
            {"mockActive", st.mockActive},
            {"effectiveSource", static_cast<int>(st.effectiveSource)},
            {"recording", {
                {"active", st.recording.active},
                {"paused", st.recording.paused},
                {"triggeredByObs", st.recording.triggeredByObs},
                {"elapsedMs", st.recording.elapsedMs},
                {"sessionDir", st.recording.sessionDir},
                {"trackFileCount", st.recording.trackFileCount},
                {"markerCount", st.recording.markerCount},
            }},
        }},
        {"members", jMembers},
        {"slots", jSlots},
        {"config", config_.ToJson()},
    }.dump();
}

std::string LocalServer::BuildOverlayPayloadJson() const {
    const auto cfg = config_.Get();
    const auto members = hub_.GetMembers();
    const auto st = hub_.GetSystemStatus();

    nlohmann::json jMembers = nlohmann::json::array();
    for (const auto& m : members) {
        if (m.sourceKind != st.effectiveSource && st.effectiveSource != SourceKind::Unknown) continue;
        jMembers.push_back({
            {"id", m.id},
            {"name", m.name},
            {"avatarUrl", m.avatarUrl},
            {"talking", m.talking},
            {"muted", m.muted},
            {"isSelf", m.isSelf},
            {"rmsLevel", m.rmsLevel},
        });
    }

    return nlohmann::json{
        {"type", "overlay"},
        {"connected", st.webBridgeConnected || st.desktopWsConnected || st.mockActive},
        {"members", jMembers},
        {"style", ConfigManager::ConfigToJson(cfg)["overlay"]},
    }.dump();
}

} // namespace oopz
