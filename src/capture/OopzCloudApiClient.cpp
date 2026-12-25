#include "capture/OopzCloudApiClient.h"
#include "capture/OopzCrypto.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <chrono>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>

namespace oopz {

namespace {

constexpr const char* kLoginPath = "/client/v1/login/v2/login";
constexpr const char* kClientVersion = "0.73.817";
constexpr const char* kAppVersionNumber = "73817";
constexpr const char* kUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36";

constexpr int kEventLeaveVoice = 19;
constexpr int kEventEnterVoice = 20;
constexpr int kEventAuthResult = 21;
constexpr int kEventSubscribeArea = 249;
constexpr int kEventAuth = 253;
constexpr int kEventHeartbeat = 254;

std::string NowEpochMsString() {
    using namespace std::chrono;
    const auto ms = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    return std::to_string(ms);
}

std::string NormalizeBaseUrl(std::string url) {
    while (!url.empty() && (url.back() == '/' || url.back() == ' ')) url.pop_back();
    if (url.empty()) return "https://gateway.oopz.cn";
    return url;
}

std::string ExtractApiErrorMessage(const nlohmann::json& j, const std::string& fallback) {
    if (!j.is_object()) return fallback;
    auto pick = [](const nlohmann::json& obj) -> std::string {
        if (!obj.is_object()) return {};
        for (const char* k : {"message", "msg", "error", "errorMessage", "reason"}) {
            if (obj.contains(k) && obj[k].is_string()) {
                std::string v = obj[k].get<std::string>();
                if (!v.empty()) return v;
            }
        }
        return {};
    };
    if (auto s = pick(j); !s.empty()) return s;
    if (j.contains("data")) {
        if (auto s = pick(j["data"]); !s.empty()) return s;
    }
    return fallback;
}

bool JsonStatusOk(const nlohmann::json& j) {
    if (!j.is_object() || !j.contains("status")) return false;
    const auto& st = j["status"];
    if (st.is_boolean()) return st.get<bool>();
    if (st.is_number_integer()) return st.get<int>() != 0;
    if (st.is_string()) {
        const std::string s = st.get<std::string>();
        return s == "true" || s == "1" || s == "TRUE";
    }
    return false;
}

} // namespace

OopzCloudApiClient::OopzCloudApiClient(ConfigManager& config, MemberAudioHub& hub)
    : config_(config), hub_(hub) {}

OopzCloudApiClient::~OopzCloudApiClient() {
    Stop();
}

void OopzCloudApiClient::Start() {
    if (running_.exchange(true)) return;
    thread_ = std::thread(&OopzCloudApiClient::RunLoop, this);
}

void OopzCloudApiClient::Stop() {
    if (!running_.exchange(false)) return;
    reconnectRequested_.store(true);
    if (thread_.joinable()) {
        thread_.join();
    }
}

void OopzCloudApiClient::Restart() {
    reconnectRequested_.store(true);
}

std::string OopzCloudApiClient::ResolveWsUrlForBaseUrl(const std::string& baseUrl) {
    const std::string base = NormalizeBaseUrl(baseUrl);
    if (base == "https://gateway1.oopz.cn") return "wss://ws1.oopz.cn";
    if (base == "https://gateway2.oopz.cn") return "wss://ws2.oopz.cn";
    if (base == "https://gateway-web1.oopz.cn") return "wss://ws-web1.oopz.cn";
    if (base == "https://gateway-n.oopz.cn") return "wss://ws-n.oopz.cn";
    return "wss://ws.oopz.cn";
}

OopzCloudApiClient::HttpResult OopzCloudApiClient::SendRawHttpsRequest(
    const std::string& method,
    const std::string& fullUrl,
    const std::string& bodyUtf8,
    const std::map<std::string, std::string>& headers) const {
    HttpResult res;
    const std::wstring wurl = Utf8ToWide(fullUrl);
    const std::wstring wmethod = Utf8ToWide(method);

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[4096]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = 4096;

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        res.error = "无效的网关地址";
        return res;
    }

    HINTERNET hSession = WinHttpOpen(
        Utf8ToWide(kUserAgent).c_str(),
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) {
        res.error = "无法初始化网络会话";
        return res;
    }

    WinHttpSetTimeouts(hSession, 6000, 6000, 10000, 12000);

