#include "core/MemberAudioHub.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace oopz {

namespace {

float DbToLinear(float db) {
    if (db <= -60.0f) return 0.0f;
    return std::pow(10.0f, db / 20.0f);
}

std::string ToLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

} // namespace

MemberAudioHub::MemberAudioHub(ConfigManager& configManager)
    : configManager_(configManager) {
    config_ = configManager_.Get();

    // Unified self member ("__self__") for the user's own track
    MemberInfo selfM;
    selfM.id = kTrackIdSelf;
    selfM.name = config_.selfMemberName.empty() ? "我" : config_.selfMemberName;
    selfM.sourceKind = SourceKind::DesktopClient;
    selfM.isSelf = true;
    selfM.active = true;
    selfM.assignedSlot = 0;
    members_[kTrackIdSelf] = std::move(selfM);

    configManager_.AddChangeListener([this](const PluginConfig& cfg) {
        ApplyConfig(cfg);
    });
}

bool MemberAudioHub::IsSelfMatchLocked(const std::string& id, const std::string& name) const {
    if (id == kTrackIdSelf) return true;
    if (!config_.selfMemberId.empty() && id == config_.selfMemberId) return true;
    if (!config_.selfMemberName.empty() && !name.empty() && name == config_.selfMemberName) return true;
    if (!autoSelfUid_.empty() && id == autoSelfUid_) return true;
    if (!id.empty() && autoSelfAliases_.count(id) > 0) return true;
    if (!autoSelfName_.empty() && !name.empty() && name == autoSelfName_) return true;
    return false;
}

bool MemberAudioHub::IsSelfMember(const std::string& memberId, const std::string& memberName) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return IsSelfMatchLocked(memberId, memberName);
}

void MemberAudioHub::ApplyConfig(const PluginConfig& cfg) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_ = cfg;
    for (auto& [id, m] : members_) {
        auto git = config_.memberGainDb.find(id);
        m.gainDb = (git != config_.memberGainDb.end()) ? git->second : 0.0f;
        auto mit = config_.memberMuted.find(id);
        m.userMuted = (mit != config_.memberMuted.end()) ? mit->second : false;
        if (id == kTrackIdSelf) {
            m.isSelf = true;
            if (!config_.selfMemberName.empty()) m.name = config_.selfMemberName;
            else if (!autoSelfName_.empty()) m.name = autoSelfName_;
            else m.name = "我";
        } else {
            m.isSelf = IsSelfMatchLocked(id, m.name);
        }
    }
    RecomputeSlotsLocked();
}

uint64_t MemberAudioHub::AddAudioSink(AudioSinkCallback cb) {
    std::lock_guard<std::mutex> lock(sinkMutex_);
    const uint64_t id = nextSinkId_++;
    audioSinks_[id] = std::move(cb);
    return id;
}

void MemberAudioHub::RemoveAudioSink(uint64_t handleId) {
    std::lock_guard<std::mutex> lock(sinkMutex_);
    audioSinks_.erase(handleId);
}

uint64_t MemberAudioHub::AddSpeakerStateListener(SpeakerStateCallback cb) {
    std::lock_guard<std::mutex> lock(sinkMutex_);
    const uint64_t id = nextSinkId_++;
    speakerListeners_[id] = std::move(cb);
    return id;
}

void MemberAudioHub::RemoveSpeakerStateListener(uint64_t handleId) {
    std::lock_guard<std::mutex> lock(sinkMutex_);
    speakerListeners_.erase(handleId);
}

SourceKind MemberAudioHub::GetEffectiveSource() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (status_.mockActive) {
        return SourceKind::Mock;
    }
    switch (config_.captureMode) {
        case CaptureMode::WebOnly:
        case CaptureMode::CompanionWebDesktop:
            return SourceKind::WebBridge;
        case CaptureMode::DesktopOnly:
            return SourceKind::DesktopClient;
        case CaptureMode::Hybrid:
            return status_.webBridgeConnected ? SourceKind::WebBridge : SourceKind::DesktopClient;
        case CaptureMode::AutoWebFirst:
        default:
            if (status_.webBridgeConnected && (status_.webInVoice || status_.webTrackCount > 0)) {
                return SourceKind::WebBridge;
            }
            if (status_.desktopWsConnected || status_.desktopWasapiActive) {
                return SourceKind::DesktopClient;
            }
            return status_.webBridgeConnected ? SourceKind::WebBridge : SourceKind::Unknown;
    }
}

bool MemberAudioHub::IsSourceAllowed(SourceKind kind) const {
    if (kind == SourceKind::Mock) {
        std::lock_guard<std::mutex> lock(mutex_);
        return status_.mockActive;
    }
    const SourceKind eff = GetEffectiveSource();
    if (eff == SourceKind::Mock) return false;
    return eff == kind;
}

void MemberAudioHub::SetWebAppStatus(bool launched, const std::string& lastError) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.webAppLaunched = launched;
    status_.webLastError = lastError;
}

void MemberAudioHub::SetWebBridgeStatus(bool connected, bool inVoice,
                                        const std::string& channelName, int trackCount) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.webBridgeConnected = connected;
    status_.webInVoice = inVoice;
    status_.webChannelName = channelName;
    status_.webTrackCount = trackCount;
    if (!connected) {
        webSlotMap_.clear();
        for (auto& [id, m] : members_) {
            if (id == kTrackIdSelf) continue;
            if (m.sourceKind == SourceKind::WebBridge) {
                m.active = false;
                m.talking = false;
                m.rmsLevel = 0.0f;
            }
        }
        RecomputeSlotsLocked();
    }
}

