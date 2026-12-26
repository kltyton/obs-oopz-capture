#pragma once

#include "config/ConfigManager.h"
#include "core/Types.h"

#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace oopz {

struct StereoAudioChunk {
    std::string trackId;   // memberId, kTrackIdFullMix, kTrackIdOverlap, or kTrackIdUnassigned
    std::string trackName; // human-readable label
    int assignedSlot = 0;  // 1..16 or 0
    SourceKind sourceKind = SourceKind::Unknown;
    const float* stereoInterleaved = nullptr; // L, R, L, R ... at 48kHz
    uint32_t frameCount = 0;
    uint64_t timestampNs = 0;
};

struct ActiveSpeakersSnapshot {
    std::vector<std::string> memberIds;
    std::vector<std::string> memberNames;
    SourceKind sourceKind = SourceKind::Unknown;
    uint64_t timestampNs = 0;
};

class MemberAudioHub {
public:
    using AudioSinkCallback = std::function<void(const StereoAudioChunk&)>;
    using SpeakerStateCallback = std::function<void(const ActiveSpeakersSnapshot&)>;

    explicit MemberAudioHub(ConfigManager& configManager);

    // Sink registration (returns handle ID for removal)
    uint64_t AddAudioSink(AudioSinkCallback cb);
    void RemoveAudioSink(uint64_t handleId);

    uint64_t AddSpeakerStateListener(SpeakerStateCallback cb);
    void RemoveSpeakerStateListener(uint64_t handleId);

    // Source status updates
    void SetWebAppStatus(bool launched, const std::string& lastError);
    void SetWebBridgeStatus(bool connected, bool inVoice, const std::string& channelName, int trackCount);
    void SetDesktopWsStatus(bool connected, bool inVoice, const std::string& lastError, bool incrementMsgCount = false);
    void SetDesktopLocalVoiceState(bool inVoiceRoom);
    void SetDesktopOverlayPendingRestart(bool pending);
    void SetCloudApiStatus(bool connected, bool inVoice, const std::string& channelName,
                           const std::string& statusText, const std::string& lastError);
    void SetAutoDetectedSelfProfile(const std::string& uid, const std::string& name,
                                    const std::string& avatarUrl, const std::string& localAvatarPath = "",
                                    const std::vector<std::string>& extraAliases = {});
    void SetDesktopWasapiStatus(bool active, uint32_t pid, const std::string& lastError);
    void ReportDesktopWasapiActivity(uint32_t frames, float peak);
    void SetMockActive(bool active);
    void SetRecordingStatus(const RecordingStatus& status);

    // Member state updates
    void UpsertWebTracks(const std::vector<MemberInfo>& members,
                         const std::map<uint16_t, std::string>& webSlotToMemberId);
    void UpsertDesktopMembers(const std::vector<MemberInfo>& members);
    void UpsertCloudMembers(const std::vector<MemberInfo>& members, const std::string& channelName);
    void UpsertMockMembers(const std::vector<MemberInfo>& members);

    // Audio ingress
    void PushSelfMicAudio48kStereo(const float* stereoInterleaved, uint32_t frameCount, uint64_t timestampNs);
    void PushWebAudioFrame(uint16_t webSlot, const float* samples, uint32_t frameCount,
                           uint32_t sampleRate, uint16_t channels, uint64_t timestampNs);
    void PushMemberAudio48kStereo(const std::string& memberId, const std::string& fallbackName,
                                  SourceKind kind, const float* stereoInterleaved,
                                  uint32_t frameCount, uint64_t timestampNs);
    void PushSyntheticTrack48kStereo(const std::string& specialTrackId, const std::string& displayName,
                                     SourceKind kind, const float* stereoInterleaved,
                                     uint32_t frameCount, uint64_t timestampNs);

    // Slot & member control actions (from Control Panel or OBS properties)
    void BindSlot(int slotIndex, const std::string& memberId, bool remember);
    void ClearSlot(int slotIndex, bool clearRemembered);
    void SetMemberGainDb(const std::string& memberId, float gainDb);
    void SetMemberMuted(const std::string& memberId, bool muted);
    void MarkMemberAsSelf(const std::string& memberId, const std::string& memberName);

    // Queries
    SourceKind GetEffectiveSource() const;
    bool IsSourceAllowed(SourceKind kind) const;
    bool IsSelfMember(const std::string& memberId, const std::string& memberName) const;
    SystemStatus GetSystemStatus() const;
    ActiveSpeakersSnapshot GetCurrentActiveSpeakers() const;
    std::vector<MemberInfo> GetMembers() const;
    std::vector<SlotBinding> GetEffectiveSlotBindings() const;
    std::string ResolveMemberIdForSlot(int slotIndex) const;
    std::string ResolveMemberIdForKey(const std::string& key) const;
    void DecayLevels(); // Called periodically (e.g. 20Hz) to smoothly decay VU meters

    void ApplyConfig(const PluginConfig& cfg);

private:
    bool IsSelfMatchLocked(const std::string& id, const std::string& name) const;
    void PushUnifiedSelfStereo(const float* stereoInterleaved, uint32_t frameCount,
                               uint64_t timestampNs, SourceKind kind);
    void RecomputeSlotsLocked();
    void EmitActiveSpeakersIfChangedLocked(SourceKind kind, uint64_t nowNs);
    void DispatchToSinks(const StereoAudioChunk& chunk);
    static void ConvertAndResampleTo48kStereo(const float* in, uint32_t inFrames,
                                              uint32_t inRate, uint16_t inChannels,
                                              std::vector<float>& outStereo);

    ConfigManager& configManager_;

    mutable std::mutex mutex_;
    PluginConfig config_;
    SystemStatus status_;
    std::string autoSelfUid_;
    std::string autoSelfName_;
    std::set<std::string> autoSelfAliases_;
    uint64_t lastWebSelfAudioNs_ = 0;

    std::map<std::string, MemberInfo> members_;
    std::map<uint16_t, std::string> webSlotMap_;
    std::map<int, SlotBinding> activeSlots_; // slotIndex 1..16 -> binding

    std::vector<std::string> lastEmittedActiveIds_;

    mutable std::mutex sinkMutex_;
    uint64_t nextSinkId_ = 1;
    std::map<uint64_t, AudioSinkCallback> audioSinks_;
    std::map<uint64_t, SpeakerStateCallback> speakerListeners_;
};

} // namespace oopz
