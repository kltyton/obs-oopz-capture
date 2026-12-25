#pragma once

#include "core/Types.h"

#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace oopz {

class SpeakerMarkerExporter {
public:
    using ObsChapterCallback = std::function<void(const std::string& chapterName)>;

    void SetObsChapterCallback(ObsChapterCallback cb);

    void BeginSession(const PluginConfig& cfg);
    void OnActiveSpeakersChanged(uint64_t elapsedMs,
                                 const std::vector<std::string>& memberIds,
                                 const std::vector<std::string>& memberNames,
                                 SourceKind sourceKind);
    void EndSession(uint64_t totalElapsedMs);

    bool ExportAll(const std::filesystem::path& sessionDir,
                   const std::string& associatedVideoPath,
                   const PluginConfig& cfg) const;

    std::vector<SpeakingSegment> GetProcessedSegments(const PluginConfig& cfg) const;
    int GetSegmentCount() const;

    static std::string FormatSrtTime(uint64_t ms);

private:
    void CloseCurrentLocked(uint64_t elapsedMs);

    mutable std::mutex mutex_;
    PluginConfig sessionCfg_;
    ObsChapterCallback chapterCb_;
    bool active_ = false;

    bool hasOpenSegment_ = false;
    SpeakingSegment current_;
    std::vector<SpeakingSegment> rawSegments_;
    uint64_t lastChapterMs_ = 0;
    bool hasLastChapter_ = false;
};

} // namespace oopz