void MemberAudioHub::SetDesktopWsStatus(bool connected, bool inVoice,
                                        const std::string& lastError, bool incrementMsgCount) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.desktopWsConnected = connected;
    status_.desktopInVoice = inVoice;
    if (incrementMsgCount) {
        status_.desktopWsMessages += 1;
        status_.desktopOverlayAutoEnabledPendingRestart = false;
    }
    if (!lastError.empty() || !connected) {
        status_.desktopLastError = lastError;
    } else if (incrementMsgCount) {
        status_.desktopLastError.clear();
    }
    if (!connected) {
        for (auto& [id, m] : members_) {
            if (id == kTrackIdSelf) continue;
            if (m.sourceKind == SourceKind::DesktopClient) {
                m.active = false;
                m.talking = false;
            }
        }
        RecomputeSlotsLocked();
    }
}

void MemberAudioHub::SetDesktopLocalVoiceState(bool inVoiceRoom) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.desktopLocalInVoiceRoom = inVoiceRoom;
}

void MemberAudioHub::SetDesktopOverlayPendingRestart(bool pending) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (status_.desktopWsMessages == 0) {
        status_.desktopOverlayAutoEnabledPendingRestart = pending;
    }
}

void MemberAudioHub::SetCloudApiStatus(bool connected, bool inVoice, const std::string& channelName,
                                       const std::string& statusText, const std::string& lastError) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.cloudApiConnected = connected;
    status_.cloudApiInVoice = inVoice;
    status_.cloudApiChannelName = channelName;
    if (!statusText.empty() || !lastError.empty()) {
        status_.cloudApiStatusText = statusText;
    }
    status_.cloudApiLastError = lastError;
}

void MemberAudioHub::SetAutoDetectedSelfProfile(const std::string& uid, const std::string& name,
                                                const std::string& avatarUrl,
                                                const std::string& localAvatarPath,
                                                const std::vector<std::string>& extraAliases) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!uid.empty()) {
        autoSelfUid_ = uid;
        autoSelfAliases_.insert(uid);
    }
    for (const auto& alias : extraAliases) {
        if (!alias.empty()) autoSelfAliases_.insert(alias);
    }
    if (!name.empty()) {
        autoSelfName_ = name;
        status_.selfDetectedName = name;
    }

    auto& sm = members_[kTrackIdSelf];
    sm.id = kTrackIdSelf;
    sm.isSelf = true;
    sm.active = true;
    if (config_.selfMemberName.empty() && !autoSelfName_.empty()) {
        sm.name = autoSelfName_;
    }
    if (!avatarUrl.empty()) sm.avatarUrl = avatarUrl;
    if (!localAvatarPath.empty()) sm.localAvatarPath = localAvatarPath;

    // Deduplicate if a remote entry already existed before self profile was detected
    bool removedAny = false;
    for (auto it = members_.begin(); it != members_.end();) {
        bool matchesSelf = (it->first != kTrackIdSelf && IsSelfMatchLocked(it->first, it->second.name));
        if (!matchesSelf && it->first != kTrackIdSelf) {
            for (const auto& a : it->second.aliases) {
                if (IsSelfMatchLocked(a, "")) {
                    matchesSelf = true;
                    break;
                }
            }
        }
        if (matchesSelf) {
            if (sm.avatarUrl.empty() && !it->second.avatarUrl.empty()) sm.avatarUrl = it->second.avatarUrl;
            if (sm.localAvatarPath.empty() && !it->second.localAvatarPath.empty()) sm.localAvatarPath = it->second.localAvatarPath;
            it = members_.erase(it);
            removedAny = true;
        } else {
            ++it;
        }
    }
    if (removedAny) {
        RecomputeSlotsLocked();
    }
}

void MemberAudioHub::SetDesktopWasapiStatus(bool active, uint32_t pid, const std::string& lastError) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.desktopWasapiActive = active;
    status_.desktopCapturedPid = pid;
    if (!active) {
        status_.desktopWasapiPeak = 0.0f;
    }
    if (!lastError.empty()) {
        status_.desktopLastError = lastError;
    }
}

void MemberAudioHub::ReportDesktopWasapiActivity(uint32_t frames, float peak) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.desktopWasapiFrames += frames;
    status_.desktopWasapiPeak = std::max(peak, status_.desktopWasapiPeak * 0.85f);
}

void MemberAudioHub::SetMockActive(bool active) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.mockActive = active;
    if (!active) {
        for (auto it = members_.begin(); it != members_.end();) {
            if (it->second.sourceKind == SourceKind::Mock) {
                it = members_.erase(it);
            } else {
                ++it;
            }
        }
        RecomputeSlotsLocked();
    }
}

void MemberAudioHub::SetRecordingStatus(const RecordingStatus& status) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.recording = status;
}

