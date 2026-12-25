#pragma once

#include "config/ConfigManager.h"
#include "core/MemberAudioHub.h"

#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace oopz {

// Zero-risk Desktop Client Smart Audio Router:
// Combines WASAPI process loopback audio with ws://127.0.0.1:10274/ speaking states,
// applying lookahead delay compensation, tail-hold anti-truncation, 5ms anti-click
// crossfades, and configurable overlap policies.
class DesktopSmartRouter {
public:
    DesktopSmartRouter(ConfigManager& config, MemberAudioHub& hub);

    void OnMembersUpdated(const std::vector<MemberInfo>& members, uint64_t timestampNs);
    void ProcessAudio48kStereo(const float* stereoInterleaved, uint32_t frameCount, uint64_t timestampNs);
    void Reset();

private:
    struct SpeakerTrackState {
        std::string id;
        std::string name;
        bool currentlyTalking = false;
        bool isSelf = false;
        uint64_t firstTalkStartNs = 0;
        uint64_t lastTalkSeenNs = 0;
    };

    struct PendingBlock {
        std::vector<float> stereo; // 480 * 2 floats (10ms)
        uint64_t timestampNs = 0;
    };

    void RouteBlockLocked(const PendingBlock& block, const PluginConfig& cfg);
    void ApplyAntiClickAndEmit(const std::string& targetKey, const std::string& targetName,
                               const std::vector<float>& stereo, uint64_t tsNs,
                               bool isSynthetic);

    ConfigManager& config_;
    MemberAudioHub& hub_;

    std::mutex mutex_;
    std::map<std::string, SpeakerTrackState> speakers_;
    std::vector<float> partialStereo_;
    std::deque<PendingBlock> lookaheadQueue_;

    // Track last active target keys to smooth transitions with 5ms fade-in
    std::map<std::string, bool> prevActiveTargets_;
    std::string lastSpeakerId_;
    std::string lastSpeakerName_;
    uint64_t lastSpeakerNs_ = 0;
};

} // namespace oopz
