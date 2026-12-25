#include "config/ConfigManager.h"

#include <cstdlib>
#include <fstream>

namespace oopz {

ConfigManager::ConfigManager() {
    configPath_ = GetDefaultConfigPath();
}

std::filesystem::path ConfigManager::GetDefaultConfigPath() {
    const char* appData = std::getenv("APPDATA");
    std::filesystem::path base = appData ? Utf8ToPath(appData)
                                         : std::filesystem::temp_directory_path();
    return base / "obs-studio" / "plugin_config" / "obs-oopz-capture" / "config.json";
}

std::filesystem::path ConfigManager::GetConfigPath() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return configPath_;
}

nlohmann::json ConfigManager::ConfigToJson(const PluginConfig& cfg) {
    nlohmann::json slots = nlohmann::json::array();
    for (const auto& b : cfg.slotBindings) {
        slots.push_back({
            {"slotIndex", b.slotIndex},
            {"memberId", b.memberId},
            {"memberName", b.memberName},
            {"remembered", b.remembered},
        });
    }

    return nlohmann::json{
        {"captureMode", static_cast<int>(cfg.captureMode)},
        {"serverPort", cfg.serverPort},
        {"webMuteOriginalPage", cfg.webMuteOriginalPage},
        {"desktopWsHost", cfg.desktopWsHost},
        {"desktopWsPort", cfg.desktopWsPort},
        {"desktopProcessName", cfg.desktopProcessName},
        {"desktopTargetPid", cfg.desktopTargetPid},
        {"overlapPolicy", static_cast<int>(cfg.overlapPolicy)},
        {"desktopTailHoldMs", cfg.desktopTailHoldMs},
        {"desktopLookaheadMs", cfg.desktopLookaheadMs},
        {"selfMemberName", cfg.selfMemberName},
        {"selfMemberId", cfg.selfMemberId},
        {"visibleSlotCount", cfg.visibleSlotCount},
        {"slotBindings", slots},
        {"syncWithObsRecording", cfg.syncWithObsRecording},
        {"recordPerMemberFiles", cfg.recordPerMemberFiles},
        {"recordFullMixFile", cfg.recordFullMixFile},
        {"recordUnassignedFile", cfg.recordUnassignedFile},
        {"audioFormat", static_cast<int>(cfg.audioFormat)},
        {"outputChannels", cfg.outputChannels},
        {"followObsOutputDir", cfg.followObsOutputDir},
        {"customOutputDir", cfg.customOutputDir},
        {"exportSrt", cfg.exportSrt},
        {"exportAudacityLabels", cfg.exportAudacityLabels},
        {"exportJsonTimeline", cfg.exportJsonTimeline},
        {"writeObsChapters", cfg.writeObsChapters},
        {"chapterMinIntervalSec", cfg.chapterMinIntervalSec},
        {"markerMergeGapMs", cfg.markerMergeGapMs},
        {"markerMinDurationMs", cfg.markerMinDurationMs},
        {"memberGainDb", cfg.memberGainDb},
        {"memberMuted", cfg.memberMuted},
        {"overlay", {
            {"enabled", cfg.overlay.enabled},
            {"layout", cfg.overlay.layout},
            {"avatarSize", cfg.overlay.avatarSize},
            {"borderRadius", cfg.overlay.borderRadius},
            {"fontSize", cfg.overlay.fontSize},
            {"showNames", cfg.overlay.showNames},
            {"showMutedIcon", cfg.overlay.showMutedIcon},
            {"onlyShowTalking", cfg.overlay.onlyShowTalking},
            {"hideMuted", cfg.overlay.hideMuted},
            {"bounceOnTalk", cfg.overlay.bounceOnTalk},
            {"accentColor", cfg.overlay.accentColor},
            {"inactiveOpacity", cfg.overlay.inactiveOpacity},
            {"gap", cfg.overlay.gap},
        }},
    };
}