void MemberAudioHub::UpsertWebTracks(const std::vector<MemberInfo>& members,
                                     const std::map<uint16_t, std::string>& webSlotToMemberId) {
    const uint64_t now = NowSteadyNs();
    std::lock_guard<std::mutex> lock(mutex_);
    webSlotMap_ = webSlotToMemberId;

    std::set<std::string> seen;
    for (const auto& incoming : members) {
        if (incoming.id.empty()) continue;

        bool matchesSelf = incoming.isSelf || IsSelfMatchLocked(incoming.id, incoming.name);
        if (!matchesSelf) {
            for (const auto& alias : incoming.aliases) {
                if (IsSelfMatchLocked(alias, "")) {
                    matchesSelf = true;
                    break;
                }
            }
        }
        if (matchesSelf) {
            auto& sm = members_[kTrackIdSelf];
            sm.active = true;
            if (config_.selfMemberName.empty() && !incoming.name.empty()) sm.name = incoming.name;
            if (!incoming.avatarUrl.empty()) sm.avatarUrl = incoming.avatarUrl;
            sm.muted = incoming.muted;
            continue;
        }

        // Seamless alias migration (e.g. numeric Agora pid -> canonical 32-hex OOPZ uid)
        if (members_.find(incoming.id) == members_.end() && !incoming.aliases.empty()) {
            for (const auto& alias : incoming.aliases) {
                if (alias.empty() || alias == incoming.id || alias == kTrackIdSelf) continue;
                auto oldIt = members_.find(alias);
                if (oldIt != members_.end() && oldIt->second.sourceKind == SourceKind::WebBridge) {
                    MemberInfo migrated = std::move(oldIt->second);
                    migrated.id = incoming.id;
                    members_.erase(oldIt);
                    members_[incoming.id] = std::move(migrated);
                    break;
                }
            }
        }

        seen.insert(incoming.id);
        auto& m = members_[incoming.id];
        m.id = incoming.id;
        if (!incoming.name.empty()) m.name = incoming.name;
        if (!incoming.avatarUrl.empty()) m.avatarUrl = incoming.avatarUrl;
        if (!incoming.aliases.empty()) m.aliases = incoming.aliases;
        m.sourceKind = SourceKind::WebBridge;
        m.muted = incoming.muted;
        m.talking = incoming.talking;
        m.active = true;
        m.lastSeenNs = now;
        m.isSelf = false;
        auto git = config_.memberGainDb.find(m.id);
        m.gainDb = (git != config_.memberGainDb.end()) ? git->second : 0.0f;
        auto mit = config_.memberMuted.find(m.id);
        m.userMuted = (mit != config_.memberMuted.end()) ? mit->second : false;
    }

    for (auto& [id, m] : members_) {
        if (id == kTrackIdSelf) continue;
        if (m.sourceKind == SourceKind::WebBridge && seen.find(id) == seen.end()) {
            m.active = false;
            m.talking = false;
        }
    }

    RecomputeSlotsLocked();
    EmitActiveSpeakersIfChangedLocked(SourceKind::WebBridge, now);
}

void MemberAudioHub::UpsertDesktopMembers(const std::vector<MemberInfo>& members) {
    const uint64_t now = NowSteadyNs();
    std::lock_guard<std::mutex> lock(mutex_);

    std::set<std::string> seen;
    for (const auto& incoming : members) {
        if (incoming.id.empty()) continue;
        seen.insert(incoming.id);

        // In Hybrid mode, enrich existing WebBridge member by matching name if present
        if (config_.captureMode == CaptureMode::Hybrid) {
            bool enriched = false;
            for (auto& [existingId, em] : members_) {
                if (em.sourceKind == SourceKind::WebBridge && !em.name.empty() && em.name == incoming.name) {
                    if (em.avatarUrl.empty() && !incoming.avatarUrl.empty()) {
                        em.avatarUrl = incoming.avatarUrl;
                        em.localAvatarPath = incoming.localAvatarPath;
                    }
                    enriched = true;
                    break;
                }
            }
            if (enriched) continue;
        }

        if (incoming.isSelf || IsSelfMatchLocked(incoming.id, incoming.name)) {
            auto& sm = members_[kTrackIdSelf];
            if (config_.selfMemberName.empty() && !incoming.name.empty()) sm.name = incoming.name;
            if (!incoming.avatarUrl.empty()) sm.avatarUrl = incoming.avatarUrl;
            if (!incoming.localAvatarPath.empty()) sm.localAvatarPath = incoming.localAvatarPath;
            sm.muted = incoming.muted;
            continue;
        }

        auto& m = members_[incoming.id];
        m.id = incoming.id;
        m.name = incoming.name;
        if (!incoming.avatarUrl.empty()) m.avatarUrl = incoming.avatarUrl;
        if (!incoming.localAvatarPath.empty()) m.localAvatarPath = incoming.localAvatarPath;
        m.sourceKind = SourceKind::DesktopClient;
        m.talking = incoming.talking;
        m.muted = incoming.muted;
        m.active = true;
        m.lastSeenNs = now;
        m.isSelf = incoming.isSelf ||
                   (!config_.selfMemberId.empty() && m.id == config_.selfMemberId) ||
                   (!config_.selfMemberName.empty() && m.name == config_.selfMemberName);
        auto git = config_.memberGainDb.find(m.id);
        m.gainDb = (git != config_.memberGainDb.end()) ? git->second : 0.0f;
        auto mit = config_.memberMuted.find(m.id);
        m.userMuted = (mit != config_.memberMuted.end()) ? mit->second : false;
    }

    for (auto& [id, m] : members_) {
        if (id == kTrackIdSelf) continue;
        if (m.sourceKind == SourceKind::DesktopClient && seen.find(id) == seen.end()) {
            m.active = false;
            m.talking = false;
        }
    }

    RecomputeSlotsLocked();
    if (!status_.mockActive && (config_.captureMode == CaptureMode::DesktopOnly ||
                                !status_.webBridgeConnected || !status_.webInVoice)) {
        EmitActiveSpeakersIfChangedLocked(SourceKind::DesktopClient, now);
    }
}

