#include "core/DesktopSmartRouter.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace oopz {

DesktopSmartRouter::DesktopSmartRouter(ConfigManager& config, MemberAudioHub& hub)
    : config_(config), hub_(hub) {}

void DesktopSmartRouter::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    partialStereo_.clear();
    lookaheadQueue_.clear();
    prevActiveTargets_.clear();
    lastSpeakerId_.clear();
    lastSpeakerName_.clear();
    lastSpeakerNs_ = 0;
}

void DesktopSmartRouter::OnMembersUpdated(const std::vector<MemberInfo>& members, uint64_t timestampNs) {
    const auto cfg = config_.Get();
    std::lock_guard<std::mutex> lock(mutex_);

    std::set<std::string> present;
    for (const auto& m : members) {
        present.insert(m.id);
        auto& st = speakers_[m.id];
        st.id = m.id;
        st.name = m.name;
        st.isSelf = m.isSelf || hub_.IsSelfMember(m.id, m.name) ||
                    (!cfg.selfMemberId.empty() && m.id == cfg.selfMemberId) ||
                    (!cfg.selfMemberName.empty() && m.name == cfg.selfMemberName);

        if (m.talking && !st.isSelf) {
            if (!st.currentlyTalking) {
                st.firstTalkStartNs = timestampNs;
            }
            st.currentlyTalking = true;
            st.lastTalkSeenNs = timestampNs;
        } else {
            st.currentlyTalking = false;
        }
    }

    for (auto it = speakers_.begin(); it != speakers_.end();) {
        if (present.find(it->first) == present.end()) {
            if (it->first == lastSpeakerId_) {
                lastSpeakerId_.clear();
                lastSpeakerName_.clear();
                lastSpeakerNs_ = 0;
            }
            it = speakers_.erase(it);
        } else {
            ++it;
        }
    }
}

void DesktopSmartRouter::ProcessAudio48kStereo(const float* stereoInterleaved,
                                               uint32_t frameCount,
                                               uint64_t timestampNs) {
    if (!stereoInterleaved || frameCount == 0) return;
    if (!hub_.IsSourceAllowed(SourceKind::DesktopClient)) return;

    const auto cfg = config_.Get();
    std::lock_guard<std::mutex> lock(mutex_);

    partialStereo_.insert(partialStereo_.end(), stereoInterleaved,
                          stereoInterleaved + static_cast<size_t>(frameCount) * 2);

    const size_t blockSamples = static_cast<size_t>(kFrameBlockSamples) * 2;
    const size_t targetLookaheadBlocks = static_cast<size_t>(std::clamp(cfg.desktopLookaheadMs, 0, 300) / 10);

    while (partialStereo_.size() >= blockSamples) {
        PendingBlock blk;
        blk.stereo.assign(partialStereo_.begin(), partialStereo_.begin() + static_cast<ptrdiff_t>(blockSamples));
        blk.timestampNs = timestampNs;
        partialStereo_.erase(partialStereo_.begin(), partialStereo_.begin() + static_cast<ptrdiff_t>(blockSamples));

        lookaheadQueue_.push_back(std::move(blk));

        while (lookaheadQueue_.size() > targetLookaheadBlocks) {
            PendingBlock ready = std::move(lookaheadQueue_.front());
            lookaheadQueue_.pop_front();
            RouteBlockLocked(ready, cfg);
        }
    }
}

