#include "export/MultiTrackRecorder.h"
#include "export/FlacWriter.h"
#include "export/WavWriter.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <nlohmann/json.hpp>

namespace oopz {

MultiTrackRecorder::MultiTrackRecorder(ConfigManager& config, MemberAudioHub& hub)
    : config_(config), hub_(hub) {
    audioSinkHandle_ = hub_.AddAudioSink([this](const StereoAudioChunk& chunk) {
        OnAudioChunk(chunk);
    });
    speakerListenerHandle_ = hub_.AddSpeakerStateListener([this](const ActiveSpeakersSnapshot& snap) {
        OnSpeakersChanged(snap);
    });
}

MultiTrackRecorder::~MultiTrackRecorder() {
    StopSession();
    hub_.RemoveAudioSink(audioSinkHandle_);
    hub_.RemoveSpeakerStateListener(speakerListenerHandle_);
}

void MultiTrackRecorder::SetObsChapterCallback(SpeakerMarkerExporter::ObsChapterCallback cb) {
    markerExporter_.SetObsChapterCallback(std::move(cb));
}

std::string MultiTrackRecorder::BuildTimestampFolderName() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm localTm{};
    localtime_s(&localTm, &tt);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d_%02d-%02d-%02d_oopz_tracks",
                  localTm.tm_year + 1900, localTm.tm_mon + 1, localTm.tm_mday,
                  localTm.tm_hour, localTm.tm_min, localTm.tm_sec);
    return std::string(buf);
}

std::unique_ptr<IAudioFileWriter> MultiTrackRecorder::CreateWriter(AudioFileFormat fmt,
                                                                   std::string& outExt) const {
    switch (fmt) {
        case AudioFileFormat::Wav16:
            outExt = ".wav";
            return std::make_unique<WavWriter>(WavSampleFormat::Pcm16);
        case AudioFileFormat::Wav24:
            outExt = ".wav";
            return std::make_unique<WavWriter>(WavSampleFormat::Pcm24);
        case AudioFileFormat::WavFloat32:
            outExt = ".wav";
            return std::make_unique<WavWriter>(WavSampleFormat::Float32);
        case AudioFileFormat::Flac16:
            outExt = ".flac";
            return std::make_unique<FlacWriter>(static_cast<uint16_t>(16));
        case AudioFileFormat::Flac24:
            outExt = ".flac";
            return std::make_unique<FlacWriter>(static_cast<uint16_t>(24));
    }
    outExt = ".wav";
    return std::make_unique<WavWriter>(WavSampleFormat::Pcm16);
}

bool MultiTrackRecorder::StartSession(bool triggeredByObs, const std::filesystem::path& preferredDir) {
    if (active_.load()) return false;

    const auto cfg = config_.Get();
    std::filesystem::path baseDir;
    if (!preferredDir.empty()) {
        baseDir = preferredDir;
    } else if (!cfg.followObsOutputDir && !cfg.customOutputDir.empty()) {
        baseDir = Utf8ToPath(cfg.customOutputDir) / BuildTimestampFolderName();
    } else {
        const char* userProfile = std::getenv("USERPROFILE");
        std::filesystem::path videos = userProfile ? (Utf8ToPath(userProfile) / "Videos")
                                                   : std::filesystem::temp_directory_path();
        baseDir = videos / "OBS-OOPZ-Tracks" / BuildTimestampFolderName();
    }

    std::error_code ec;
    std::filesystem::create_directories(baseDir, ec);
    if (ec) return false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        sessionCfg_ = cfg;
        sessionDir_ = baseDir;
        triggeredByObs_ = triggeredByObs;
        masterFramesWritten_ = 0;
        nextMemberTrackNumber_ = 1;
        tracks_.clear();
        paused_.store(false);
        active_.store(true);

        markerExporter_.BeginSession(cfg);

        // Seed marker timeline at t=0 if teammates are already speaking when recording starts
        const auto initialSpeakers = hub_.GetCurrentActiveSpeakers();
        if (!initialSpeakers.memberIds.empty()) {
            markerExporter_.OnActiveSpeakersChanged(
                0, initialSpeakers.memberIds, initialSpeakers.memberNames, initialSpeakers.sourceKind);
        }

        // Pre-create tracks for currently active members so even quiet teammates appear
        if (cfg.recordFullMixFile) {
            EnsureTrackLocked(kTrackIdFullMix, "full_mix");
        }
        if (cfg.recordPerMemberFiles) {
            for (const auto& m : hub_.GetMembers()) {
                if (m.id == kTrackIdSelf || !m.isSelf) {
                    EnsureTrackLocked(m.id, m.name);
                }
            }
        }
    }

    clockThread_ = std::thread(&MultiTrackRecorder::ClockLoop, this);
    hub_.SetRecordingStatus(GetStatus());
    return true;
}

