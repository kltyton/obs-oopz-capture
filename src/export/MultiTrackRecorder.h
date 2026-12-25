#pragma once

#include "config/ConfigManager.h"
#include "core/MemberAudioHub.h"
#include "export/AudioFileWriter.h"
#include "export/SpeakerMarkerExporter.h"

#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace oopz {

// Unlimited-track synchronized audio recorder driven by a 48kHz / 10ms master clock.
// Automatically aligns every teammate's audio file to 00:00:00.000 of the OBS recording,
// handles pause/unpause, file splits, and late-joining teammates via exact silence padding.
class MultiTrackRecorder {
public:
    MultiTrackRecorder(ConfigManager& config, MemberAudioHub& hub);
    ~MultiTrackRecorder();

    void SetObsChapterCallback(SpeakerMarkerExporter::ObsChapterCallback cb);

    bool StartSession(bool triggeredByObs, const std::filesystem::path& preferredDir = {});
    void PauseSession();
    void ResumeSession();
    bool StopSession(const std::string& obsRecordedVideoPath = {});
    void SplitSession(const std::string& completedVideoPath = {});

    RecordingStatus GetStatus() const;

private:
    struct TrackRecorderState {
        std::string trackId;
        std::string displayName;
        std::filesystem::path filePath;
        std::unique_ptr<IAudioFileWriter> writer;
        std::vector<float> pendingStereo; // Accumulated samples for current 10ms tick
    };

    void OnAudioChunk(const StereoAudioChunk& chunk);
    void OnSpeakersChanged(const ActiveSpeakersSnapshot& snap);
    void ClockLoop();
    TrackRecorderState* EnsureTrackLocked(const std::string& trackId, const std::string& displayName);
    std::unique_ptr<IAudioFileWriter> CreateWriter(AudioFileFormat fmt, std::string& outExt) const;
    static std::string BuildTimestampFolderName();
    void WriteManifest(const std::filesystem::path& dir, const std::string& videoPath,
                       uint64_t totalFrames, const std::vector<std::string>& files) const;

    ConfigManager& config_;
    MemberAudioHub& hub_;
    SpeakerMarkerExporter markerExporter_;

    uint64_t audioSinkHandle_ = 0;
    uint64_t speakerListenerHandle_ = 0;

    mutable std::mutex mutex_;
    std::atomic<bool> active_{false};
    std::atomic<bool> paused_{false};
    bool triggeredByObs_ = false;
    PluginConfig sessionCfg_;
    std::filesystem::path sessionDir_;
    uint64_t masterFramesWritten_ = 0;
    int nextMemberTrackNumber_ = 1;

    std::map<std::string, std::unique_ptr<TrackRecorderState>> tracks_;
    std::thread clockThread_;
};

} // namespace oopz
