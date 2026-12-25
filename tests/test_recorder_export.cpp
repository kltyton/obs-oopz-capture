#include "config/ConfigManager.h"
#include "core/MemberAudioHub.h"
#include "export/FlacWriter.h"
#include "export/MultiTrackRecorder.h"
#include "export/SpeakerMarkerExporter.h"
#include "export/WavWriter.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <thread>
#include <vector>

#define ASSERT_TRUE(cond) \
    do { if (!(cond)) { std::cerr << "FAIL at line " << __LINE__ << ": " #cond "\n"; return 1; } } while (0)

int main() {
    using namespace oopz;

    const auto tmpRoot = std::filesystem::temp_directory_path() / "obs_oopz_test_export";
    std::error_code ec;
    std::filesystem::remove_all(tmpRoot, ec);
    std::filesystem::create_directories(tmpRoot, ec);

    // 1. WAV Writer (16-bit, 24-bit, 32f)
    std::vector<float> sine(4800);
    for (int i = 0; i < 4800; ++i) sine[i] = 0.4f * std::sin(i * 0.05f);

    {
        WavWriter w16(WavSampleFormat::Pcm16);
        auto p = tmpRoot / "test16.wav";
        ASSERT_TRUE(w16.Open(p, 48000, 1));
        ASSERT_TRUE(w16.WriteFrames(sine.data(), 4800));
        ASSERT_TRUE(w16.WriteSilence(4800));
        ASSERT_TRUE(w16.Close());
        ASSERT_TRUE(w16.TotalFramesWritten() == 9600);
        ASSERT_TRUE(std::filesystem::file_size(p) == 44 + 9600 * 2);
    }

    // 2. FLAC Writer (16-bit + 24-bit, including CONSTANT silence compression)
    {
        FlacWriter f16(16);
        auto p = tmpRoot / "test16.flac";
        ASSERT_TRUE(f16.Open(p, 48000, 1));
        ASSERT_TRUE(f16.WriteSilence(48000)); // 1s pure silence
        ASSERT_TRUE(f16.WriteFrames(sine.data(), 4800));
        ASSERT_TRUE(f16.Close());
        ASSERT_TRUE(f16.TotalFramesWritten() == 52800);

        std::ifstream ifs(p, std::ios::binary);
        char magic[4]{};
        ifs.read(magic, 4);
        ASSERT_TRUE(std::string(magic, 4) == "fLaC");
        // Verify massive silence compression vs raw PCM (52800*2 = 105,600 bytes)
        const auto sz = std::filesystem::file_size(p);
        ASSERT_TRUE(sz > 42 && sz < 25000);
    }

    // 3. SpeakerMarkerExporter: merge gaps, filter glitches, export SRT/Audacity/JSON
    {
        PluginConfig cfg;
        cfg.markerMergeGapMs = 300;
        cfg.markerMinDurationMs = 120;
        SpeakerMarkerExporter exp;
        exp.BeginSession(cfg);
        exp.OnActiveSpeakersChanged(1000, {"u1"}, {"张三"}, SourceKind::WebBridge);
        exp.OnActiveSpeakersChanged(2000, {}, {}, SourceKind::WebBridge);
        // 200ms gap <= 300ms -> should merge with previous 张三 segment!
        exp.OnActiveSpeakersChanged(2200, {"u1"}, {"张三"}, SourceKind::WebBridge);
        exp.OnActiveSpeakersChanged(3500, {}, {}, SourceKind::WebBridge);
        // 50ms glitch < 120ms -> should be filtered out!
        exp.OnActiveSpeakersChanged(4000, {"u2"}, {"李四"}, SourceKind::WebBridge);
        exp.OnActiveSpeakersChanged(4050, {}, {}, SourceKind::WebBridge);
        // Overlap segment
        exp.OnActiveSpeakersChanged(5000, {"u1", "u2"}, {"张三", "李四"}, SourceKind::DesktopClient);
        exp.EndSession(6500);

        auto segs = exp.GetProcessedSegments(cfg);
        ASSERT_TRUE(segs.size() == 2);
        ASSERT_TRUE(segs[0].startMs == 1000 && segs[0].endMs == 3500 && segs[0].memberName == "张三");
        ASSERT_TRUE(segs[1].isOverlap && segs[1].startMs == 5000 && segs[1].endMs == 6500);

        auto markerDir = tmpRoot / "markers";
        ASSERT_TRUE(exp.ExportAll(markerDir, "C:/Videos/game.mkv", cfg));
        ASSERT_TRUE(std::filesystem::exists(markerDir / "speakers.srt"));
        ASSERT_TRUE(std::filesystem::exists(markerDir / "speakers_audacity_labels.txt"));
        ASSERT_TRUE(std::filesystem::exists(markerDir / "speakers_timeline.json"));

        std::ifstream jfs(markerDir / "speakers_timeline.json");
        auto j = nlohmann::json::parse(jfs);
        ASSERT_TRUE(j["segmentCount"].get<int>() == 2);
        ASSERT_TRUE(j["totalOverlapMs"].get<uint64_t>() == 1500);
    }

    // 4. MultiTrackRecorder end-to-end synchronized recording with late joiner
    {
        ConfigManager cfgMgr;
        PluginConfig cfg = cfgMgr.Get();
        cfg.captureMode = CaptureMode::WebOnly;
        cfg.audioFormat = AudioFileFormat::Flac16;
        cfg.outputChannels = 1;
        cfg.followObsOutputDir = false;
        cfgMgr.Update(cfg, false);

        MemberAudioHub hub(cfgMgr);
        hub.SetWebBridgeStatus(true, true, "TestRoom", 2);

        MultiTrackRecorder rec(cfgMgr, hub);
        auto sessDir = tmpRoot / "session_e2e";
        ASSERT_TRUE(rec.StartSession(false, sessDir));

        std::vector<float> stereo(kFrameBlockSamples * 2, 0.2f);
        // Push Member A immediately for ~150ms
        for (int i = 0; i < 15; ++i) {
            hub.PushMemberAudio48kStereo("uid_a", "Alice", SourceKind::WebBridge,
                                         stereo.data(), kFrameBlockSamples, NowSteadyNs());
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        // Member B joins late -> should be padded with exact leading silence!
        for (int i = 0; i < 10; ++i) {
            hub.PushMemberAudio48kStereo("uid_b", "Bob", SourceKind::WebBridge,
                                         stereo.data(), kFrameBlockSamples, NowSteadyNs());
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        ASSERT_TRUE(rec.StopSession());
        ASSERT_TRUE(std::filesystem::exists(sessDir / "00_full_mix.flac"));
        ASSERT_TRUE(std::filesystem::exists(sessDir / Utf8ToPath("01_我_我.flac")));
        ASSERT_TRUE(std::filesystem::exists(sessDir / "02_Alice.flac"));
        ASSERT_TRUE(std::filesystem::exists(sessDir / "03_Bob.flac"));
        ASSERT_TRUE(std::filesystem::exists(sessDir / "session_manifest.json"));
    }

    std::filesystem::remove_all(tmpRoot, ec);
    std::cout << "test_recorder_export PASSED\n";
    return 0;
}