void MultiTrackRecorder::PauseSession() {
    if (!active_.load()) return;
    paused_.store(true);
    hub_.SetRecordingStatus(GetStatus());
}

void MultiTrackRecorder::ResumeSession() {
    if (!active_.load()) return;
    paused_.store(false);
    hub_.SetRecordingStatus(GetStatus());
}

bool MultiTrackRecorder::StopSession(const std::string& obsRecordedVideoPath) {
    if (!active_.exchange(false)) return false;
    paused_.store(false);

    if (clockThread_.joinable()) {
        clockThread_.join();
    }

    std::filesystem::path currentDir;
    PluginConfig cfgCopy;
    uint64_t totalFrames = 0;
    std::vector<std::string> writtenFiles;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        currentDir = sessionDir_;
        cfgCopy = sessionCfg_;
        totalFrames = masterFramesWritten_;

        for (auto& [id, tr] : tracks_) {
            if (tr && tr->writer) {
                tr->writer->Close();
                writtenFiles.push_back(PathToUtf8(tr->filePath.filename()));
            }
        }
        tracks_.clear();
    }

    const uint64_t totalMs = (totalFrames * 1000ull) / kDefaultSampleRate;
    markerExporter_.EndSession(totalMs);

    // If followObsOutputDir is enabled and OBS provided the final video file path,
    // relocate the session folder right alongside the recorded video!
    std::filesystem::path finalDir = currentDir;
    if (cfgCopy.followObsOutputDir && !obsRecordedVideoPath.empty()) {
        std::filesystem::path videoPath = Utf8ToPath(obsRecordedVideoPath);
        if (videoPath.has_parent_path() && videoPath.has_stem()) {
            std::filesystem::path targetDir =
                videoPath.parent_path() / Utf8ToPath(PathToUtf8(videoPath.stem()) + "_oopz_tracks");
            std::error_code ec;
            if (targetDir != currentDir) {
                if (std::filesystem::exists(targetDir, ec)) {
                    targetDir = videoPath.parent_path() /
                                Utf8ToPath(PathToUtf8(videoPath.stem()) + "_" + BuildTimestampFolderName());
                }
                std::filesystem::rename(currentDir, targetDir, ec);
                if (!ec) {
                    finalDir = targetDir;
                } else {
                    // Cross-volume fallback: copy + remove
                    ec.clear();
                    std::filesystem::create_directories(targetDir, ec);
                    std::filesystem::copy(currentDir, targetDir,
                        std::filesystem::copy_options::recursive |
                            std::filesystem::copy_options::overwrite_existing, ec);
                    if (!ec) {
                        std::filesystem::remove_all(currentDir, ec);
                        finalDir = targetDir;
                    }
                }
            }
        }
    }

    markerExporter_.ExportAll(finalDir, obsRecordedVideoPath, cfgCopy);
    WriteManifest(finalDir, obsRecordedVideoPath, totalFrames, writtenFiles);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        sessionDir_ = finalDir;
    }
    hub_.SetRecordingStatus(GetStatus());
    return true;
}

void MultiTrackRecorder::SplitSession(const std::string& completedVideoPath) {
    if (!active_.load()) return;
    bool wasObs = triggeredByObs_;
    StopSession(completedVideoPath);
    StartSession(wasObs);
}

