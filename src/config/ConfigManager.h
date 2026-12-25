#pragma once

#include "core/Types.h"

#include <functional>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace oopz {

class ConfigManager {
public:
    using ChangeCallback = std::function<void(const PluginConfig&)>;

    ConfigManager();

    bool LoadFromFile(const std::filesystem::path& path);
    bool SaveToFile() const;

    PluginConfig Get() const;
    void Update(const PluginConfig& newConfig, bool persist = true);
    bool UpdateFromJson(const nlohmann::json& j, bool persist = true);

    nlohmann::json ToJson() const;
    static nlohmann::json ConfigToJson(const PluginConfig& cfg);
    static PluginConfig ConfigFromJson(const nlohmann::json& j, const PluginConfig& base);

    void AddChangeListener(ChangeCallback cb);
    std::filesystem::path GetConfigPath() const;
    static std::filesystem::path GetDefaultConfigPath();

private:
    mutable std::mutex mutex_;
    PluginConfig config_;
    std::filesystem::path configPath_;
    std::vector<ChangeCallback> listeners_;
};

} // namespace oopz