void MemberAudioHub::UpsertCloudMembers(const std::vector<MemberInfo>& members,
                                        const std::string& /*channelName*/) {
    const uint64_t now = NowSteadyNs();
    std::lock_guard<std::mutex> lock(mutex_);

    // If WebBridge or Desktop 10274 already actively drives members, only enrich avatars/self profile
    const bool hasRealtimeDesktop = status_.desktopWsConnected && status_.desktopWsMessages > 0;
    const bool hasRealtimeWeb = status_.webBridgeConnected && (status_.webInVoice || status_.webTrackCount > 0);

    std::set<std::string> seen;
    for (const auto& incoming : members) {
        if (incoming.id.empty()) continue;
        if (incoming.isSelf || IsSelfMatchLocked(incoming.id, incoming.name)) {
            auto& sm = members_[kTrackIdSelf];
            if (config_.selfMemberName.empty() && !incoming.name.empty()) sm.name = incoming.name;
            if (!incoming.avatarUrl.empty()) sm.avatarUrl = incoming.avatarUrl;
            continue;
        }

        // Enrich existing member matched by name or id (e.g. desktop_张三 -> add HTTPS avatar)
        bool enriched = false;
        for (auto& [eid, em] : members_) {
            if (eid == kTrackIdSelf) continue;
            if (eid == incoming.id || (!incoming.name.empty() && em.name == incoming.name)) {
                if (em.avatarUrl.empty() && !incoming.avatarUrl.empty()) {
                    em.avatarUrl = incoming.avatarUrl;
                }
                if (em.active) enriched = true;
            }
        }
        if (enriched || hasRealtimeWeb || hasRealtimeDesktop) continue;

        const std::string cloudId = "cloud_" + incoming.id;
        seen.insert(cloudId);
        auto& m = members_[cloudId];
        m.id = cloudId;
        m.name = incoming.name.empty() ? incoming.id : incoming.name;
        if (!incoming.avatarUrl.empty()) m.avatarUrl = incoming.avatarUrl;
        m.sourceKind = SourceKind::DesktopClient;
        m.active = true;
        m.lastSeenNs = now;
        m.isSelf = false;
        auto git = config_.memberGainDb.find(m.id);
        m.gainDb = (git != config_.memberGainDb.end()) ? git->second : 0.0f;
        auto mit = config_.memberMuted.find(m.id);
        m.userMuted = (mit != config_.memberMuted.end()) ? mit->second : false;
    }

    // Clear stale cloud_* entries when user leaves room or realtime source takes over
    for (auto it = members_.begin(); it != members_.end();) {
        if (it->first.rfind("cloud_", 0) == 0 &&
            (seen.find(it->first) == seen.end() || hasRealtimeWeb || hasRealtimeDesktop)) {
            it = members_.erase(it);
        } else {
            ++it;
        }
    }
    RecomputeSlotsLocked();
}

void MemberAudioHub::UpsertMockMembers(const std::vector<MemberInfo>& members) {
    const uint64_t now = NowSteadyNs();
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& incoming : members) {
        auto& m = members_[incoming.id];
        m.id = incoming.id;
        m.name = incoming.name;
        m.avatarUrl = incoming.avatarUrl;
        m.sourceKind = SourceKind::Mock;
        m.talking = incoming.talking;
        m.muted = incoming.muted;
        m.isSelf = false;
        m.active = true;
        m.lastSeenNs = now;
        auto git = config_.memberGainDb.find(m.id);
        m.gainDb = (git != config_.memberGainDb.end()) ? git->second : 0.0f;
        auto mit = config_.memberMuted.find(m.id);
        m.userMuted = (mit != config_.memberMuted.end()) ? mit->second : false;
    }
    RecomputeSlotsLocked();
    EmitActiveSpeakersIfChangedLocked(SourceKind::Mock, now);
}

void MemberAudioHub::ConvertAndResampleTo48kStereo(const float* in, uint32_t inFrames,
                                                   uint32_t inRate, uint16_t inChannels,
                                                   std::vector<float>& outStereo) {
    if (!in || inFrames == 0 || inRate == 0 || (inChannels != 1 && inChannels != 2)) {
        outStereo.clear();
        return;
    }

    if (inRate == kDefaultSampleRate) {
        outStereo.resize(static_cast<size_t>(inFrames) * 2);
        if (inChannels == 2) {
            std::copy(in, in + static_cast<size_t>(inFrames) * 2, outStereo.begin());
        } else {
            for (uint32_t i = 0; i < inFrames; ++i) {
                const float s = in[i];
                outStereo[i * 2] = s;
                outStereo[i * 2 + 1] = s;
            }
        }
        return;
    }

    const double ratio = static_cast<double>(kDefaultSampleRate) / static_cast<double>(inRate);
    const uint32_t outFrames = std::max<uint32_t>(1, static_cast<uint32_t>(std::llround(inFrames * ratio)));
    outStereo.resize(static_cast<size_t>(outFrames) * 2);

    for (uint32_t i = 0; i < outFrames; ++i) {
        const double srcPos = static_cast<double>(i) / ratio;
        const uint32_t idx0 = std::min<uint32_t>(static_cast<uint32_t>(srcPos), inFrames - 1);
        const uint32_t idx1 = std::min<uint32_t>(idx0 + 1, inFrames - 1);
        const float frac = static_cast<float>(srcPos - idx0);

        if (inChannels == 1) {
            const float s = in[idx0] * (1.0f - frac) + in[idx1] * frac;
            outStereo[i * 2] = s;
            outStereo[i * 2 + 1] = s;
        } else {
            const float l = in[idx0 * 2] * (1.0f - frac) + in[idx1 * 2] * frac;
            const float r = in[idx0 * 2 + 1] * (1.0f - frac) + in[idx1 * 2 + 1] * frac;
            outStereo[i * 2] = l;
            outStereo[i * 2 + 1] = r;
        }
    }
}