MultiTrackRecorder::TrackRecorderState* MultiTrackRecorder::EnsureTrackLocked(
    const std::string& trackId, const std::string& displayName) {
    auto it = tracks_.find(trackId);
    if (it != tracks_.end()) return it->second.get();

    // Respect config switches
    if (trackId == kTrackIdFullMix && !sessionCfg_.recordFullMixFile) return nullptr;
    if (trackId == kTrackIdUnassigned && !sessionCfg_.recordUnassignedFile) return nullptr;
    if (trackId != kTrackIdFullMix && trackId != kTrackIdOverlap &&
        trackId != kTrackIdUnassigned && !sessionCfg_.recordPerMemberFiles) {
        return nullptr;
    }

    std::string ext;
    auto writer = CreateWriter(sessionCfg_.audioFormat, ext);
    if (!writer) return nullptr;

    std::string prefix;
    if (trackId == kTrackIdFullMix) {
        prefix = "00_full_mix";
    } else if (trackId == kTrackIdSelf) {
        prefix = "01_" + SanitizeFileName(displayName.empty() ? "我" : displayName) + "_我";
    } else if (trackId == kTrackIdOverlap) {
        prefix = "90_overlap_mix";
    } else if (trackId == kTrackIdUnassigned) {
        prefix = "99_unassigned";
    } else {
        if (nextMemberTrackNumber_ < 2) nextMemberTrackNumber_ = 2;
        char num[16];
        std::snprintf(num, sizeof(num), "%02d_", nextMemberTrackNumber_++);
        prefix = std::string(num) + SanitizeFileName(displayName.empty() ? trackId : displayName);
    }

    std::filesystem::path filePath = sessionDir_ / Utf8ToPath(prefix + ext);
    const uint16_t outCh = static_cast<uint16_t>(std::clamp(sessionCfg_.outputChannels, 1, 2));
    if (!writer->Open(filePath, kDefaultSampleRate, outCh)) {
        return nullptr;
    }

    // Pad leading silence so late-joining teammates align exactly to 00:00:00.000!
    if (masterFramesWritten_ > 0) {
        writer->WriteSilence(masterFramesWritten_);
    }

    auto state = std::make_unique<TrackRecorderState>();
    state->trackId = trackId;
    state->displayName = displayName;
    state->filePath = filePath;
    state->writer = std::move(writer);

    auto* rawPtr = state.get();
    tracks_[trackId] = std::move(state);
    return rawPtr;
}

void MultiTrackRecorder::OnAudioChunk(const StereoAudioChunk& chunk) {
    if (!active_.load() || paused_.load()) return;
    if (!chunk.stereoInterleaved || chunk.frameCount == 0) return;

    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_.load() || paused_.load()) return;

    auto accumulate = [&](const std::string& id, const std::string& name) {
        auto* tr = EnsureTrackLocked(id, name);
        if (!tr) return;
        const size_t inSamples = static_cast<size_t>(chunk.frameCount) * 2;
        if (tr->pendingStereo.size() < inSamples) {
            tr->pendingStereo.resize(inSamples, 0.0f);
        }
        // For full_mix in WebBridge mode, sum multiple simultaneous members cleanly
        if (id == kTrackIdFullMix && chunk.sourceKind == SourceKind::WebBridge) {
            for (size_t i = 0; i < inSamples; ++i) {
                tr->pendingStereo[i] = std::clamp(tr->pendingStereo[i] + chunk.stereoInterleaved[i], -1.0f, 1.0f);
            }
        } else {
            // Append into track's pending stereo buffer (capped at 100ms to prevent drift)
            const size_t maxSamples = kDefaultSampleRate / 10 * 2;
            if (tr->pendingStereo.size() + inSamples <= maxSamples) {
                // If pending was empty, append directly
                tr->pendingStereo.assign(chunk.stereoInterleaved, chunk.stereoInterleaved + inSamples);
            }
        }
    };

    if (chunk.trackId == kTrackIdFullMix) {
        auto* tr = EnsureTrackLocked(kTrackIdFullMix, "full_mix");
        if (tr) {
            const size_t maxSamples = kDefaultSampleRate / 5 * 2;
            const size_t inSamples = static_cast<size_t>(chunk.frameCount) * 2;
            if (tr->pendingStereo.size() + inSamples <= maxSamples) {
                tr->pendingStereo.insert(tr->pendingStereo.end(),
                    chunk.stereoInterleaved, chunk.stereoInterleaved + inSamples);
            }
        }
        return;
    }

    // Per-member or overlap/unassigned track
    auto* tr = EnsureTrackLocked(chunk.trackId, chunk.trackName);
    if (tr) {
        const size_t maxSamples = kDefaultSampleRate / 5 * 2;
        const size_t inSamples = static_cast<size_t>(chunk.frameCount) * 2;
        if (tr->pendingStereo.size() + inSamples <= maxSamples) {
            tr->pendingStereo.insert(tr->pendingStereo.end(),
                chunk.stereoInterleaved, chunk.stereoInterleaved + inSamples);
        }
    }

    // In WebBridge mode, also mix into 00_full_mix automatically
    if (chunk.sourceKind == SourceKind::WebBridge && sessionCfg_.recordFullMixFile) {
        accumulate(kTrackIdFullMix, "full_mix");
    }
}