    HINTERNET hConnect = WinHttpConnect(hSession, hostBuf, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        res.error = "无法连接 OOPZ 网关";
        return res;
    }

    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect, wmethod.c_str(), pathBuf, nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        res.error = "创建网络请求失败";
        return res;
    }

    std::wstring hdrBlock;
    for (const auto& [k, v] : headers) {
        hdrBlock += Utf8ToWide(k) + L": " + Utf8ToWide(v) + L"\r\n";
    }
    if (!hdrBlock.empty()) {
        WinHttpAddRequestHeaders(hRequest, hdrBlock.c_str(), static_cast<DWORD>(hdrBlock.size()),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }

    const bool hasBody = !bodyUtf8.empty();
    BOOL sent = WinHttpSendRequest(
        hRequest,
        WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        hasBody ? const_cast<char*>(bodyUtf8.data()) : WINHTTP_NO_REQUEST_DATA,
        hasBody ? static_cast<DWORD>(bodyUtf8.size()) : 0,
        hasBody ? static_cast<DWORD>(bodyUtf8.size()) : 0,
        0);

    if (sent && WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusCode = 0;
        DWORD statusSz = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &statusCode, &statusSz, WINHTTP_NO_HEADER_INDEX);
        res.statusCode = static_cast<int>(statusCode);

        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
            if (res.body.size() + avail > 8 * 1024 * 1024) break;
            const size_t oldSz = res.body.size();
            res.body.resize(oldSz + avail);
            DWORD readBytes = 0;
            if (!WinHttpReadData(hRequest, res.body.data() + oldSz, avail, &readBytes)) {
                break;
            }
            res.body.resize(oldSz + readBytes);
        }
    } else {
        res.error = "网络请求超时或失败 (WinHTTP " + std::to_string(GetLastError()) + ")";
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return res;
}

OopzCloudApiClient::HttpResult OopzCloudApiClient::SendSignedRequest(
    const PluginConfig& cfg,
    const std::string& method,
    const std::string& urlPathWithQuery,
    const std::string& bodyUtf8) const {
    const std::string ts = NowEpochMsString();
    const std::string effectiveBody =
        (!bodyUtf8.empty()) ? bodyUtf8
                            : ((method == "POST" || method == "PUT" || method == "PATCH") ? "{}" : "");
    const std::string md5 = OopzCrypto::Md5Hex(urlPathWithQuery + effectiveBody);
    const std::string pem = cfg.cloudPrivateKeyPem.empty()
                                ? OopzCrypto::GetBuiltinWebSigningKeyPem()
                                : cfg.cloudPrivateKeyPem;

    std::string sig;
    if (!OopzCrypto::RsaSignPkcs1Sha256Base64(pem, md5 + ts, sig)) {
        HttpResult err;
        err.error = "请求签名失败（私钥格式无效）";
        return err;
    }

    const std::string deviceId = cfg.cloudDeviceId.empty() ? OopzCrypto::GenerateUuidV4() : cfg.cloudDeviceId;

    std::map<std::string, std::string> headers = {
        {"Accept", "*/*"},
        {"Content-Type", "application/json;charset=utf-8"},
        {"Origin", "https://web.oopz.cn"},
        {"Oopz-Sign", sig},
        {"Oopz-Request-Id", OopzCrypto::GenerateUuidV4()},
        {"Oopz-Time", ts},
        {"Oopz-App-Version-Number", kAppVersionNumber},
        {"Oopz-Channel", "Web"},
        {"Oopz-Device-Id", deviceId},
        {"Oopz-Platform", "windows"},
        {"Oopz-Web", "true"},
        {"Oopz-Person", cfg.cloudPersonUid},
        {"Oopz-Signature", cfg.cloudJwtToken},
    };

    const std::string fullUrl = NormalizeBaseUrl(cfg.cloudBaseUrl) + urlPathWithQuery;
    return SendRawHttpsRequest(method, fullUrl, effectiveBody, headers);
}