void MemberAudioHub::PushUnifiedSelfStereo(const float* stereoInterleaved,
                                           uint32_t frameCount,
                                           uint64_t timestampNs,
                                           SourceKind kind) {
    if (!stereoInterleaved || frameCount == 0) return;

    float gain = 1.0f;
    bool muted = false;
    std::string displayName = "我";

    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& m = members_[kTrackIdSelf];
        m.id = kTrackIdSelf;
        m.isSelf = true;
        m.active = true;
        m.sourceKind = kind;
        if (m.name.empty()) m.name = autoSelfName_.empty() ? "我" : autoSelfName_;
        displayName = m.name;
        gain = DbToLinear(m.gainDb);
        muted = m.userMuted;
        m.lastAudioNs = timestampNs;
        m.lastSeenNs = timestampNs;

        double sumSq = 0.0;
        float peak = 0.0f;
        const size_t total = static_cast<size_t>(frameCount) * 2;
        for (size_t i = 0; i < total; ++i) {
            const float v = std::fabs(stereoInterleaved[i]) * (muted ? 0.0f : gain);
            if (v > peak) peak = v;
            sumSq += static_cast<double>(v) * static_cast<double>(v);
        }
        const float rms = static_cast<float>(std::sqrt(sumSq / static_cast<double>(total)));
        m.rmsLevel = std::max(rms, m.rmsLevel * 0.65f);
        m.peakLevel = std::max(peak, m.peakLevel * 0.70f);
        m.talking = (rms > 0.012f) && !muted;
    }

    thread_local std::vector<float> scaled;
    const float* payload = stereoInterleaved;
    if (muted || std::fabs(gain - 1.0f) > 1e-4f) {
        const size_t total = static_cast<size_t>(frameCount) * 2;
        scaled.resize(total);
        if (muted) {
            std::fill(scaled.begin(), scaled.end(), 0.0f);
        } else {
            for (size_t i = 0; i < total; ++i) {
                scaled[i] = std::clamp(stereoInterleaved[i] * gain, -1.0f, 1.0f);
            }
        }
        payload = scaled.data();
    }

    StereoAudioChunk chunk;
    chunk.trackId = kTrackIdSelf;
    chunk.trackName = displayName + "_我";
    chunk.assignedSlot = 0;
    chunk.sourceKind = kind;
    chunk.stereoInterleaved = payload;
    chunk.frameCount = frameCount;
    chunk.timestampNs = timestampNs;
    DispatchToSinks(chunk);
}

void MemberAudioHub::PushSelfMicAudio48kStereo(const float* stereoInterleaved,
                                               uint32_t frameCount,
                                               uint64_t timestampNs) {
    if (!stereoInterleaved || frameCount == 0) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // If OOPZ Web is actively delivering the user's own mic track, prefer it (unified, zero double-audio)
        if (lastWebSelfAudioNs_ > 0 && timestampNs >= lastWebSelfAudioNs_ &&
            (timestampNs - lastWebSelfAudioNs_) < 500'000'000ull) {
            return;
        }
    }
    PushUnifiedSelfStereo(stereoInterleaved, frameCount, timestampNs, SourceKind::DesktopClient);
}

void MemberAudioHub::PushWebAudioFrame(uint16_t webSlot, const float* samples, uint32_t frameCount,
                                       uint32_t sampleRate, uint16_t channels, uint64_t timestampNs) {
    if (!IsSourceAllowed(SourceKind::WebBridge)) return;

    thread_local std::vector<float> stereoBuf;
    ConvertAndResampleTo48kStereo(samples, frameCount, sampleRate, channels, stereoBuf);
    if (stereoBuf.empty()) return;

    // Reserved slot 0 = OOPZ Web local self microphone track
    if (webSlot == 0) {
        bool isCompanion = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            isCompanion = (config_.captureMode == CaptureMode::CompanionWebDesktop);
            status_.webAudioPackets += 1;
            if (!isCompanion) {
                lastWebSelfAudioNs_ = timestampNs;
                status_.webSelfAudioActive = true;
            }
        }
        // In Companion mode, the user's own mic comes from WasapiMicCapture (main PC mic), not the silent companion tab
        if (!isCompanion) {
            PushUnifiedSelfStereo(stereoBuf.data(), static_cast<uint32_t>(stereoBuf.size() / 2),
                                  timestampNs, SourceKind::WebBridge);
        }
        return;
    }

    std::string memberId;
    std::string fallbackName;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_.webAudioPackets += 1;
        auto it = webSlotMap_.find(webSlot);
        if (it == webSlotMap_.end() || it->second.empty()) {
            // Drop binary packets for unannounced/filtered placeholder slots instead of creating phantom WebUser-N tracks
            return;
        }
        memberId = it->second;
        auto mit = members_.find(memberId);
        if (mit != members_.end() && !mit->second.name.empty()) {
            fallbackName = mit->second.name;
        } else {
            fallbackName = memberId;
        }
    }

    PushMemberAudio48kStereo(memberId, fallbackName, SourceKind::WebBridge,
                             stereoBuf.data(), static_cast<uint32_t>(stereoBuf.size() / 2),
                             timestampNs);
}

