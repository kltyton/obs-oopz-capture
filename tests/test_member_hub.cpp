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

    // Regression: __self__ must NEVER be deactivated by SetDesktopWsStatus(false),
    // SetWebBridgeStatus(false), UpsertWebTracks, or UpsertDesktopMembers (500ms flicker fix)
    {
        auto c = cfgMgr.Get();
        c.captureMode = CaptureMode::WebOnly;
        cfgMgr.Update(c, false);
        hub.SetWebBridgeStatus(true, true, "防闪烁测试房", 1);

        // Simulate WASAPI mic driving __self__ (sourceKind = DesktopClient)
        hub.PushSelfMicAudio48kStereo(stereo.data(), kFrameBlockSamples, ts + 5'000'000'000ull);
        hub.SetDesktopWsStatus(false, false, "");
        auto afterDeskOff = hub.GetMembers();
        ASSERT_TRUE(!afterDeskOff.empty() && afterDeskOff[0].id == kTrackIdSelf && afterDeskOff[0].active);

        // Simulate WebBridge slot 0 driving __self__ (sourceKind = WebBridge)
        hub.PushWebAudioFrame(0, mono.data(), kFrameBlockSamples, kDefaultSampleRate, 1, ts + 6'000'000'000ull);
        MemberInfo friend1;
        friend1.id = "478201635";
        friend1.name = "好友A";
        friend1.sourceKind = SourceKind::WebBridge;
        friend1.active = true;
        hub.UpsertWebTracks({friend1}, {{static_cast<uint16_t>(1), "478201635"}});
        auto afterUpsert = hub.GetMembers();
        ASSERT_TRUE(afterUpsert.size() == 2 && afterUpsert[0].id == kTrackIdSelf && afterUpsert[0].active);

        // Regression: Unannounced binary slot packets must NOT create phantom WebUser-N members
        hub.PushWebAudioFrame(9, mono.data(), kFrameBlockSamples, kDefaultSampleRate, 1, ts + 6'100'000'000ull);
        auto afterGhostPkt = hub.GetMembers();
        ASSERT_TRUE(afterGhostPkt.size() == 2);

        // Regression: Seamless pid -> canonical hex uid migration via aliases without duplicates
        MemberInfo friend1Upgraded;
        friend1Upgraded.id = "a1b2c3d4e5f6a1b2c3d4e5f6a1b2c3d4";
        friend1Upgraded.name = "真实昵称A";
        friend1Upgraded.avatarUrl = "https://usercdn.oopz.cn/a.png";
        friend1Upgraded.aliases = {"a1b2c3d4e5f6a1b2c3d4e5f6a1b2c3d4", "478201635"};
        friend1Upgraded.sourceKind = SourceKind::WebBridge;
        friend1Upgraded.active = true;
        hub.UpsertWebTracks({friend1Upgraded}, {{static_cast<uint16_t>(1), friend1Upgraded.id}});
        auto afterMigrate = hub.GetMembers();
        ASSERT_TRUE(afterMigrate.size() == 2);
        ASSERT_TRUE(afterMigrate[1].id == friend1Upgraded.id);
        ASSERT_TRUE(afterMigrate[1].name == "真实昵称A");

        // Regression: Self matching by pid alias also deduplicates cleanly
        hub.SetAutoDetectedSelfProfile("uid_self", "kltyton", "https://usercdn.oopz.cn/avatar.png", "", {"998877665"});
        MemberInfo selfByPid;
        selfByPid.id = "998877665";
        selfByPid.name = "OOPZ 好友 2";
        selfByPid.sourceKind = SourceKind::WebBridge;
        selfByPid.active = true;
        hub.UpsertWebTracks({friend1Upgraded, selfByPid},
                            {{static_cast<uint16_t>(1), friend1Upgraded.id},
                             {static_cast<uint16_t>(2), "998877665"}});
        auto afterSelfPid = hub.GetMembers();
        ASSERT_TRUE(afterSelfPid.size() == 2);
    }

    std::filesystem::remove(cfgPath, ec);
    std::cout << "test_member_hub PASSED\n";
    return 0;
}