CloudLoginResult OopzCloudApiClient::LoginWithPassword(const std::string& phone, const std::string& password) {
    CloudLoginResult out;
    if (phone.empty() || password.empty()) {
        out.errorMessage = "账号和密码不能为空";
        hub_.SetCloudApiStatus(false, false, "", "", out.errorMessage);
        return out;
    }

    hub_.SetCloudApiStatus(false, false, "", "正在登录 OOPZ 账号...", "");

    auto cfg = config_.Get();
    const std::string deviceId = cfg.cloudDeviceId.empty() ? OopzCrypto::GenerateUuidV4() : cfg.cloudDeviceId;

    std::string encryptedCode;
    if (!OopzCrypto::RsaEncryptOaepSha256Base64(OopzCrypto::GetBuiltinPasswordModulusB64Url(),
                                                password, encryptedCode)) {
        out.errorMessage = "密码加密初始化失败";
        hub_.SetCloudApiStatus(false, false, "", "", out.errorMessage);
        return out;
    }

    nlohmann::json payload = {
        {"auto", true},
        {"code", encryptedCode},
        {"loginType", "PASSWORD"},
        {"phone", phone},
        {"autoRegister", true},
        {"deviceId", deviceId},
        {"deviceRam", "TBD"},
        {"deviceProcessor", "0"},
        {"loggedIn", deviceId},
        {"osEdition", "web"},
        {"osVersion", "web/BrowserName.chrome"},
        {"resolution", "TBD"},
        {"graphics", "TBD"},
        {"clientVersion", kClientVersion},
    };
    const std::string body = payload.dump();
    const std::string ts = NowEpochMsString();
    const std::string md5 = OopzCrypto::Md5Hex(std::string(kLoginPath) + body);
    std::string sig;
    if (!OopzCrypto::RsaSignPkcs1Sha256Base64(OopzCrypto::GetBuiltinWebSigningKeyPem(), md5 + ts, sig)) {
        out.errorMessage = "登录请求签名失败";
        hub_.SetCloudApiStatus(false, false, "", "", out.errorMessage);
        return out;
    }

    std::map<std::string, std::string> headers = {
        {"Accept", "*/*"},
        {"Content-Type", "application/json;charset=utf-8"},
        {"Origin", "https://web.oopz.cn"},
        {"Oopz-App-Version-Number", kAppVersionNumber},
        {"Oopz-Channel", "Web"},
        {"Oopz-Device-Id", deviceId},
        {"Oopz-Platform", "windows"},
        {"Oopz-Request-Id", OopzCrypto::GenerateUuidV4()},
        {"Oopz-Time", ts},
        {"Oopz-Web", "true"},
        {"Oopz-Sign", sig},
    };

    const HttpResult http = SendRawHttpsRequest("POST", std::string("https://gateway.oopz.cn") + kLoginPath, body, headers);
    if (!http.error.empty()) {
        out.errorMessage = http.error;
        hub_.SetCloudApiStatus(false, false, "", "", out.errorMessage);
        return out;
    }

    try {
        auto j = nlohmann::json::parse(http.body);
        if (http.statusCode >= 400 || !JsonStatusOk(j) || !j.contains("data") || !j["data"].is_object()) {
            out.errorMessage = ExtractApiErrorMessage(j, "登录失败 (HTTP " + std::to_string(http.statusCode) + ")");
            hub_.SetCloudApiStatus(false, false, "", "", out.errorMessage);
            return out;
        }

        const auto& d = j["data"];
        out.personUid = d.value("uid", "");
        out.jwtToken = d.value("signature", "");
        out.displayName = d.value("name", "");
        out.avatarUrl = d.value("avatar", "");
        out.deviceId = deviceId;

        if (out.personUid.empty() || out.jwtToken.empty()) {
            out.errorMessage = "登录返回缺少 uid 或 token";
            hub_.SetCloudApiStatus(false, false, "", "", out.errorMessage);
            return out;
        }

        cfg.cloudApiEnabled = true;
        cfg.cloudPhone = phone;
        cfg.cloudPassword = password;
        cfg.cloudPersonUid = out.personUid;
        cfg.cloudDeviceId = deviceId;
        cfg.cloudJwtToken = out.jwtToken;
        config_.Update(cfg, true);

        if (!out.personUid.empty() || !out.displayName.empty() || !out.avatarUrl.empty()) {
            hub_.SetAutoDetectedSelfProfile(out.personUid, out.displayName, out.avatarUrl);
        }

        out.ok = true;
        hub_.SetCloudApiStatus(true, false, "", "已登录 · 正在同步语音频道", "");
        Restart();
        return out;
    } catch (...) {
        out.errorMessage = "登录接口返回非 JSON 数据 (HTTP " + std::to_string(http.statusCode) + ")";
        hub_.SetCloudApiStatus(false, false, "", "", out.errorMessage);
        return out;
    }
}

