#include <obs-module.h>
#include <obs-frontend-api.h>

#include "capture/DesktopOverlayWsClient.h"
#include "capture/OopzCloudApiClient.h"
#include "capture/WasapiMicCapture.h"
#include "capture/WasapiProcessCapture.h"
#include "capture/WebAppLauncher.h"
#include "config/ConfigManager.h"
#include "core/DesktopSmartRouter.h"
#include "core/MemberAudioHub.h"
#include "core/MockSignalGenerator.h"
#include "export/MultiTrackRecorder.h"
#include "obs/ObsAutoTrackSync.h"
#include "obs/OopzSources.h"
#include "server/WebBridgeServer.h"
#include "ui/OopzDockWidget.h"

#include <QDockWidget>
#include <QMainWindow>
#include <QPointer>
#include <QWidget>

#include <windows.h>
#include <shellapi.h>

#include <memory>
#include <string>

// Manual OBS module declaration so obs_module_ver() reports OBS 28.0.0 compatibility.
// This allows OBS 28 / 29 / 30 / 31 / 32 / 33 to load this DLL without MODULE_INCOMPATIBLE_VER.
static obs_module_t* g_obsModulePointer = nullptr;
extern "C" {
MODULE_EXPORT void obs_module_set_pointer(obs_module_t* module) {
    g_obsModulePointer = module;
}
obs_module_t* obs_current_module(void) {
    return g_obsModulePointer;
}
MODULE_EXPORT uint32_t obs_module_ver(void) {
    return MAKE_SEMANTIC_VERSION(28, 0, 0);
}
MODULE_EXPORT const char* obs_module_description(void) {
    return "OOPZ Multi-Track Audio Capture & Speaker Marker Plugin for OBS Studio";
}
}
OBS_MODULE_USE_DEFAULT_LOCALE("obs-oopz-capture", "zh-CN")

namespace {

constexpr const char* kDockId = "obs_oopz_capture_dock";

struct PluginRuntime {
    std::unique_ptr<oopz::ConfigManager> config;
    std::unique_ptr<oopz::MemberAudioHub> hub;
    std::unique_ptr<oopz::DesktopSmartRouter> smartRouter;
    std::unique_ptr<oopz::DesktopOverlayWsClient> desktopWs;
    std::unique_ptr<oopz::OopzCloudApiClient> cloudApi;
    std::unique_ptr<oopz::WasapiProcessCapture> wasapi;
    std::unique_ptr<oopz::WasapiMicCapture> micCapture;
    std::unique_ptr<oopz::MultiTrackRecorder> recorder;
    std::unique_ptr<oopz::MockSignalGenerator> mockGen;
    std::unique_ptr<oopz::WebBridgeServer> webBridge;
    std::unique_ptr<oopz::WebAppLauncher> webLauncher;
    std::unique_ptr<oopz::ObsAutoTrackSync> autoSync;