void MemberAudioHub::PushMemberAudio48kStereo(const std::string& memberId,
                                              const std::string& fallbackName,
                                              SourceKind kind,
                                              const float* stereoInterleaved,
                                              uint32_t frameCount,
                                              uint64_t timestampNs) {
    if (!stereoInterleaved || frameCount == 0 || memberId.empty()) return;
    if (!IsSourceAllowed(kind)) return;

    // Compute RMS/peak and apply per-member gain/mute
    float gain = 1.0f;
    bool muted = false;
    int assignedSlot = 0;
    std::string displayName = fallbackName;
    bool stateChanged = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = members_.find(memberId);
        if (it == members_.end()) {
            MemberInfo m;
            m.id = memberId;
            m.name = fallbackName.empty() ? memberId : fallbackName;
            m.sourceKind = kind;
            m.active = true;
            m.lastSeenNs = timestampNs;
            auto git = config_.memberGainDb.find(memberId);
            m.gainDb = (git != config_.memberGainDb.end()) ? git->second : 0.0f;
            auto mit = config_.memberMuted.find(memberId);
            m.userMuted = (mit != config_.memberMuted.end()) ? mit->second : false;
            it = members_.emplace(memberId, std::move(m)).first;
            RecomputeSlotsLocked();
        }

        MemberInfo& m = it->second;
        if (m.isSelf) return;

        gain = DbToLinear(m.gainDb);
        muted = m.userMuted;
        assignedSlot = m.assignedSlot;
        displayName = m.name.empty() ? memberId : m.name;
        m.lastAudioNs = timestampNs;
        m.lastSeenNs = timestampNs;

        // Calculate raw energy for VU and WebBridge VAD talking flag
        double sumSq = 0.0;
        float peak = 0.0f;
        const size_t total = static_cast<size_t>(frameCount) * 2;
        for (size_t i = 0; i < total; ++i) {
            const float v = std::fabs(stereoInterleaved[i]) * (muted ? 0.0f : gain);
            if (v > peak) peak = v;
            sumSq += static_cast<double>(v) * static_cast<double>(v);
        }
        const float rms = static_cast<float>(std::sqrt(sumSq / static_cast<double>(total)));
        m.rmsLevel = std::max(rms, m.rmsLevel * 0.65f);
        m.peakLevel = std::max(peak, m.peakLevel * 0.70f);

        if (kind == SourceKind::WebBridge) {
            const bool nowTalking = (rms > 0.008f) && !muted;
            if (m.talking != nowTalking) {
                m.talking = nowTalking;
                stateChanged = true;
            }
        }
        if (stateChanged) {
            EmitActiveSpeakersIfChangedLocked(kind, timestampNs);
        }
    }

    thread_local std::vector<float> scaled;
    const float* payload = stereoInterleaved;
    if (muted || std::fabs(gain - 1.0f) > 1e-4f) {
        const size_t total = static_cast<size_t>(frameCount) * 2;
        scaled.resize(total);
        if (muted) {
            std::fill(scaled.begin(), scaled.end(), 0.0f);
        } else {
            for (size_t i = 0; i < total; ++i) {
                scaled[i] = std::clamp(stereoInterleaved[i] * gain, -1.0f, 1.0f);
            }
        }
        payload = scaled.data();
    }

    StereoAudioChunk chunk;
    chunk.trackId = memberId;
    chunk.trackName = displayName;
    chunk.assignedSlot = assignedSlot;
    chunk.sourceKind = kind;
    chunk.stereoInterleaved = payload;
    chunk.frameCount = frameCount;
    chunk.timestampNs = timestampNs;
    DispatchToSinks(chunk);
}

void MemberAudioHub::PushSyntheticTrack48kStereo(const std::string& specialTrackId,
                                                 const std::string& displayName,
                                                 SourceKind kind,
                                                 const float* stereoInterleaved,
                                                 uint32_t frameCount,
                                                 uint64_t timestampNs) {
    if (!stereoInterleaved || frameCount == 0) return;
    if (!IsSourceAllowed(kind)) return;

    StereoAudioChunk chunk;
    chunk.trackId = specialTrackId;
    chunk.trackName = displayName;
    chunk.assignedSlot = 0;
    chunk.sourceKind = kind;
    chunk.stereoInterleaved = stereoInterleaved;
    chunk.frameCount = frameCount;
    chunk.timestampNs = timestampNs;
    DispatchToSinks(chunk);
}

void MemberAudioHub::DispatchToSinks(const StereoAudioChunk& chunk) {
    std::vector<AudioSinkCallback> sinks;
    {
        std::lock_guard<std::mutex> lock(sinkMutex_);
        sinks.reserve(audioSinks_.size());
        for (const auto& [id, cb] : audioSinks_) {
            sinks.push_back(cb);
        }
    }
    for (const auto& cb : sinks) {
        if (cb) cb(chunk);
    }
}

