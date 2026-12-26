#include "obs/ObsAutoTrackSync.h"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <algorithm>
#include <chrono>
#include <set>
#include <vector>

namespace oopz {

namespace {

uint64_t NowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

struct ManagedItemInfo {
    obs_sceneitem_t* item = nullptr;
    obs_source_t* source = nullptr;
    std::string memberId;
    std::string currentName;
};

bool CollectManagedEnum(obs_scene_t*, obs_sceneitem_t* item, void* param) {
    auto* list = static_cast<std::vector<ManagedItemInfo>*>(param);
    obs_source_t* src = obs_sceneitem_get_source(item);
    if (!src) return true;

    obs_data_t* settings = obs_source_get_settings(src);
    if (!settings) return true;
    const bool managed = obs_data_get_bool(settings, "oopz_managed");
    if (managed) {
        ManagedItemInfo info;
        info.item = item;
        info.source = src;
        const char* mid = obs_data_get_string(settings, "oopz_member_id");
        info.memberId = mid ? mid : "";
        const char* nm = obs_source_get_name(src);
        info.currentName = nm ? nm : "";
        list->push_back(std::move(info));
    }
    obs_data_release(settings);
    return true;
}

bool CleanupLegacyEnum(obs_scene_t*, obs_sceneitem_t* item, void*) {
    obs_source_t* src = obs_sceneitem_get_source(item);
    if (!src) return true;
    const char* name = obs_source_get_name(src);
    if (!name) return true;
    const std::string n(name);
    if (n == "OOPZ-总混音" || n == "OOPZ-好友1" || n == "OOPZ-好友2" ||
        n == "OOPZ-好友3" || n == "OOPZ-好友4") {
        obs_data_t* settings = obs_source_get_settings(src);
        bool managed = settings && obs_data_get_bool(settings, "oopz_managed");
        if (settings) obs_data_release(settings);
        if (!managed) {
            obs_sceneitem_remove(item);
        }
    }
    return true;
}

} // namespace

ObsAutoTrackSync::ObsAutoTrackSync(ConfigManager& config, MemberAudioHub& hub)
    : config_(config), hub_(hub) {}

void ObsAutoTrackSync::CleanupLegacyStaticSources() {
    obs_source_t* sceneSrc = obs_frontend_get_current_scene();
    if (!sceneSrc) return;
    obs_scene_t* scene = obs_scene_from_source(sceneSrc);
    if (scene) {
        obs_scene_enum_items(scene, CleanupLegacyEnum, nullptr);
    }
    obs_source_release(sceneSrc);
    legacyCleaned_ = true;
}

void ObsAutoTrackSync::SyncTick() {
    obs_source_t* sceneSrc = obs_frontend_get_current_scene();
    if (!sceneSrc) return;
    obs_scene_t* scene = obs_scene_from_source(sceneSrc);
    if (!scene) {
        obs_source_release(sceneSrc);
        return;
    }

    if (!legacyCleaned_) {
        obs_scene_enum_items(scene, CleanupLegacyEnum, nullptr);
        legacyCleaned_ = true;
    }

    const auto status = hub_.GetSystemStatus();
    const auto allMembers = hub_.GetMembers();

    const auto cfg = config_.Get();

    struct DesiredTrack {
        std::string memberId;
        std::string sourceId;
        std::string displayName;
        std::vector<std::string> aliases;
        bool isMixSource = false;
        MixSourceMode mixMode = MixSourceMode::AllMembers;
    };

    std::vector<DesiredTrack> desired;

    // 1. Always include Self ("我") first so user's own microphone has its own track
    bool addedSelf = false;
    for (const auto& m : allMembers) {
        if (m.id == kTrackIdSelf) {
            DesiredTrack dt;
            dt.memberId = kTrackIdSelf;
            dt.sourceId = "obs_oopz_member_source";
            dt.displayName = "OOPZ - " + (m.name.empty() ? "我" : m.name) + " (我)";
            desired.push_back(std::move(dt));
            addedSelf = true;
            break;
        }
    }
    if (!addedSelf) {
        DesiredTrack dt;
        dt.memberId = kTrackIdSelf;
        dt.sourceId = "obs_oopz_member_source";
        dt.displayName = "OOPZ - 我 (麦克风)";
        desired.push_back(std::move(dt));
    }

    // 2. Add every active remote teammate in the OOPZ room (1 player = 1 track!)
    int remoteCount = 0;
    for (const auto& m : allMembers) {
        if (m.id == kTrackIdSelf || m.isSelf) continue;
        DesiredTrack dt;
        dt.memberId = m.id;
        dt.sourceId = "obs_oopz_member_source";
        dt.displayName = "OOPZ - " + (m.name.empty() ? m.id : m.name);
        dt.aliases = m.aliases;
        desired.push_back(std::move(dt));
        ++remoteCount;
    }

    // 3. Only in Desktop/Auto mode (NOT WebOnly/Companion), provide temporary desktop fallback track
    const bool allowDesktopFallback =
        (cfg.captureMode == CaptureMode::DesktopOnly || cfg.captureMode == CaptureMode::AutoWebFirst);
    if (allowDesktopFallback && remoteCount == 0 && status.desktopWasapiActive &&
        !status.webBridgeConnected && !status.mockActive) {
        DesiredTrack dt;
        dt.memberId = kTrackIdFullMix;
        dt.sourceId = "obs_oopz_mix_source";
        dt.displayName = "OOPZ - 语音频道";
        dt.isMixSource = true;
        dt.mixMode = MixSourceMode::AllMembers;
        desired.push_back(std::move(dt));
    }

    // 4. If user explicitly selected DedicatedOverlapTrack in desktop mode with >= 2 remote teammates,
    // automatically provide the overlap/unassigned OBS source so overlapping speech is NEVER dropped!
    if (allowDesktopFallback && remoteCount >= 2 && cfg.overlapPolicy == OverlapPolicy::DedicatedOverlapTrack &&
        !status.webBridgeConnected && !status.mockActive) {
        DesiredTrack dt;
        dt.memberId = kTrackIdOverlap;
        dt.sourceId = "obs_oopz_mix_source";
        dt.displayName = "OOPZ - 多人叠麦";
        dt.isMixSource = true;
        dt.mixMode = MixSourceMode::OverlapAndUnassigned;
        desired.push_back(std::move(dt));
    }

    // Collect currently managed items in scene
    std::vector<ManagedItemInfo> existing;
    obs_scene_enum_items(scene, CollectManagedEnum, &existing);

    std::map<std::string, ManagedItemInfo> existingById;
    for (const auto& e : existing) {
        if (!e.memberId.empty()) existingById[e.memberId] = e;
    }

    const uint64_t nowMs = NowMs();
    std::set<std::string> desiredIds;

    // Create or update desired tracks
    for (size_t idx = 0; idx < desired.size(); ++idx) {
        const auto& dt = desired[idx];
        desiredIds.insert(dt.memberId);
        missingSinceMs_.erase(dt.memberId);

        // Assign initial OBS audio track ONLY on newly created sources (never override user's manual checkboxes!):
        // Dedicated track = Track 2 (idx=0 self), Track 3 (idx=1), Track 4 (idx=2), Track 5 (idx=3), Track 6 (idx>=4).
        // Only include Track 1 (bit 0) if user explicitly enabled autoAssignTrack1Master in settings.
        const uint32_t dedicatedBit = static_cast<uint32_t>(std::min<size_t>(idx + 1, 5));
        const uint32_t initialMixerMask = cfg.autoAssignTrack1Master
                                              ? ((1u << 0) | (1u << dedicatedBit))
                                              : (1u << dedicatedBit);

        auto it = existingById.find(dt.memberId);
        if (it == existingById.end() && !dt.isMixSource && !dt.aliases.empty()) {
            // Migrate an existing OBS source in-place when numeric pid resolves to canonical hex uid
            for (const auto& alias : dt.aliases) {
                if (alias.empty() || alias == dt.memberId) continue;
                auto aliasIt = existingById.find(alias);
                if (aliasIt != existingById.end()) {
                    obs_data_t* ms = obs_source_get_settings(aliasIt->second.source);
                    if (ms) {
                        obs_data_set_string(ms, "oopz_member_id", dt.memberId.c_str());
                        obs_data_set_string(ms, "member_key", dt.memberId.c_str());
                        obs_source_update(aliasIt->second.source, ms);
                        obs_data_release(ms);
                    }
                    if (aliasIt->second.currentName != dt.displayName) {
                        obs_source_set_name(aliasIt->second.source, dt.displayName.c_str());
                        aliasIt->second.currentName = dt.displayName;
                    }
                    aliasIt->second.memberId = dt.memberId;
                    desiredIds.insert(alias);
                    missingSinceMs_.erase(alias);
                    it = aliasIt;
                    break;
                }
            }
        }
        if (it != existingById.end()) {
            // Update display name if player's real OOPZ nickname arrived/changed
            if (it->second.currentName != dt.displayName) {
                obs_source_set_name(it->second.source, dt.displayName.c_str());
            }
            // Do NOT force-overwrite obs_source_set_audio_mixers on existing sources so user's
            // manual Track 1-6 checkbox choices in OBS Advanced Audio Properties are always preserved.
            continue;
        }

        // Check if a source with the same name already exists globally
        obs_data_t* s = obs_data_create();
        obs_data_set_bool(s, "oopz_managed", true);
        obs_data_set_string(s, "oopz_member_id", dt.memberId.c_str());
        if (dt.isMixSource) {
            obs_data_set_int(s, "mix_mode", static_cast<int>(dt.mixMode));
            obs_data_set_double(s, "gain_db", 0.0);
        } else {
            obs_data_set_int(s, "bind_mode", 1); // ByMemberKey (exact memberId!)
            obs_data_set_string(s, "member_key", dt.memberId.c_str());
            obs_data_set_double(s, "gain_db", 0.0);
        }

        // Make unique source name if user already had an unrelated source of the same name
        std::string finalName = dt.displayName;
        obs_source_t* conflict = obs_get_source_by_name(finalName.c_str());
        if (conflict) {
            obs_data_t* cs = obs_source_get_settings(conflict);
            const bool isOurs = cs && obs_data_get_bool(cs, "oopz_managed");
            if (cs) obs_data_release(cs);
            if (isOurs) {
                obs_source_update(conflict, s);
                obs_scene_add(scene, conflict);
                obs_source_release(conflict);
                obs_data_release(s);
                continue;
            }
            obs_source_release(conflict);
            finalName += " #" + std::to_string(idx + 1);
        }

        obs_source_t* created = obs_source_create(dt.sourceId.c_str(), finalName.c_str(), s, nullptr);
        if (created) {
            obs_source_set_audio_mixers(created, initialMixerMask);
            obs_scene_add(scene, created);
            obs_source_release(created);
        }
        obs_data_release(s);
    }

    // Remove managed tracks whose members have left the room (with 3.5s grace period to avoid flicker)
    for (const auto& e : existing) {
        if (e.memberId.empty() || desiredIds.count(e.memberId) > 0) continue;
        auto& firstMissing = missingSinceMs_[e.memberId];
        if (firstMissing == 0) {
            firstMissing = nowMs;
        } else if (nowMs - firstMissing >= 3500) {
            obs_sceneitem_remove(e.item);
            missingSinceMs_.erase(e.memberId);
        }
    }

    obs_source_release(sceneSrc);
}

} // namespace oopz