CloudLoginResult OopzCloudApiClient::ConnectWithToken(const std::string& jwtToken,
                                                      const std::string& personUid,
                                                      const std::string& deviceId,
                                                      const std::string& privateKeyPem,
                                                      const std::string& baseUrl) {
    CloudLoginResult out;
    if (jwtToken.empty() || personUid.empty()) {
        out.errorMessage = "请同时填写 JWT Token 与用户 UID";
        hub_.SetCloudApiStatus(false, false, "", "", out.errorMessage);
        return out;
    }

    auto cfg = config_.Get();
    cfg.cloudApiEnabled = true;
    cfg.cloudJwtToken = jwtToken;
    cfg.cloudPersonUid = personUid;
    cfg.cloudDeviceId = deviceId.empty() ? (cfg.cloudDeviceId.empty() ? OopzCrypto::GenerateUuidV4() : cfg.cloudDeviceId)
                                         : deviceId;
    cfg.cloudPrivateKeyPem = privateKeyPem;
    cfg.cloudBaseUrl = NormalizeBaseUrl(baseUrl);

    hub_.SetCloudApiStatus(false, false, "", "正在验证 Token...", "");

    // Verify token against selfDetail endpoint
    const HttpResult resp = SendSignedRequest(cfg, "GET", "/client/v1/person/v2/selfDetail?uid=" + personUid, "");
    if (!resp.error.empty()) {
        out.errorMessage = resp.error;
        hub_.SetCloudApiStatus(false, false, "", "", out.errorMessage);
        return out;
    }
    try {
        auto j = nlohmann::json::parse(resp.body);
        if (resp.statusCode >= 400 || !JsonStatusOk(j)) {
            out.errorMessage = ExtractApiErrorMessage(j, "Token 验证失败 (HTTP " + std::to_string(resp.statusCode) + ")");
            hub_.SetCloudApiStatus(false, false, "", "", out.errorMessage);
            return out;
        }
        if (j.contains("data") && j["data"].is_object()) {
            out.displayName = j["data"].value("name", "");
            out.avatarUrl = j["data"].value("avatar", "");
        }
    } catch (...) {
        out.errorMessage = "Token 验证响应异常";
        hub_.SetCloudApiStatus(false, false, "", "", out.errorMessage);
        return out;
    }

    config_.Update(cfg, true);
    hub_.SetAutoDetectedSelfProfile(personUid, out.displayName, out.avatarUrl);
    out.ok = true;
    out.personUid = personUid;
    out.jwtToken = jwtToken;
    out.deviceId = cfg.cloudDeviceId;
    hub_.SetCloudApiStatus(true, false, "", "Token 已连接", "");
    Restart();
    return out;
}

void OopzCloudApiClient::ClearCredentials() {
    auto cfg = config_.Get();
    cfg.cloudApiEnabled = false;
    cfg.cloudPhone.clear();
    cfg.cloudPassword.clear();
    cfg.cloudPersonUid.clear();
    cfg.cloudJwtToken.clear();
    cfg.cloudPrivateKeyPem.clear();
    config_.Update(cfg, true);
    hub_.SetCloudApiStatus(false, false, "", "已清除凭据", "");
    hub_.UpsertCloudMembers({}, "");
    Restart();
}