void MemberAudioHub::EmitActiveSpeakersIfChangedLocked(SourceKind kind, uint64_t nowNs) {
    std::vector<std::string> activeIds;
    std::vector<std::string> activeNames;
    for (const auto& [id, m] : members_) {
        if (m.active && !m.isSelf && m.talking && m.sourceKind == kind) {
            activeIds.push_back(id);
            activeNames.push_back(m.name.empty() ? id : m.name);
        }
    }
    if (activeIds == lastEmittedActiveIds_) return;
    lastEmittedActiveIds_ = activeIds;

    ActiveSpeakersSnapshot snap;
    snap.memberIds = std::move(activeIds);
    snap.memberNames = std::move(activeNames);
    snap.sourceKind = kind;
    snap.timestampNs = nowNs;

    std::vector<SpeakerStateCallback> listeners;
    {
        std::lock_guard<std::mutex> lock(sinkMutex_);
        for (const auto& [id, cb] : speakerListeners_) {
            listeners.push_back(cb);
        }
    }
    for (const auto& cb : listeners) {
        if (cb) cb(snap);
    }
}

void MemberAudioHub::RecomputeSlotsLocked() {
    activeSlots_.clear();
    std::set<std::string> assignedMembers;

    // Step 1: Restore remembered bindings first
    for (const auto& b : config_.slotBindings) {
        if (b.slotIndex < 1 || b.slotIndex > kMaxSlots) continue;
        if (activeSlots_.count(b.slotIndex)) continue;

        std::string matchedId = b.memberId;
        std::string matchedName = b.memberName;

        // If memberId not directly present, try matching active member by name
        if (members_.find(matchedId) == members_.end() && !b.memberName.empty()) {
            for (const auto& [id, m] : members_) {
                if (m.active && !m.isSelf && m.name == b.memberName) {
                    matchedId = id;
                    matchedName = m.name;
                    break;
                }
            }
        }

        SlotBinding slot;
        slot.slotIndex = b.slotIndex;
        slot.memberId = matchedId;
        slot.memberName = matchedName;
        slot.remembered = b.remembered;
        activeSlots_[b.slotIndex] = slot;
        if (!matchedId.empty()) {
            assignedMembers.insert(matchedId);
        }
    }

    // Step 2: Determine which SourceKind should populate dynamic slots
    SourceKind preferred = SourceKind::Unknown;
    if (status_.mockActive) {
        preferred = SourceKind::Mock;
    } else if (config_.captureMode == CaptureMode::WebOnly ||
               config_.captureMode == CaptureMode::CompanionWebDesktop) {
        preferred = SourceKind::WebBridge;
    } else if (config_.captureMode == CaptureMode::DesktopOnly) {
        preferred = SourceKind::DesktopClient;
    } else if (status_.webBridgeConnected && (status_.webInVoice || status_.webTrackCount > 0)) {
        preferred = SourceKind::WebBridge;
    } else {
        preferred = SourceKind::DesktopClient;
    }

    // Reset all member assignedSlot before filling
    for (auto& [id, m] : members_) {
        m.assignedSlot = 0;
    }

    // Apply remembered slots onto members
    for (const auto& [slotIdx, b] : activeSlots_) {
        auto it = members_.find(b.memberId);
        if (it != members_.end() && !it->second.isSelf) {
            it->second.assignedSlot = slotIdx;
        }
    }

    // Step 3: Auto-assign remaining active members into free slots (1..kMaxSlots)
    for (auto& [id, m] : members_) {
        if (!m.active || m.isSelf) continue;
        if (preferred != SourceKind::Unknown && m.sourceKind != preferred) continue;
        if (m.assignedSlot != 0) continue;

        for (int s = 1; s <= kMaxSlots; ++s) {
            if (activeSlots_.find(s) == activeSlots_.end()) {
                SlotBinding dyn;
                dyn.slotIndex = s;
                dyn.memberId = id;
                dyn.memberName = m.name;
                dyn.remembered = false;
                activeSlots_[s] = dyn;
                m.assignedSlot = s;
                break;
            }
        }
    }
}

void MemberAudioHub::BindSlot(int slotIndex, const std::string& memberId, bool remember) {
    if (slotIndex < 1 || slotIndex > kMaxSlots) return;
    PluginConfig updated;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::string name = memberId;
        auto it = members_.find(memberId);
        if (it != members_.end() && !it->second.name.empty()) {
            name = it->second.name;
        }

        // Remove existing binding for same slot or same member
        auto& bindings = config_.slotBindings;
        bindings.erase(std::remove_if(bindings.begin(), bindings.end(),
            [&](const SlotBinding& b) {
                return b.slotIndex == slotIndex || (!memberId.empty() && b.memberId == memberId);
            }), bindings.end());

        if (!memberId.empty()) {
            SlotBinding nb;
            nb.slotIndex = slotIndex;
            nb.memberId = memberId;
            nb.memberName = name;
            nb.remembered = remember;
            bindings.push_back(nb);
        }
        RecomputeSlotsLocked();
        updated = config_;
    }
    configManager_.Update(updated, remember);
}