PluginConfig ConfigManager::ConfigFromJson(const nlohmann::json& j, const PluginConfig& base) {
    PluginConfig cfg = base;
    if (!j.is_object()) return cfg;

    auto readInt = [&](const char* key, int minV, int maxV, int& dst) {
        if (j.contains(key) && j[key].is_number_integer()) {
            int v = j[key].get<int>();
            if (v < minV) v = minV;
            if (v > maxV) v = maxV;
            dst = v;
        }
    };
    auto readBool = [&](const char* key, bool& dst) {
        if (j.contains(key) && j[key].is_boolean()) dst = j[key].get<bool>();
    };
    auto readStr = [&](const char* key, std::string& dst) {
        if (j.contains(key) && j[key].is_string()) dst = j[key].get<std::string>();
    };

    int tmp = 0;
    if (j.contains("captureMode") && j["captureMode"].is_number_integer()) {
        tmp = std::clamp(j["captureMode"].get<int>(), 0, 3);
        cfg.captureMode = static_cast<CaptureMode>(tmp);
    }
    if (j.contains("serverPort") && j["serverPort"].is_number_integer()) {
        tmp = std::clamp(j["serverPort"].get<int>(), 1024, 65535);
        cfg.serverPort = static_cast<uint16_t>(tmp);
    }
    readBool("webMuteOriginalPage", cfg.webMuteOriginalPage);
    readStr("desktopWsHost", cfg.desktopWsHost);
    if (j.contains("desktopWsPort") && j["desktopWsPort"].is_number_integer()) {
        tmp = std::clamp(j["desktopWsPort"].get<int>(), 1, 65535);
        cfg.desktopWsPort = static_cast<uint16_t>(tmp);
    }
    readStr("desktopProcessName", cfg.desktopProcessName);
    if (j.contains("desktopTargetPid") && j["desktopTargetPid"].is_number_unsigned()) {
        cfg.desktopTargetPid = j["desktopTargetPid"].get<uint32_t>();
    }
    if (j.contains("overlapPolicy") && j["overlapPolicy"].is_number_integer()) {
        tmp = std::clamp(j["overlapPolicy"].get<int>(), 0, 2);
        cfg.overlapPolicy = static_cast<OverlapPolicy>(tmp);
    }
    readInt("desktopTailHoldMs", 0, 2000, cfg.desktopTailHoldMs);
    readInt("desktopLookaheadMs", 0, 300, cfg.desktopLookaheadMs);
    readStr("selfMemberName", cfg.selfMemberName);
    readStr("selfMemberId", cfg.selfMemberId);
    readInt("visibleSlotCount", 1, kMaxSlots, cfg.visibleSlotCount);

    if (j.contains("slotBindings") && j["slotBindings"].is_array()) {
        cfg.slotBindings.clear();
        for (const auto& item : j["slotBindings"]) {
            if (!item.is_object()) continue;
            SlotBinding b;
            b.slotIndex = std::clamp(item.value("slotIndex", 1), 1, kMaxSlots);
            b.memberId = item.value("memberId", "");
            b.memberName = item.value("memberName", "");
            b.remembered = item.value("remembered", true);
            if (!b.memberId.empty() || !b.memberName.empty()) {
                cfg.slotBindings.push_back(std::move(b));
            }
        }
    }

    readBool("syncWithObsRecording", cfg.syncWithObsRecording);
    readBool("recordPerMemberFiles", cfg.recordPerMemberFiles);
    readBool("recordFullMixFile", cfg.recordFullMixFile);
    readBool("recordUnassignedFile", cfg.recordUnassignedFile);
    if (j.contains("audioFormat") && j["audioFormat"].is_number_integer()) {
        tmp = std::clamp(j["audioFormat"].get<int>(), 0, 4);
        cfg.audioFormat = static_cast<AudioFileFormat>(tmp);
    }
    readInt("outputChannels", 1, 2, cfg.outputChannels);
    readBool("followObsOutputDir", cfg.followObsOutputDir);
    readStr("customOutputDir", cfg.customOutputDir);

    readBool("exportSrt", cfg.exportSrt);
    readBool("exportAudacityLabels", cfg.exportAudacityLabels);
    readBool("exportJsonTimeline", cfg.exportJsonTimeline);
    readBool("writeObsChapters", cfg.writeObsChapters);
    readInt("chapterMinIntervalSec", 1, 120, cfg.chapterMinIntervalSec);
    readInt("markerMergeGapMs", 0, 5000, cfg.markerMergeGapMs);
    readInt("markerMinDurationMs", 0, 2000, cfg.markerMinDurationMs);

    if (j.contains("memberGainDb") && j["memberGainDb"].is_object()) {
        cfg.memberGainDb.clear();
        for (auto it = j["memberGainDb"].begin(); it != j["memberGainDb"].end(); ++it) {
            if (it.value().is_number()) {
                cfg.memberGainDb[it.key()] = std::clamp(it.value().get<float>(), -40.0f, 24.0f);
            }
        }
    }
    if (j.contains("memberMuted") && j["memberMuted"].is_object()) {
        cfg.memberMuted.clear();
        for (auto it = j["memberMuted"].begin(); it != j["memberMuted"].end(); ++it) {
            if (it.value().is_boolean()) {
                cfg.memberMuted[it.key()] = it.value().get<bool>();
            }
        }
    }

    if (j.contains("overlay") && j["overlay"].is_object()) {
        const auto& ov = j["overlay"];
        cfg.overlay.enabled = ov.value("enabled", cfg.overlay.enabled);
        cfg.overlay.layout = ov.value("layout", cfg.overlay.layout);
        cfg.overlay.avatarSize = std::clamp(ov.value("avatarSize", cfg.overlay.avatarSize), 24, 160);
        cfg.overlay.borderRadius = std::clamp(ov.value("borderRadius", cfg.overlay.borderRadius), 0, 50);
        cfg.overlay.fontSize = std::clamp(ov.value("fontSize", cfg.overlay.fontSize), 10, 48);
        cfg.overlay.showNames = ov.value("showNames", cfg.overlay.showNames);
        cfg.overlay.showMutedIcon = ov.value("showMutedIcon", cfg.overlay.showMutedIcon);
        cfg.overlay.onlyShowTalking = ov.value("onlyShowTalking", cfg.overlay.onlyShowTalking);
        cfg.overlay.hideMuted = ov.value("hideMuted", cfg.overlay.hideMuted);
        cfg.overlay.bounceOnTalk = ov.value("bounceOnTalk", cfg.overlay.bounceOnTalk);
        cfg.overlay.accentColor = ov.value("accentColor", cfg.overlay.accentColor);
        cfg.overlay.inactiveOpacity = std::clamp(ov.value("inactiveOpacity", cfg.overlay.inactiveOpacity), 0.1, 1.0);
        cfg.overlay.gap = std::clamp(ov.value("gap", cfg.overlay.gap), 2, 64);
    }

    return cfg;
}