bool OopzCloudApiClient::SyncVoiceRoomMembers(const PluginConfig& cfg, std::vector<std::string>& outAreaIds) {
    outAreaIds.clear();

    // 1. Fetch joined areas
    const HttpResult areaResp = SendSignedRequest(cfg, "GET", "/trs/subscribe/v1/list", "");
    if (!areaResp.error.empty() || areaResp.statusCode == 401 || areaResp.statusCode == 428) {
        if (areaResp.statusCode == 401 || areaResp.statusCode == 428) {
            hub_.SetCloudApiStatus(false, false, "", "", "云端 Token 已过期，请重新登录或更新 Token");
        } else if (!areaResp.error.empty()) {
            hub_.SetCloudApiStatus(false, false, "", "", areaResp.error);
        }
        return false;
    }

    std::vector<std::string> areaIds;
    try {
        auto j = nlohmann::json::parse(areaResp.body);
        if (!JsonStatusOk(j) || !j.contains("data") || !j["data"].is_array()) {
            return false;
        }
        for (const auto& item : j["data"]) {
            if (!item.is_object()) continue;
            if (item.value("itemType", "AREA") != "AREA") continue;
            const std::string aid = item.value("id", "");
            if (!aid.empty()) areaIds.push_back(aid);
        }
    } catch (...) {
        return false;
    }

    outAreaIds = areaIds;

    // 2. Scan voice channels across joined areas to locate the user's current voice room
    std::string activeChannelName;
    std::vector<std::string> activeRoomUids;

    for (const auto& aid : areaIds) {
        if (!running_.load()) return false;
        const HttpResult chResp = SendSignedRequest(
            cfg, "GET", "/client/v1/area/v1/detail/v1/channels?area=" + aid, "");
        if (chResp.statusCode != 200) continue;

        std::vector<std::string> voiceChannelIds;
        std::map<std::string, std::string> channelNames;
        try {
            auto cj = nlohmann::json::parse(chResp.body);
            if (!JsonStatusOk(cj) || !cj.contains("data") || !cj["data"].is_array()) continue;
            for (const auto& grp : cj["data"]) {
                if (!grp.is_object() || !grp.contains("channels") || !grp["channels"].is_array()) continue;
                for (const auto& ch : grp["channels"]) {
                    if (!ch.is_object()) continue;
                    const std::string type = ch.value("type", "");
                    if (type == "VOICE" || type == "AUDIO") {
                        const std::string cid = ch.value("id", "");
                        if (!cid.empty()) {
                            voiceChannelIds.push_back(cid);
                            channelNames[cid] = ch.value("name", "");
                        }
                    }
                }
            }
        } catch (...) {
            continue;
        }

        if (voiceChannelIds.empty()) continue;

        nlohmann::json memReq = {{"area", aid}, {"channels", voiceChannelIds}};
        const HttpResult memResp = SendSignedRequest(
            cfg, "POST", "/area/v3/channel/membersByChannels", memReq.dump());
        if (memResp.statusCode != 200) continue;

        try {
            auto mj = nlohmann::json::parse(memResp.body);
            if (!JsonStatusOk(mj) || !mj.contains("data") || !mj["data"].is_object()) continue;
            const auto& data = mj["data"];
            if (!data.contains("channelMembers") || !data["channelMembers"].is_object()) continue;

            for (auto it = data["channelMembers"].begin(); it != data["channelMembers"].end(); ++it) {
                if (!it.value().is_array()) continue;
                bool containsSelf = false;
                std::vector<std::string> uids;
                for (const auto& m : it.value()) {
                    if (!m.is_object()) continue;
                    const std::string uid = m.value("uid", "");
                    if (uid.empty()) continue;
                    uids.push_back(uid);
                    if (uid == cfg.cloudPersonUid) containsSelf = true;
                }
                if (containsSelf) {
                    activeChannelName = channelNames[it.key()];
                    activeRoomUids = std::move(uids);
                    break;
                }
            }
        } catch (...) {
            continue;
        }

        if (!activeRoomUids.empty()) break;
    }

    if (activeRoomUids.empty()) {
        hub_.SetCloudApiStatus(true, false, "", "云端已连接 · 未在语音频道", "");
        hub_.UpsertCloudMembers({}, "");
        return true;
    }

    // 3. Resolve missing user names & avatars via batch /client/v1/person/v1/personInfos
    std::vector<std::string> missingUids;
    {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        for (const auto& uid : activeRoomUids) {
            if (userCache_.find(uid) == userCache_.end()) {
                missingUids.push_back(uid);
            }
        }
    }

    if (!missingUids.empty()) {
        nlohmann::json pReq = {{"persons", missingUids}, {"commonIds", nlohmann::json::array()}};
        const HttpResult pResp = SendSignedRequest(cfg, "POST", "/client/v1/person/v1/personInfos", pReq.dump());
        if (pResp.statusCode == 200) {
            try {
                auto pj = nlohmann::json::parse(pResp.body);
                if (JsonStatusOk(pj) && pj.contains("data") && pj["data"].is_array()) {
                    std::lock_guard<std::mutex> lock(cacheMutex_);
                    for (const auto& u : pj["data"]) {
                        if (!u.is_object()) continue;
                        const std::string uid = u.value("uid", "");
                        if (uid.empty()) continue;
                        CachedUser cu;
                        cu.name = u.value("name", "");
                        cu.avatar = u.value("avatar", "");
                        userCache_[uid] = std::move(cu);
                    }
                }
            } catch (...) {
            }
        }
    }

    std::vector<MemberInfo> members;
    {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        for (const auto& uid : activeRoomUids) {
            MemberInfo m;
            m.id = uid;
            auto it = userCache_.find(uid);
            if (it != userCache_.end()) {
                m.name = it->second.name.empty() ? uid : it->second.name;
                m.avatarUrl = it->second.avatar;
            } else {
                m.name = uid;
            }
            m.sourceKind = SourceKind::DesktopClient;
            m.isSelf = (uid == cfg.cloudPersonUid);
            m.active = true;
            members.push_back(std::move(m));
        }
    }

    hub_.SetCloudApiStatus(true, true, activeChannelName,
                           "云端已连接 · " + (activeChannelName.empty() ? "语音中" : activeChannelName), "");
    hub_.UpsertCloudMembers(members, activeChannelName);
    return true;
}

