#include "capture/DesktopOverlayWsClient.h"
#include "config/ConfigManager.h"
#include "core/DesktopSmartRouter.h"
#include "core/MemberAudioHub.h"

#include <iostream>
#include <map>
#include <vector>

#define ASSERT_TRUE(cond) \
    do { if (!(cond)) { std::cerr << "FAIL at line " << __LINE__ << ": " #cond "\n"; return 1; } } while (0)

int main() {
    using namespace oopz;

    // 1. Parse OOPZ desktop local WebSocket JSON
    const std::string sampleJson = R"({
        "cmd": "members",
        "voice": true,
        "members": [
            {"name": "张三", "avatar": "C:\\Users\\Test\\AppData\\Local\\oopz_cache\\a.png", "talking": true, "muted": false},
            {"name": "李四", "avatar": "", "talking": false, "muted": true},
            {"name": "我自己", "avatar": "", "talking": true, "muted": false}
        ]
    })";
    bool inVoice = false;
    std::vector<MemberInfo> parsed;
    ASSERT_TRUE(DesktopOverlayWsClient::ParseMembersJson(sampleJson, inVoice, parsed));
    ASSERT_TRUE(inVoice == true);
    ASSERT_TRUE(parsed.size() == 3);
    ASSERT_TRUE(parsed[0].name == "张三" && parsed[0].talking && !parsed[0].muted);
    ASSERT_TRUE(parsed[1].name == "李四" && !parsed[1].talking && parsed[1].muted);

    // 2. Test DesktopSmartRouter single-speaker, self-filter, and overlap policies
    ConfigManager cfgMgr;
    PluginConfig cfg = cfgMgr.Get();
    cfg.captureMode = CaptureMode::DesktopOnly;
    cfg.desktopLookaheadMs = 0;
    cfg.desktopTailHoldMs = 0;
    cfg.selfMemberName = "我自己";
    cfg.overlapPolicy = OverlapPolicy::DedicatedOverlapTrack;
    cfgMgr.Update(cfg, false);

    MemberAudioHub hub(cfgMgr);
    hub.SetDesktopWsStatus(true, true, "");
    DesktopSmartRouter router(cfgMgr, hub);

    std::map<std::string, uint32_t> framesByTrack;
    hub.AddAudioSink([&](const StereoAudioChunk& chunk) {
        framesByTrack[chunk.trackId] += chunk.frameCount;
    });

    std::vector<float> tone(kFrameBlockSamples * 2, 0.25f);
    uint64_t now = NowSteadyNs();

    // Case A: 张三 + 我自己 talking -> 我自己 ignored -> routed purely to 张三 + full_mix
    router.OnMembersUpdated(parsed, now);
    router.ProcessAudio48kStereo(tone.data(), kFrameBlockSamples, now);
    ASSERT_TRUE(framesByTrack["desktop_张三"] == kFrameBlockSamples);
    ASSERT_TRUE(framesByTrack[kTrackIdFullMix] == kFrameBlockSamples);
    ASSERT_TRUE(framesByTrack.count(kTrackIdOverlap) == 0);

    // Case B: 张三 + 李四 talking simultaneously -> DedicatedOverlapTrack
    framesByTrack.clear();
    parsed[1].talking = true;
    router.OnMembersUpdated(parsed, now + 20'000'000ull);
    router.ProcessAudio48kStereo(tone.data(), kFrameBlockSamples, now + 20'000'000ull);
    ASSERT_TRUE(framesByTrack[kTrackIdOverlap] == kFrameBlockSamples);
    ASSERT_TRUE(framesByTrack.count("desktop_张三") == 0);
    ASSERT_TRUE(framesByTrack.count("desktop_李四") == 0);

    // Case C: Switch to DuplicateToSpeakers -> both 张三 and 李四 receive the frame
    cfg.overlapPolicy = OverlapPolicy::DuplicateToSpeakers;
    cfgMgr.Update(cfg, false);
    framesByTrack.clear();
    router.ProcessAudio48kStereo(tone.data(), kFrameBlockSamples, now + 40'000'000ull);
    ASSERT_TRUE(framesByTrack["desktop_张三"] == kFrameBlockSamples);
    ASSERT_TRUE(framesByTrack["desktop_李四"] == kFrameBlockSamples);

    // Case D: Switch to PrimarySpeakerOnly -> 张三 started earlier, only 张三 gets it
    cfg.overlapPolicy = OverlapPolicy::PrimarySpeakerOnly;
    cfgMgr.Update(cfg, false);
    framesByTrack.clear();
    router.ProcessAudio48kStereo(tone.data(), kFrameBlockSamples, now + 60'000'000ull);
    ASSERT_TRUE(framesByTrack["desktop_张三"] == kFrameBlockSamples);
    ASSERT_TRUE(framesByTrack.count("desktop_李四") == 0);

    std::cout << "test_smart_router PASSED\n";
    return 0;
}