void MemberAudioHub::ClearSlot(int slotIndex, bool clearRemembered) {
    if (slotIndex < 1 || slotIndex > kMaxSlots) return;
    PluginConfig updated;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (clearRemembered) {
            auto& bindings = config_.slotBindings;
            bindings.erase(std::remove_if(bindings.begin(), bindings.end(),
                [&](const SlotBinding& b) { return b.slotIndex == slotIndex; }),
                bindings.end());
        }
        activeSlots_.erase(slotIndex);
        RecomputeSlotsLocked();
        updated = config_;
    }
    if (clearRemembered) {
        configManager_.Update(updated, true);
    }
}

void MemberAudioHub::SetMemberGainDb(const std::string& memberId, float gainDb) {
    gainDb = std::clamp(gainDb, -40.0f, 24.0f);
    PluginConfig updated;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        config_.memberGainDb[memberId] = gainDb;
        auto it = members_.find(memberId);
        if (it != members_.end()) {
            it->second.gainDb = gainDb;
        }
        updated = config_;
    }
    configManager_.Update(updated, true);
}

void MemberAudioHub::SetMemberMuted(const std::string& memberId, bool muted) {
    PluginConfig updated;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        config_.memberMuted[memberId] = muted;
        auto it = members_.find(memberId);
        if (it != members_.end()) {
            it->second.userMuted = muted;
        }
        updated = config_;
    }
    configManager_.Update(updated, true);
}

void MemberAudioHub::MarkMemberAsSelf(const std::string& memberId, const std::string& memberName) {
    PluginConfig updated;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        config_.selfMemberId = memberId;
        config_.selfMemberName = memberName;
        for (auto& [id, m] : members_) {
            m.isSelf = (!memberId.empty() && id == memberId) ||
                       (!memberName.empty() && m.name == memberName);
        }
        RecomputeSlotsLocked();
        updated = config_;
    }
    configManager_.Update(updated, true);
}

SystemStatus MemberAudioHub::GetSystemStatus() const {
    SystemStatus s;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        s = status_;
    }
    s.effectiveSource = GetEffectiveSource();
    return s;
}

ActiveSpeakersSnapshot MemberAudioHub::GetCurrentActiveSpeakers() const {
    const SourceKind eff = GetEffectiveSource();
    ActiveSpeakersSnapshot snap;
    snap.sourceKind = eff;
    snap.timestampNs = NowSteadyNs();
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [id, m] : members_) {
        if (m.active && !m.isSelf && m.talking &&
            (eff == SourceKind::Unknown || m.sourceKind == eff)) {
            snap.memberIds.push_back(id);
            snap.memberNames.push_back(m.name.empty() ? id : m.name);
        }
    }
    return snap;
}

std::vector<MemberInfo> MemberAudioHub::GetMembers() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<MemberInfo> list;
    list.reserve(members_.size());
    for (const auto& [id, m] : members_) {
        if (m.active) list.push_back(m);
    }
    std::sort(list.begin(), list.end(), [](const MemberInfo& a, const MemberInfo& b) {
        if ((a.id == kTrackIdSelf) != (b.id == kTrackIdSelf)) {
            return a.id == kTrackIdSelf;
        }
        if (a.assignedSlot != b.assignedSlot) {
            if (a.assignedSlot == 0) return false;
            if (b.assignedSlot == 0) return true;
            return a.assignedSlot < b.assignedSlot;
        }
        return a.name < b.name;
    });
    return list;
}

std::vector<SlotBinding> MemberAudioHub::GetEffectiveSlotBindings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<SlotBinding> out;
    for (int s = 1; s <= kMaxSlots; ++s) {
        auto it = activeSlots_.find(s);
        if (it != activeSlots_.end()) {
            out.push_back(it->second);
        } else {
            SlotBinding empty;
            empty.slotIndex = s;
            out.push_back(empty);
        }
    }
    return out;
}

std::string MemberAudioHub::ResolveMemberIdForSlot(int slotIndex) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = activeSlots_.find(slotIndex);
    if (it != activeSlots_.end()) return it->second.memberId;
    return {};
}

std::string MemberAudioHub::ResolveMemberIdForKey(const std::string& key) const {
    if (key.empty()) return {};
    std::lock_guard<std::mutex> lock(mutex_);
    if (members_.count(key)) return key;
    const std::string lower = ToLowerAscii(key);
    for (const auto& [id, m] : members_) {
        if (ToLowerAscii(m.name) == lower || ToLowerAscii(id) == lower) {
            return id;
        }
    }
    return key;
}

void MemberAudioHub::DecayLevels() {
    const uint64_t now = NowSteadyNs();
    std::lock_guard<std::mutex> lock(mutex_);
    if (lastWebSelfAudioNs_ > 0 && now >= lastWebSelfAudioNs_ &&
        (now - lastWebSelfAudioNs_) > 600'000'000ull) {
        status_.webSelfAudioActive = false;
    }
    for (auto& [id, m] : members_) {
        if (now - m.lastAudioNs > 100'000'000ull) {
            m.rmsLevel *= 0.72f;
            m.peakLevel *= 0.72f;
            if (m.rmsLevel < 0.001f) m.rmsLevel = 0.0f;
            if (m.peakLevel < 0.001f) m.peakLevel = 0.0f;
            if ((id == kTrackIdSelf || m.sourceKind == SourceKind::WebBridge) &&
                m.talking && (now - m.lastAudioNs > 350'000'000ull)) {
                m.talking = false;
            }
        }
    }
}

} // namespace oopz