void OopzCloudApiClient::RunGatewayWsLoop(const PluginConfig& cfg, const std::vector<std::string>& areaIds) {
    const std::string wsUrl = ResolveWsUrlForBaseUrl(cfg.cloudBaseUrl);
    std::string httpLikeUrl = wsUrl;
    if (httpLikeUrl.rfind("wss://", 0) == 0) httpLikeUrl.replace(0, 6, "https://");
    else if (httpLikeUrl.rfind("ws://", 0) == 0) httpLikeUrl.replace(0, 5, "http://");

    const std::wstring wurl = Utf8ToWide(httpLikeUrl);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[1024]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        return;
    }

    HINTERNET hSession = WinHttpOpen(
        Utf8ToWide(kUserAgent).c_str(),
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) return;
    WinHttpSetTimeouts(hSession, 6000, 6000, 6000, 2000);

    HINTERNET hConnect = WinHttpConnect(hSession, hostBuf, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return;
    }

    const wchar_t* pathPtr = pathBuf[0] ? pathBuf : L"/";
    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect, L"GET", pathPtr, nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return;
    }

    WinHttpSetOption(hRequest, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0);
    const std::wstring hdr = L"Origin: https://web.oopz.cn\r\n";
    WinHttpAddRequestHeaders(hRequest, hdr.c_str(), static_cast<DWORD>(hdr.size()),
                             WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);

    HINTERNET hWs = nullptr;
    if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                           WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {
        hWs = WinHttpWebSocketCompleteUpgrade(hRequest, 0);
    }
    WinHttpCloseHandle(hRequest);

    if (!hWs) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return;
    }

    DWORD recvTimeoutMs = 1500;
    WinHttpSetOption(hWs, WINHTTP_OPTION_RECEIVE_TIMEOUT, &recvTimeoutMs, sizeof(recvTimeoutMs));

    auto sendJson = [&](const nlohmann::json& obj) -> bool {
        const std::string s = obj.dump();
        return WinHttpWebSocketSend(hWs, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                                    const_cast<char*>(s.data()), static_cast<DWORD>(s.size())) == NO_ERROR;
    };

    const std::string deviceId = cfg.cloudDeviceId.empty() ? OopzCrypto::GenerateUuidV4() : cfg.cloudDeviceId;

    // 1. Send EVENT_AUTH (253)
    nlohmann::json authBody = {
        {"person", cfg.cloudPersonUid},
        {"deviceId", deviceId},
        {"signature", cfg.cloudJwtToken},
        {"deviceName", deviceId},
        {"platformName", "web"},
        {"reconnect", 0},
    };
    sendJson({{"time", NowEpochMsString()}, {"body", authBody.dump()}, {"event", kEventAuth}});

    // 2. Subscribe to joined areas (249) so we receive voice enter/leave events immediately
    if (!areaIds.empty()) {
        nlohmann::json subBody = {{"areas", areaIds}, {"type", 1}, {"uid", cfg.cloudPersonUid}};
        sendJson({{"time", NowEpochMsString()}, {"body", subBody.dump()}, {"event", kEventSubscribeArea}});
    }

    auto lastHeartbeat = std::chrono::steady_clock::now();
    auto lastMemberSync = std::chrono::steady_clock::now();
    std::string msgAccum;
    char recvBuf[16384];

    while (running_.load() && !reconnectRequested_.load()) {
        DWORD bytesRead = 0;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE bufType = WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE;
        DWORD err = WinHttpWebSocketReceive(hWs, recvBuf, sizeof(recvBuf), &bytesRead, &bufType);

        if (err == NO_ERROR) {
            if (bufType == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
                break;
            }
            if (bytesRead > 0) {
                msgAccum.append(recvBuf, bytesRead);
            }
            if (bufType == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE ||
                bufType == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) {
                try {
                    auto env = nlohmann::json::parse(msgAccum);
                    const int ev = env.value("event", -1);
                    if (ev == kEventAuthResult) {
                        std::string bodyStr = env.value("body", "");
                        if (!bodyStr.empty()) {
                            auto bj = nlohmann::json::parse(bodyStr);
                            if (bj.contains("checkRes") && bj["checkRes"].is_boolean() && !bj["checkRes"].get<bool>()) {
                                hub_.SetCloudApiStatus(false, false, "", "", "云端 WebSocket 鉴权失败，请检查 Token");
                                break;
                            }
                        }
                    } else if (ev == kEventEnterVoice || ev == kEventLeaveVoice) {
                        refreshMembersNow_.store(true);
                    }
                } catch (...) {
                }
                msgAccum.clear();
            }
        } else if (err != ERROR_WINHTTP_TIMEOUT) {
            break;
        }

        const auto now = std::chrono::steady_clock::now();
        if (now - lastHeartbeat >= std::chrono::seconds(10)) {
            nlohmann::json hbBody = {{"person", cfg.cloudPersonUid}};
            if (!sendJson({{"time", NowEpochMsString()}, {"body", hbBody.dump()}, {"event", kEventHeartbeat}})) {
                break;
            }
            lastHeartbeat = now;
        }

        if (refreshMembersNow_.exchange(false) || (now - lastMemberSync >= std::chrono::seconds(8))) {
            std::vector<std::string> latestAreas;
            if (!SyncVoiceRoomMembers(cfg, latestAreas)) {
                break;
            }
            lastMemberSync = now;
        }
    }

    WinHttpWebSocketClose(hWs, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
    WinHttpCloseHandle(hWs);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
}