void DesktopSmartRouter::RouteBlockLocked(const PendingBlock& block, const PluginConfig& cfg) {
    const uint64_t nowNs = NowSteadyNs();
    const uint64_t tailHoldNs = static_cast<uint64_t>(std::clamp(cfg.desktopTailHoldMs, 0, 2000)) * 1'000'000ull;

    // Always emit full mix backup track
    hub_.PushSyntheticTrack48kStereo(kTrackIdFullMix, "OOPZ Full Mix", SourceKind::DesktopClient,
                                     block.stereo.data(), kFrameBlockSamples, block.timestampNs);

    // Collect currently active remote speakers (including tail-hold window)
    std::vector<const SpeakerTrackState*> allRemote;
    std::vector<const SpeakerTrackState*> active;
    for (const auto& [id, st] : speakers_) {
        if (st.isSelf) continue;
        allRemote.push_back(&st);
        const bool inTail = (st.lastTalkSeenNs > 0) && (nowNs >= st.lastTalkSeenNs) &&
                            ((nowNs - st.lastTalkSeenNs) <= tailHoldNs);
        if (st.currentlyTalking || inTail) {
            active.push_back(&st);
        }
    }

    // Sort deterministically by firstTalkStartNs (for PrimarySpeakerOnly)
    std::sort(active.begin(), active.end(), [](const SpeakerTrackState* a, const SpeakerTrackState* b) {
        if (a->firstTalkStartNs != b->firstTalkStartNs) return a->firstTalkStartNs < b->firstTalkStartNs;
        return a->id < b->id;
    });

    std::map<std::string, bool> nextActive;

    if (active.empty()) {
        // Check if block actually carries non-trivial audio energy
        float peak = 0.0f;
        for (float s : block.stereo) {
            float a = std::fabs(s);
            if (a > peak) peak = a;
        }
        if (peak > 0.0005f) {
            if (allRemote.size() == 1) {
                // Only 1 remote teammate in room -> never drop audio due to 10274 talking-flag lag
                const auto* sp = allRemote[0];
                nextActive[sp->id] = true;
                ApplyAntiClickAndEmit(sp->id, sp->name, block.stereo, block.timestampNs, false);
            } else if (!lastSpeakerId_.empty() && speakers_.count(lastSpeakerId_) > 0 &&
                       nowNs >= lastSpeakerNs_ && (nowNs - lastSpeakerNs_) <= 2'500'000'000ull) {
                // Bridge brief talking-flag dips cleanly to the most recent speaker
                nextActive[lastSpeakerId_] = true;
                ApplyAntiClickAndEmit(lastSpeakerId_, lastSpeakerName_, block.stereo, block.timestampNs, false);
            } else if (cfg.overlapPolicy == OverlapPolicy::DuplicateToSpeakers && !allRemote.empty()) {
                // Prevent black-hole audio drops during the initial 100-300ms before 10274 flips talking=true
                for (const auto* sp : allRemote) {
                    nextActive[sp->id] = true;
                    ApplyAntiClickAndEmit(sp->id, sp->name, block.stereo, block.timestampNs, false);
                }
            } else {
                nextActive[kTrackIdUnassigned] = true;
                ApplyAntiClickAndEmit(kTrackIdUnassigned, "Unassigned", block.stereo, block.timestampNs, true);
            }
        }
    } else if (active.size() == 1) {
        const auto* sp = active[0];
        lastSpeakerId_ = sp->id;
        lastSpeakerName_ = sp->name;
        lastSpeakerNs_ = nowNs;
        nextActive[sp->id] = true;
        ApplyAntiClickAndEmit(sp->id, sp->name, block.stereo, block.timestampNs, false);
    } else {
        // Multi-speaker overlap (>= 2 speakers)
        lastSpeakerId_ = active[0]->id;
        lastSpeakerName_ = active[0]->name;
        lastSpeakerNs_ = nowNs;
        switch (cfg.overlapPolicy) {
            case OverlapPolicy::DedicatedOverlapTrack: {
                nextActive[kTrackIdOverlap] = true;
                ApplyAntiClickAndEmit(kTrackIdOverlap, "Overlap Mix", block.stereo, block.timestampNs, true);
                break;
            }
            case OverlapPolicy::DuplicateToSpeakers: {
                for (const auto* sp : active) {
                    nextActive[sp->id] = true;
                    ApplyAntiClickAndEmit(sp->id, sp->name, block.stereo, block.timestampNs, false);
                }
                break;
            }
            case OverlapPolicy::PrimarySpeakerOnly: {
                const auto* primary = active[0];
                nextActive[primary->id] = true;
                ApplyAntiClickAndEmit(primary->id, primary->name, block.stereo, block.timestampNs, false);
                break;
            }
        }
    }

    prevActiveTargets_ = std::move(nextActive);
}

void DesktopSmartRouter::ApplyAntiClickAndEmit(const std::string& targetKey,
                                               const std::string& targetName,
                                               const std::vector<float>& stereo,
                                               uint64_t tsNs,
                                               bool isSynthetic) {
    const bool wasActive = prevActiveTargets_.count(targetKey) > 0;
    const float* dataPtr = stereo.data();
    std::vector<float> ramped;

    if (!wasActive) {
        // 5ms (240 frames @ 48kHz) linear fade-in to prevent click pops on route switch
        ramped = stereo;
        const uint32_t rampFrames = std::min<uint32_t>(240, kFrameBlockSamples);
        for (uint32_t i = 0; i < rampFrames; ++i) {
            const float g = static_cast<float>(i) / static_cast<float>(rampFrames);
            ramped[i * 2] *= g;
            ramped[i * 2 + 1] *= g;
        }
        dataPtr = ramped.data();
    }

    if (isSynthetic) {
        hub_.PushSyntheticTrack48kStereo(targetKey, targetName, SourceKind::DesktopClient,
                                         dataPtr, kFrameBlockSamples, tsNs);
    } else {
        hub_.PushMemberAudio48kStereo(targetKey, targetName, SourceKind::DesktopClient,
                                      dataPtr, kFrameBlockSamples, tsNs);
    }
}

} // namespace oopz
