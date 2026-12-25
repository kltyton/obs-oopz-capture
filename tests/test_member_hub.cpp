#include "config/ConfigManager.h"
#include "core/MemberAudioHub.h"

#include <filesystem>
#include <iostream>
#include <vector>

#define ASSERT_TRUE(cond) \
    do { if (!(cond)) { std::cerr << "FAIL at line " << __LINE__ << ": " #cond "\n"; return 1; } } while (0)

int main() {
    using namespace oopz;

    const auto cfgPath = std::filesystem::temp_directory_path() / "obs_oopz_test_config.json";
    std::error_code ec;
    std::filesystem::remove(cfgPath, ec);

    ConfigManager cfgMgr;
    cfgMgr.LoadFromFile(cfgPath);

    // Default mode is WebOnly (true per-speaker web capture)
    ASSERT_TRUE(cfgMgr.Get().captureMode == CaptureMode::WebOnly);
    ASSERT_TRUE(cfgMgr.Get().autoLaunchWebOnStart == true);

    MemberAudioHub hub(cfgMgr);
    hub.SetWebBridgeStatus(true, true, "8人开黑房", 8);

    // Auto-detected self profile deduplicates self out of remote list and updates __self__
    hub.SetAutoDetectedSelfProfile("uid_self", "kltyton", "https://usercdn.oopz.cn/avatar.png");

    // Register 8 remote members + 1 duplicate self entry simultaneously
    std::vector<MemberInfo> members;
    std::map<uint16_t, std::string> webSlots;
    {
        MemberInfo selfDup;
        selfDup.id = "uid_self";
        selfDup.name = "kltyton";
        selfDup.sourceKind = SourceKind::WebBridge;
        selfDup.active = true;
        members.push_back(selfDup);
    }
    for (int i = 1; i <= 8; ++i) {
        MemberInfo m;
        m.id = "uid_" + std::to_string(i);
        m.name = "好友" + std::to_string(i);
        m.sourceKind = SourceKind::WebBridge;
        m.active = true;
        members.push_back(m);
        webSlots[static_cast<uint16_t>(i)] = m.id;
    }
    hub.UpsertWebTracks(members, webSlots);

    auto activeMembers = hub.GetMembers();
    // 1 unified self track (always sorted first) + 8 remote members = 9
    ASSERT_TRUE(activeMembers.size() == 9);
    ASSERT_TRUE(activeMembers[0].id == kTrackIdSelf);
    ASSERT_TRUE(activeMembers[0].name == "kltyton");
    ASSERT_TRUE(activeMembers[0].avatarUrl == "https://usercdn.oopz.cn/avatar.png");

    // Verify unified web self audio (slot 0) takes priority cleanly over WASAPI mic in WebOnly mode
    int selfFramesWeb = 0;
    int selfFramesDesk = 0;
    hub.AddAudioSink([&](const StereoAudioChunk& chunk) {
        if (chunk.trackId == kTrackIdSelf) {
            if (chunk.sourceKind == SourceKind::WebBridge) selfFramesWeb += static_cast<int>(chunk.frameCount);
            if (chunk.sourceKind == SourceKind::DesktopClient) selfFramesDesk += static_cast<int>(chunk.frameCount);
        }
    });
    std::vector<float> mono(kFrameBlockSamples, 0.15f);
    std::vector<float> stereo(kFrameBlockSamples * 2, 0.15f);
    const uint64_t ts = NowSteadyNs();
    hub.PushWebAudioFrame(0, mono.data(), kFrameBlockSamples, kDefaultSampleRate, 1, ts);
    hub.PushSelfMicAudio48kStereo(stereo.data(), kFrameBlockSamples, ts + 10'000'000ull);
    ASSERT_TRUE(selfFramesWeb == static_cast<int>(kFrameBlockSamples));
    ASSERT_TRUE(selfFramesDesk == 0);

    // Verify CompanionWebDesktop mode: effective source is WebBridge, and companion slot 0 is ignored
    // so main PC WASAPI mic cleanly feeds __self__!
    {
        auto c = cfgMgr.Get();
        c.captureMode = CaptureMode::CompanionWebDesktop;
        cfgMgr.Update(c, false);
        ASSERT_TRUE(hub.GetEffectiveSource() == SourceKind::WebBridge);

        selfFramesWeb = 0;
        selfFramesDesk = 0;
        const uint64_t ts2 = ts + 2'000'000'000ull; // > 500ms after previous WebOnly slot 0
        hub.PushWebAudioFrame(0, mono.data(), kFrameBlockSamples, kDefaultSampleRate, 1, ts2);
        hub.PushSelfMicAudio48kStereo(stereo.data(), kFrameBlockSamples, ts2 + 10'000'000ull);
        ASSERT_TRUE(selfFramesWeb == 0);
        ASSERT_TRUE(selfFramesDesk == static_cast<int>(kFrameBlockSamples));
    }

    // Remembered binding: pin uid_7 to Slot 1
    hub.BindSlot(1, "uid_7", true);
    ASSERT_TRUE(hub.ResolveMemberIdForSlot(1) == "uid_7");

    // Verify persistence across ConfigManager reload
    ConfigManager cfgMgr2;
    ASSERT_TRUE(cfgMgr2.LoadFromFile(cfgPath));
    auto loaded = cfgMgr2.Get();
    ASSERT_TRUE(!loaded.slotBindings.empty());
    ASSERT_TRUE(loaded.slotBindings[0].slotIndex == 1 && loaded.slotBindings[0].memberId == "uid_7");

    // Verify AutoWebFirst switches to Desktop when WebBridge disconnects
    {
        auto c = cfgMgr.Get();
        c.captureMode = CaptureMode::AutoWebFirst;
        cfgMgr.Update(c, false);
        ASSERT_TRUE(hub.GetEffectiveSource() == SourceKind::WebBridge);
        hub.SetDesktopWsStatus(true, true, "");
        hub.SetWebBridgeStatus(false, false, "", 0);
        ASSERT_TRUE(hub.GetEffectiveSource() == SourceKind::DesktopClient);
    }

    std::filesystem::remove(cfgPath, ec);
    std::cout << "test_member_hub PASSED\n";
    return 0;
}