void OopzCloudApiClient::RunLoop() {
    while (running_.load()) {
        reconnectRequested_.store(false);
        const auto cfg = config_.Get();

        if (!cfg.cloudApiEnabled) {
            hub_.SetCloudApiStatus(false, false, "", "未启用", "");
            for (int i = 0; i < 10 && running_.load() && !reconnectRequested_.load(); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            continue;
        }

        // Auto-login if phone+password stored but no JWT yet
        if ((cfg.cloudJwtToken.empty() || cfg.cloudPersonUid.empty()) &&
            !cfg.cloudPhone.empty() && !cfg.cloudPassword.empty()) {
            const auto loginRes = LoginWithPassword(cfg.cloudPhone, cfg.cloudPassword);
            if (!loginRes.ok) {
                for (int i = 0; i < 60 && running_.load() && !reconnectRequested_.load(); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
                continue;
            }
        }

        const auto activeCfg = config_.Get();
        if (activeCfg.cloudJwtToken.empty() || activeCfg.cloudPersonUid.empty()) {
            hub_.SetCloudApiStatus(false, false, "", "请填入账号密码或 Token", "");
            for (int i = 0; i < 15 && running_.load() && !reconnectRequested_.load(); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            continue;
        }

        std::vector<std::string> areaIds;
        if (SyncVoiceRoomMembers(activeCfg, areaIds)) {
            RunGatewayWsLoop(activeCfg, areaIds);
        }

        for (int i = 0; i < 30 && running_.load() && !reconnectRequested_.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

} // namespace oopz