    QPointer<oopz::OopzDockWidget> dockWidget;
    QPointer<QDockWidget> legacyDock;
    bool registeredById = false;
};

std::unique_ptr<PluginRuntime> g_rt;

// Dynamic lookups so OBS 28 / 29 / 30 / 31 / 32 / 33 all load cleanly
using AddChapterFn = bool (*)(const char* name);
using AddDockByIdFn = bool (*)(const char* id, const char* title, void* widget);
using RemoveDockFn = void (*)(const char* id);
using AddLegacyDockFn = void (*)(void* dock);

HMODULE GetFrontendModule() {
    return GetModuleHandleW(L"obs-frontend-api.dll");
}

void TryAddObsChapter(const char* name) {
    static AddChapterFn fn = []() -> AddChapterFn {
        HMODULE mod = GetFrontendModule();
        return mod ? reinterpret_cast<AddChapterFn>(GetProcAddress(mod, "obs_frontend_recording_add_chapter")) : nullptr;
    }();
    if (fn && name && obs_frontend_recording_active() && !obs_frontend_recording_paused()) {
        fn(name);
    }
}

void RegisterDockWidget(oopz::OopzDockWidget* widget) {
    if (!g_rt || !widget) return;
    HMODULE mod = GetFrontendModule();
    auto addById = mod ? reinterpret_cast<AddDockByIdFn>(GetProcAddress(mod, "obs_frontend_add_dock_by_id")) : nullptr;
    if (addById) {
        if (addById(kDockId, obs_module_text("DockTitle"), widget)) {
            g_rt->registeredById = true;
            return;
        }
    }

    // Fallback for OBS 28/29
    auto addLegacy = mod ? reinterpret_cast<AddLegacyDockFn>(GetProcAddress(mod, "obs_frontend_add_dock")) : nullptr;
    if (addLegacy) {
        auto* mainWin = static_cast<QMainWindow*>(obs_frontend_get_main_window());
        auto* qdock = new QDockWidget(QString::fromUtf8(obs_module_text("DockTitle")), mainWin);
        qdock->setObjectName(QString::fromLatin1(kDockId));
        qdock->setWidget(widget);
        qdock->setFeatures(QDockWidget::DockWidgetClosable |
                           QDockWidget::DockWidgetMovable |
                           QDockWidget::DockWidgetFloatable);
        addLegacy(qdock);
        g_rt->legacyDock = qdock;
    }
}

void UnregisterDockWidget() {
    if (!g_rt) return;
    if (g_rt->dockWidget) {
        g_rt->dockWidget->Shutdown();
    }
    if (g_rt->registeredById) {
        HMODULE mod = GetFrontendModule();
        auto removeDock = mod ? reinterpret_cast<RemoveDockFn>(GetProcAddress(mod, "obs_frontend_remove_dock")) : nullptr;
        if (removeDock) {
            removeDock(kDockId);
        }
        g_rt->registeredById = false;
    }
    g_rt->dockWidget = nullptr;
    g_rt->legacyDock = nullptr;
}

void OnOpenDockMenu(void*) {
    oopz::ShowOopzDockPanel();
}

void OnObsFrontendEvent(enum obs_frontend_event event, void*) {
    if (!g_rt || !g_rt->recorder || !g_rt->config) return;
    const auto cfg = g_rt->config->Get();

    switch (event) {
        case OBS_FRONTEND_EVENT_FINISHED_LOADING:
            if (g_rt->dockWidget) {
                g_rt->dockWidget->SetObsReady(true);
            }
            if (!cfg.firstRunTracksCreated) {
                // Dock cleanly on the right side of OBS on first launch so user sees it immediately
                if (auto* mainWin = static_cast<QMainWindow*>(obs_frontend_get_main_window())) {
                    QDockWidget* qdock = g_rt->legacyDock
                                             ? g_rt->legacyDock.data()
                                             : (g_rt->dockWidget ? qobject_cast<QDockWidget*>(g_rt->dockWidget->parentWidget()) : nullptr);
                    if (qdock) {
                        qdock->setFloating(false);
                        mainWin->addDockWidget(Qt::RightDockWidgetArea, qdock);
                        qdock->show();
                        qdock->raise();
                    }
                }
                auto updated = cfg;
                updated.firstRunTracksCreated = true;
                g_rt->config->Update(updated, true);
            }
            // Auto-launch built-in OOPZ Web / Companion window on OBS start when enabled
            if (cfg.autoLaunchWebOnStart && g_rt->webLauncher) {
                if (cfg.captureMode == oopz::CaptureMode::WebOnly) {
                    g_rt->webLauncher->Launch(oopz::WebLaunchProfile::MainWeb, false);
                } else if (cfg.captureMode == oopz::CaptureMode::CompanionWebDesktop) {
                    g_rt->webLauncher->Launch(oopz::WebLaunchProfile::Companion, cfg.companionStartMinimized);
                }
            }
            break;
        case OBS_FRONTEND_EVENT_RECORDING_STARTED:
            if (cfg.syncWithObsRecording) {
                blog(LOG_INFO, "[obs-oopz-capture] OBS recording started -> starting multi-track capture.");
                g_rt->recorder->StartSession(true);
            }
            break;
        case OBS_FRONTEND_EVENT_RECORDING_PAUSED:
            if (g_rt->recorder->GetStatus().active && g_rt->recorder->GetStatus().triggeredByObs) {
                g_rt->recorder->PauseSession();
            }
            break;
        case OBS_FRONTEND_EVENT_RECORDING_UNPAUSED:
            if (g_rt->recorder->GetStatus().active && g_rt->recorder->GetStatus().triggeredByObs) {
                g_rt->recorder->ResumeSession();
            }
            break;
        case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
            if (g_rt->recorder->GetStatus().active && g_rt->recorder->GetStatus().triggeredByObs) {
                std::string lastVideo;
                char* recPath = obs_frontend_get_last_recording();
                if (recPath) {
                    lastVideo = recPath;
                    bfree(recPath);
                }
                blog(LOG_INFO, "[obs-oopz-capture] OBS recording stopped (%s) -> finalizing tracks.",
                     lastVideo.c_str());
                g_rt->recorder->StopSession(lastVideo);
            }
            break;
        case OBS_FRONTEND_EVENT_EXIT:
            if (g_rt->recorder && g_rt->recorder->GetStatus().active) {
                g_rt->recorder->StopSession();
            }
            UnregisterDockWidget();
            break;
        default:
            break;
    }
}

} // namespace

