#include "export/SpeakerMarkerExporter.h"

#include <cstdio>
#include <fstream>
#include <iomanip>
#include <map>
#include <nlohmann/json.hpp>
#include <sstream>

namespace oopz {

void SpeakerMarkerExporter::SetObsChapterCallback(ObsChapterCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    chapterCb_ = std::move(cb);
}

void SpeakerMarkerExporter::BeginSession(const PluginConfig& cfg) {
    std::lock_guard<std::mutex> lock(mutex_);
    sessionCfg_ = cfg;
    active_ = true;
    hasOpenSegment_ = false;
    rawSegments_.clear();
    lastChapterMs_ = 0;
    hasLastChapter_ = false;
}

void SpeakerMarkerExporter::CloseCurrentLocked(uint64_t elapsedMs) {
    if (!hasOpenSegment_) return;
    current_.endMs = std::max(current_.startMs, elapsedMs);
    rawSegments_.push_back(current_);
    hasOpenSegment_ = false;
}

void SpeakerMarkerExporter::OnActiveSpeakersChanged(uint64_t elapsedMs,
                                                    const std::vector<std::string>& memberIds,
                                                    const std::vector<std::string>& memberNames,
                                                    SourceKind sourceKind) {
    std::string chapterToEmit;
    ObsChapterCallback cb;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!active_) return;

        // Check if active set is identical to currently open segment
        if (hasOpenSegment_) {
            if (!current_.isOverlap && memberIds.size() == 1 && current_.memberId == memberIds[0]) {
                return;
            }
            if (current_.isOverlap && memberIds.size() > 1 && current_.overlapMembers == memberNames) {
                return;
            }
            CloseCurrentLocked(elapsedMs);
        }

        if (memberIds.empty()) return;

        current_ = SpeakingSegment{};
        current_.startMs = elapsedMs;
        current_.endMs = elapsedMs;
        current_.sourceKind = sourceKind;

        if (memberIds.size() == 1) {
            current_.isOverlap = false;
            current_.memberId = memberIds[0];
            current_.memberName = memberNames.empty() ? memberIds[0] : memberNames[0];
        } else {
            current_.isOverlap = true;
            current_.memberId = kTrackIdOverlap;
            current_.overlapMembers = memberNames;
            std::ostringstream oss;
            for (size_t i = 0; i < memberNames.size(); ++i) {
                if (i > 0) oss << " + ";
                oss << memberNames[i];
            }
            current_.memberName = oss.str();
        }
        hasOpenSegment_ = true;

        if (sessionCfg_.writeObsChapters && chapterCb_) {
            const uint64_t minIntervalMs =
                static_cast<uint64_t>(std::max(1, sessionCfg_.chapterMinIntervalSec)) * 1000ull;
            if (!hasLastChapter_ || (elapsedMs >= lastChapterMs_ && (elapsedMs - lastChapterMs_) >= minIntervalMs)) {
                lastChapterMs_ = elapsedMs;
                hasLastChapter_ = true;
                chapterToEmit = current_.isOverlap
                                    ? ("[叠麦] " + current_.memberName)
                                    : ("说话人: " + current_.memberName);
                cb = chapterCb_;
            }
        }
    }

    if (!chapterToEmit.empty() && cb) {
        cb(chapterToEmit);
    }
}

void SpeakerMarkerExporter::EndSession(uint64_t totalElapsedMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_) return;
    CloseCurrentLocked(totalElapsedMs);
    active_ = false;
}

std::vector<SpeakingSegment> SpeakerMarkerExporter::GetProcessedSegments(const PluginConfig& cfg) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<SpeakingSegment> merged;
    const uint64_t mergeGap = static_cast<uint64_t>(std::max(0, cfg.markerMergeGapMs));
    const uint64_t minDur = static_cast<uint64_t>(std::max(0, cfg.markerMinDurationMs));

    for (const auto& seg : rawSegments_) {
        if (!merged.empty()) {
            auto& prev = merged.back();
            const bool sameSpeaker = (prev.isOverlap == seg.isOverlap) &&
                                     (prev.memberId == seg.memberId) &&
                                     (prev.memberName == seg.memberName);
            if (sameSpeaker && seg.startMs >= prev.endMs && (seg.startMs - prev.endMs) <= mergeGap) {
                prev.endMs = std::max(prev.endMs, seg.endMs);
                continue;
            }
        }
        merged.push_back(seg);
    }

    std::vector<SpeakingSegment> filtered;
    filtered.reserve(merged.size());
    for (auto& seg : merged) {
        if (seg.endMs >= seg.startMs && (seg.endMs - seg.startMs) >= minDur) {
            filtered.push_back(std::move(seg));
        }
    }
    return filtered;
}

