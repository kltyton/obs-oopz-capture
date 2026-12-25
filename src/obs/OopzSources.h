#pragma once

#include "config/ConfigManager.h"
#include "core/MemberAudioHub.h"

#include <functional>
#include <string>
#include <vector>

namespace oopz {

struct SettingsHostActions {
    std::function<bool()> onLaunchWebApp;
    std::function<void()> onStopWebApp;
    std::function<bool()> onIsWebAppRunning;
    std::function<void(bool enable)> onToggleMock;
    std::function<bool(bool start)> onToggleManualRecording;
    std::function<std::vector<ProcessInfoItem>()> onListProcesses;
    std::function<void(const std::string& path)> onOpenFolder;
    std::function<void()> onRestartDesktopCapture;
};

void ShowOopzDockPanel();

void RegisterOopzMemberSource(MemberAudioHub* hub, ConfigManager* config);
void RegisterOopzMixSource(MemberAudioHub* hub, ConfigManager* config);

} // namespace oopz
