#pragma once

#include "config/ConfigManager.h"
#include "core/MemberAudioHub.h"

#include <cstdint>
#include <map>
#include <string>

namespace oopz {

// Automatically synchronizes OBS scene audio sources with live OOPZ room members (including self).
// Runs on the Qt/OBS UI main thread via timer: 1 member -> 1 OBS track, N members -> N OBS tracks,
// automatically named after each player's real OOPZ nickname and routed to separate OBS mixer tracks.
class ObsAutoTrackSync {
public:
    ObsAutoTrackSync(ConfigManager& config, MemberAudioHub& hub);

    // Must be called on the OBS UI main thread (e.g. every 500ms).
    void SyncTick();

    // Removes obsolete static sources from older plugin versions (e.g. OOPZ-好友1..4).
    void CleanupLegacyStaticSources();

private:
    ConfigManager& config_;
    MemberAudioHub& hub_;
    std::map<std::string, uint64_t> missingSinceMs_;
    bool legacyCleaned_ = false;
};

} // namespace oopz