int SpeakerMarkerExporter::GetSegmentCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<int>(rawSegments_.size()) + (hasOpenSegment_ ? 1 : 0);
}

std::string SpeakerMarkerExporter::FormatSrtTime(uint64_t ms) {
    const uint64_t hours = ms / 3600000ull;
    const uint64_t mins = (ms % 3600000ull) / 60000ull;
    const uint64_t secs = (ms % 60000ull) / 1000ull;
    const uint64_t remMs = ms % 1000ull;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02llu:%02llu:%02llu,%03llu",
                  static_cast<unsigned long long>(hours),
                  static_cast<unsigned long long>(mins),
                  static_cast<unsigned long long>(secs),
                  static_cast<unsigned long long>(remMs));
    return std::string(buf);
}

bool SpeakerMarkerExporter::ExportAll(const std::filesystem::path& sessionDir,
                                      const std::string& associatedVideoPath,
                                      const PluginConfig& cfg) const {
    std::error_code ec;
    std::filesystem::create_directories(sessionDir, ec);
    const auto segments = GetProcessedSegments(cfg);
    bool allOk = true;

    // 1. Standard SRT Subtitle (Universal: Jianying, PR, DaVinci, VLC, etc.)
    if (cfg.exportSrt) {
        std::ofstream ofs(sessionDir / "speakers.srt", std::ios::binary | std::ios::trunc);
        if (ofs) {
            // UTF-8 BOM improves compatibility with some Windows editors
            const unsigned char bom[3] = {0xEF, 0xBB, 0xBF};
            ofs.write(reinterpret_cast<const char*>(bom), 3);
            for (size_t i = 0; i < segments.size(); ++i) {
                const auto& s = segments[i];
                const std::string label = s.isOverlap
                                              ? ("[叠麦: " + s.memberName + "]")
                                              : ("[" + s.memberName + "]");
                ofs << (i + 1) << "\r\n"
                    << FormatSrtTime(s.startMs) << " --> " << FormatSrtTime(s.endMs) << "\r\n"
                    << label << "\r\n\r\n";
            }
        } else {
            allOk = false;
        }
    }

    // 2. Audacity Labels (start_sec \t end_sec \t label)
    if (cfg.exportAudacityLabels) {
        std::ofstream ofs(sessionDir / "speakers_audacity_labels.txt", std::ios::binary | std::ios::trunc);
        if (ofs) {
            ofs << std::fixed << std::setprecision(3);
            for (const auto& s : segments) {
                const double st = static_cast<double>(s.startMs) / 1000.0;
                const double ed = static_cast<double>(s.endMs) / 1000.0;
                const std::string label = s.isOverlap
                                              ? ("[叠麦] " + s.memberName)
                                              : s.memberName;
                ofs << st << "\t" << ed << "\t" << label << "\n";
            }
        } else {
            allOk = false;
        }
    }

    // 3. Structured JSON Timeline with speaker statistics
    if (cfg.exportJsonTimeline) {
        nlohmann::json jEvents = nlohmann::json::array();
        std::map<std::string, uint64_t> durationBySpeaker;
        std::map<std::string, int> countBySpeaker;
        uint64_t totalOverlapMs = 0;

        for (const auto& s : segments) {
            const uint64_t dur = (s.endMs >= s.startMs) ? (s.endMs - s.startMs) : 0;
            jEvents.push_back({
                {"startMs", s.startMs},
                {"endMs", s.endMs},
                {"durationMs", dur},
                {"memberId", s.memberId},
                {"memberName", s.memberName},
                {"isOverlap", s.isOverlap},
                {"overlapMembers", s.overlapMembers},
                {"sourceKind", static_cast<int>(s.sourceKind)},
            });
            if (s.isOverlap) {
                totalOverlapMs += dur;
            } else {
                durationBySpeaker[s.memberName] += dur;
                countBySpeaker[s.memberName] += 1;
            }
        }

        nlohmann::json jStats = nlohmann::json::object();
        for (const auto& [name, dur] : durationBySpeaker) {
            jStats[name] = {
                {"totalSpeakingMs", dur},
                {"segmentCount", countBySpeaker[name]},
            };
        }

        nlohmann::json root = {
            {"version", 1},
            {"associatedVideoPath", associatedVideoPath},
            {"segmentCount", segments.size()},
            {"totalOverlapMs", totalOverlapMs},
            {"speakerStats", jStats},
            {"segments", jEvents},
        };

        std::ofstream ofs(sessionDir / "speakers_timeline.json", std::ios::binary | std::ios::trunc);
        if (ofs) {
            ofs << root.dump(2);
        } else {
            allOk = false;
        }
    }

    return allOk;
}

} // namespace oopz
