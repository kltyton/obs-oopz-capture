#pragma once

#include "capture/OopzCloudApiClient.h"
#include "config/ConfigManager.h"
#include "core/MemberAudioHub.h"

#include <functional>
#include <string>
#include <vector>

namespace oopz {

struct SettingsHostActions {
    std::function<bool()> onLaunchWebApp;
    std::function<bool(bool minimized)> onLaunchCompanionApp;
    std::function<void()> onStopWebApp;
    std::function<bool()> onIsWebAppRunning;
    std::function<void(bool enable)> onToggleMock;
    std::function<bool(bool start)> onToggleManualRecording;
    std::function<std::vector<ProcessInfoItem>()> onListProcesses;
    std::function<void(const std::string& path)> onOpenFolder;
    std::function<void()> onRestartDesktopCapture;
    std::function<CloudLoginResult(const std::string& phone, const std::string& password)> onCloudPasswordLogin;
    std::function<CloudLoginResult(const std::string& jwtToken, const std::string& uid,
                                   const std::string& deviceId, const std::string& privateKeyPem,
                                   const std::string& baseUrl)> onCloudTokenConnect;
    std::function<void()> onCloudClearCredentials;
    std::function<void()> onRestartCloudApi;
    std::function<void()> onApplyDesktopOverlayOptions;
};

void ShowOopzDockPanel();

void RegisterOopzMemberSource(MemberAudioHub* hub, ConfigManager* config);
void RegisterOopzMixSource(MemberAudioHub* hub, ConfigManager* config);

} // namespace oopz