namespace oopz {

void ShowOopzDockPanel() {
    if (!g_rt) return;
    QWidget* target = nullptr;
    if (g_rt->legacyDock) {
        target = g_rt->legacyDock;
    } else if (g_rt->dockWidget) {
        target = g_rt->dockWidget->parentWidget() ? g_rt->dockWidget->parentWidget()
                                                  : static_cast<QWidget*>(g_rt->dockWidget);
    }
    if (target) {
        target->show();
        target->raise();
        target->activateWindow();
    }
}

} // namespace oopz

bool obs_module_load(void) {
    blog(LOG_INFO, "[obs-oopz-capture] Loading plugin v1.3.1 (Qt6 Native Dock, OBS 28-33 ABI)...");

    g_rt = std::make_unique<PluginRuntime>();
    g_rt->config = std::make_unique<oopz::ConfigManager>();
    g_rt->config->LoadFromFile(oopz::ConfigManager::GetDefaultConfigPath());

    g_rt->hub = std::make_unique<oopz::MemberAudioHub>(*g_rt->config);
    g_rt->smartRouter = std::make_unique<oopz::DesktopSmartRouter>(*g_rt->config, *g_rt->hub);
    g_rt->recorder = std::make_unique<oopz::MultiTrackRecorder>(*g_rt->config, *g_rt->hub);
    g_rt->mockGen = std::make_unique<oopz::MockSignalGenerator>(*g_rt->hub);
    g_rt->autoSync = std::make_unique<oopz::ObsAutoTrackSync>(*g_rt->config, *g_rt->hub);
    g_rt->cloudApi = std::make_unique<oopz::OopzCloudApiClient>(*g_rt->config, *g_rt->hub);

    g_rt->recorder->SetObsChapterCallback([](const std::string& chapterName) {
        TryAddObsChapter(chapterName.c_str());
    });

    g_rt->webBridge = std::make_unique<oopz::WebBridgeServer>(*g_rt->config, *g_rt->hub);
    if (g_rt->webBridge->Start(0)) {
        blog(LOG_INFO, "[obs-oopz-capture] Internal WebBridge WS listening on 127.0.0.1:%u",
             g_rt->webBridge->BoundPort());
    }
    g_rt->webLauncher = std::make_unique<oopz::WebAppLauncher>(*g_rt->hub, *g_rt->webBridge);

    g_rt->desktopWs = std::make_unique<oopz::DesktopOverlayWsClient>(
        *g_rt->config, *g_rt->hub,
        [](bool, const std::vector<oopz::MemberInfo>& members) {
            if (g_rt && g_rt->smartRouter) {
                g_rt->smartRouter->OnMembersUpdated(members, oopz::NowSteadyNs());
            }
        });

    g_rt->wasapi = std::make_unique<oopz::WasapiProcessCapture>(
        *g_rt->config, *g_rt->hub,
        [](const float* stereo48k, uint32_t frames, uint64_t tsNs) {
            if (g_rt && g_rt->smartRouter) {
                g_rt->smartRouter->ProcessAudio48kStereo(stereo48k, frames, tsNs);
            }
        });

    g_rt->micCapture = std::make_unique<oopz::WasapiMicCapture>(*g_rt->config, *g_rt->hub);

    oopz::SettingsHostActions actions;
    actions.onLaunchWebApp = []() -> bool {
        if (!g_rt || !g_rt->webLauncher || !g_rt->config) return false;
        const auto c = g_rt->config->Get();
        if (c.captureMode == oopz::CaptureMode::CompanionWebDesktop) {
            return g_rt->webLauncher->Launch(oopz::WebLaunchProfile::Companion, false);
        }
        return g_rt->webLauncher->Launch(oopz::WebLaunchProfile::MainWeb, false);
    };
    actions.onLaunchCompanionApp = [](bool minimized) -> bool {
        return g_rt && g_rt->webLauncher
                   ? g_rt->webLauncher->Launch(oopz::WebLaunchProfile::Companion, minimized)
                   : false;
    };
    actions.onStopWebApp = []() {
        if (g_rt && g_rt->webLauncher) g_rt->webLauncher->Stop();
    };
    actions.onIsWebAppRunning = []() -> bool {
        return g_rt && g_rt->webLauncher ? g_rt->webLauncher->IsRunning() : false;
    };
    actions.onToggleMock = [](bool enable) {
        if (!g_rt || !g_rt->mockGen) return;
        if (enable) g_rt->mockGen->Start();
        else g_rt->mockGen->Stop();
    };
    actions.onToggleManualRecording = [](bool start) -> bool {
        if (!g_rt || !g_rt->recorder) return false;
        if (start) return g_rt->recorder->StartSession(false);
        return g_rt->recorder->StopSession();
    };
    actions.onListProcesses = []() {
        return oopz::WasapiProcessCapture::ListRunningProcesses();
    };
    actions.onOpenFolder = [](const std::string& path) {
        std::wstring w = oopz::Utf8ToWide(path);
        ShellExecuteW(nullptr, L"explore", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    };
    actions.onRestartDesktopCapture = []() {
        if (!g_rt) return;
        if (g_rt->desktopWs) g_rt->desktopWs->Restart();
        if (g_rt->wasapi) g_rt->wasapi->Restart();
    };
    actions.onCloudPasswordLogin = [](const std::string& phone, const std::string& password) -> oopz::CloudLoginResult {
        if (!g_rt || !g_rt->cloudApi) return {};
        return g_rt->cloudApi->LoginWithPassword(phone, password);
    };
    actions.onCloudTokenConnect = [](const std::string& jwtToken, const std::string& uid,
                                     const std::string& deviceId, const std::string& privateKeyPem,
                                     const std::string& baseUrl) -> oopz::CloudLoginResult {
        if (!g_rt || !g_rt->cloudApi) return {};
        return g_rt->cloudApi->ConnectWithToken(jwtToken, uid, deviceId, privateKeyPem, baseUrl);
    };
    actions.onCloudClearCredentials = []() {
        if (g_rt && g_rt->cloudApi) g_rt->cloudApi->ClearCredentials();
    };
    actions.onRestartCloudApi = []() {
        if (g_rt && g_rt->cloudApi) g_rt->cloudApi->Restart();
    };
    actions.onApplyDesktopOverlayOptions = []() {
        if (!g_rt || !g_rt->config) return;
        const auto c = g_rt->config->Get();
        if (c.autoEnableDesktopOverlay && oopz::DesktopOverlayWsClient::EnsureDesktopOverlayEnabled()) {
            if (g_rt->hub) g_rt->hub->SetDesktopOverlayPendingRestart(true);
        }
        if (c.autoHideDesktopOverlay) {
            oopz::DesktopOverlayWsClient::HideDesktopOverlayWindowIfRunning();
        }
    };

    g_rt->desktopWs->Start();
    g_rt->cloudApi->Start();
    g_rt->wasapi->Start();
    g_rt->micCapture->Start();

    // Register OBS audio sources
    oopz::RegisterOopzMemberSource(g_rt->hub.get(), g_rt->config.get());
    oopz::RegisterOopzMixSource(g_rt->hub.get(), g_rt->config.get());

    // Create & register native Qt6 Dock panel
    auto* mainWin = static_cast<QWidget*>(obs_frontend_get_main_window());
    g_rt->dockWidget = new oopz::OopzDockWidget(
        g_rt->hub.get(), g_rt->config.get(), g_rt->autoSync.get(), std::move(actions), mainWin);
    RegisterDockWidget(g_rt->dockWidget);

    // Keep Tools menu entry to show/focus the dock anytime
    obs_frontend_add_tools_menu_item(obs_module_text("ToolsMenuOpenPanel"), OnOpenDockMenu, nullptr);
    obs_frontend_add_event_callback(OnObsFrontendEvent, nullptr);

    blog(LOG_INFO, "[obs-oopz-capture] Loaded successfully.");
    return true;
}

void obs_module_unload(void) {
    blog(LOG_INFO, "[obs-oopz-capture] Unloading plugin...");
    obs_frontend_remove_event_callback(OnObsFrontendEvent, nullptr);
    UnregisterDockWidget();
    if (g_rt) {
        if (g_rt->mockGen) g_rt->mockGen->Stop();
        if (g_rt->recorder) g_rt->recorder->StopSession();
        if (g_rt->webLauncher) g_rt->webLauncher->Stop();
        if (g_rt->micCapture) g_rt->micCapture->Stop();
        if (g_rt->wasapi) g_rt->wasapi->Stop();
        if (g_rt->cloudApi) g_rt->cloudApi->Stop();
        if (g_rt->desktopWs) g_rt->desktopWs->Stop();
        if (g_rt->webBridge) g_rt->webBridge->Stop();
        g_rt.reset();
    }
    blog(LOG_INFO, "[obs-oopz-capture] Unloaded cleanly.");
}