void MultiTrackRecorder::OnSpeakersChanged(const ActiveSpeakersSnapshot& snap) {
    if (!active_.load() || paused_.load()) return;
    uint64_t elapsedMs = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        elapsedMs = (masterFramesWritten_ * 1000ull) / kDefaultSampleRate;
    }
    markerExporter_.OnActiveSpeakersChanged(elapsedMs, snap.memberIds, snap.memberNames, snap.sourceKind);
}

void MultiTrackRecorder::ClockLoop() {
    auto nextWake = std::chrono::steady_clock::now();
    std::vector<float> blockStereo(kFrameBlockSamples * 2, 0.0f);
    std::vector<float> blockMono(kFrameBlockSamples, 0.0f);
    uint64_t statusTick = 0;

    while (active_.load()) {
        nextWake += std::chrono::milliseconds(10);
        std::this_thread::sleep_until(nextWake);

        if (!active_.load()) break;
        if (paused_.load()) continue;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            const uint16_t outCh = static_cast<uint16_t>(std::clamp(sessionCfg_.outputChannels, 1, 2));
            const size_t needSamples = static_cast<size_t>(kFrameBlockSamples) * 2;

            for (auto& [id, tr] : tracks_) {
                if (!tr || !tr->writer) continue;

                if (tr->pendingStereo.empty()) {
                    tr->writer->WriteSilence(kFrameBlockSamples);
                } else {
                    const size_t avail = std::min(needSamples, tr->pendingStereo.size());
                    std::fill(blockStereo.begin(), blockStereo.end(), 0.0f);
                    std::copy(tr->pendingStereo.begin(),
                              tr->pendingStereo.begin() + static_cast<ptrdiff_t>(avail),
                              blockStereo.begin());
                    tr->pendingStereo.erase(tr->pendingStereo.begin(),
                                            tr->pendingStereo.begin() + static_cast<ptrdiff_t>(avail));

                    if (outCh == 1) {
                        for (uint32_t i = 0; i < kFrameBlockSamples; ++i) {
                            blockMono[i] = 0.5f * (blockStereo[i * 2] + blockStereo[i * 2 + 1]);
                        }
                        tr->writer->WriteFrames(blockMono.data(), kFrameBlockSamples);
                    } else {
                        tr->writer->WriteFrames(blockStereo.data(), kFrameBlockSamples);
                    }
                }
            }
            masterFramesWritten_ += kFrameBlockSamples;
        }

        if (++statusTick % 25 == 0) {
            hub_.SetRecordingStatus(GetStatus());
        }
    }
}

RecordingStatus MultiTrackRecorder::GetStatus() const {
    std::lock_guard<std::mutex> lock(mutex_);
    RecordingStatus st;
    st.active = active_.load();
    st.paused = paused_.load();
    st.triggeredByObs = triggeredByObs_;
    st.elapsedMs = (masterFramesWritten_ * 1000ull) / kDefaultSampleRate;
    st.sessionDir = PathToUtf8(sessionDir_);
    st.trackFileCount = static_cast<int>(tracks_.size());
    st.markerCount = markerExporter_.GetSegmentCount();
    return st;
}

void MultiTrackRecorder::WriteManifest(const std::filesystem::path& dir,
                                       const std::string& videoPath,
                                       uint64_t totalFrames,
                                       const std::vector<std::string>& files) const {
    nlohmann::json j = {
        {"plugin", "obs-oopz-capture"},
        {"version", "1.3.0"},
        {"sampleRate", kDefaultSampleRate},
        {"totalFrames", totalFrames},
        {"durationMs", (totalFrames * 1000ull) / kDefaultSampleRate},
        {"associatedVideoPath", videoPath},
        {"audioFiles", files},
    };
    std::ofstream ofs(dir / "session_manifest.json", std::ios::binary | std::ios::trunc);
    if (ofs) {
        ofs << j.dump(2);
    }
}

} // namespace oopz
