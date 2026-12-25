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

    MemberAudioHub hub(cfgMgr);
    hub.SetWebBridgeStatus(true, true, "8人开黑房", 8);

    // Register 8 members simultaneously (testing > 4 person room compatibility)
    std::vector<MemberInfo> members;
    std::map<uint16_t, std::string> webSlots;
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
    ASSERT_TRUE(activeMembers.size() == 8);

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
    ASSERT_TRUE(hub.GetEffectiveSource() == SourceKind::WebBridge);
    hub.SetDesktopWsStatus(true, true, "");
    hub.SetWebBridgeStatus(false, false, "", 0);
    ASSERT_TRUE(hub.GetEffectiveSource() == SourceKind::DesktopClient);

    std::filesystem::remove(cfgPath, ec);
    std::cout << "test_member_hub PASSED\n";
    return 0;
}