bool ConfigManager::LoadFromFile(const std::filesystem::path& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    configPath_ = path;
    if (!std::filesystem::exists(path)) {
        return false;
    }
    try {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) return false;
        nlohmann::json j = nlohmann::json::parse(ifs);
        config_ = ConfigFromJson(j, config_);
        return true;
    } catch (...) {
        return false;
    }
}

bool ConfigManager::SaveToFile() const {
    PluginConfig cfgCopy;
    std::filesystem::path pathCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cfgCopy = config_;
        pathCopy = configPath_;
    }

    try {
        std::filesystem::create_directories(pathCopy.parent_path());
        auto tmpPath = pathCopy;
        tmpPath += L".tmp";
        {
            std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
            if (!ofs) return false;
            ofs << ConfigToJson(cfgCopy).dump(2);
            ofs.flush();
            if (!ofs) return false;
        }
        std::error_code ec;
        std::filesystem::rename(tmpPath, pathCopy, ec);
        if (ec) {
            std::filesystem::copy_file(tmpPath, pathCopy,
                std::filesystem::copy_options::overwrite_existing, ec);
            std::filesystem::remove(tmpPath, ec);
            return !ec;
        }
        return true;
    } catch (...) {
        return false;
    }
}

PluginConfig ConfigManager::Get() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_;
}

void ConfigManager::Update(const PluginConfig& newConfig, bool persist) {
    std::vector<ChangeCallback> cbs;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        config_ = newConfig;
        cbs = listeners_;
    }
    if (persist) {
        SaveToFile();
    }
    for (const auto& cb : cbs) {
        if (cb) cb(newConfig);
    }
}

bool ConfigManager::UpdateFromJson(const nlohmann::json& j, bool persist) {
    PluginConfig updated;
    std::vector<ChangeCallback> cbs;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        updated = ConfigFromJson(j, config_);
        config_ = updated;
        cbs = listeners_;
    }
    if (persist) {
        SaveToFile();
    }
    for (const auto& cb : cbs) {
        if (cb) cb(updated);
    }
    return true;
}

nlohmann::json ConfigManager::ToJson() const {
    return ConfigToJson(Get());
}

void ConfigManager::AddChangeListener(ChangeCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    listeners_.push_back(std::move(cb));
}

} // namespace oopz
