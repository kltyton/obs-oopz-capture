#include <obs-module.h>
#include <obs-frontend-api.h>

#include "capture/DesktopOverlayWsClient.h"
#include "capture/WasapiProcessCapture.h"
#include "config/ConfigManager.h"
#include "core/DesktopSmartRouter.h"
#include "core/MemberAudioHub.h"
#include "core/MockSignalGenerator.h"
#include "export/MultiTrackRecorder.h"
#include "obs/OopzSources.h"
#include "server/LocalServer.h"

#include <windows.h>
#include <shellapi.h>

#include <filesystem>
#include <memory>
#include <string>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("obs-oopz-capture", "zh-CN")

MODULE_EXPORT const char* obs_module_description(void) {
    return "OOPZ Multi-Track Audio Capture & Speaker Marker Plugin for OBS Studio";
}

namespace {

struct PluginRuntime {
    std::unique_ptr<oopz::ConfigManager> config;
    std::unique_ptr<oopz::MemberAudioHub> hub;
    std::unique_ptr<oopz::DesktopSmartRouter> smartRouter;
    std::unique_ptr<oopz::DesktopOverlayWsClient> desktopWs;
    std::unique_ptr<oopz::WasapiProcessCapture> wasapi;
    std::unique_ptr<oopz::MultiTrackRecorder> recorder;
    std::unique_ptr<oopz::MockSignalGenerator> mockGen;
    std::unique_ptr<oopz::LocalServer> server;
};

std::unique_ptr<PluginRuntime> g_rt;

std::filesystem::path ResolveDataDirectory() {
    char* modData = obs_module_file("web/index.html");
    if (modData) {
        std::filesystem::path p = oopz::Utf8ToPath(modData);
        bfree(modData);
        // Strip /web/index.html -> plugin data root
        return p.parent_path().parent_path();
    }

    // Fallback: relative to module DLL path
    HMODULE hMod = nullptr;
    if (GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&ResolveDataDirectory), &hMod)) {
        wchar_t dllPath[MAX_PATH]{};
        if (GetModuleFileNameW(hMod, dllPath, MAX_PATH) > 0) {
            auto p = std::filesystem::path(dllPath).parent_path();
            // Typical layouts:
            //   <root>/bin/64bit/obs-oopz-capture.dll -> <root>/data
            //   <obs>/obs-plugins/64bit/obs-oopz-capture.dll -> <obs>/data/obs-plugins/obs-oopz-capture
            auto cand1 = p.parent_path().parent_path() / "data" / "obs-plugins" / "obs-oopz-capture";
            if (std::filesystem::exists(cand1)) return cand1;
            auto cand2 = p.parent_path().parent_path() / "data";
            if (std::filesystem::exists(cand2)) return cand2;
        }
    }
    return std::filesystem::current_path() / "data";
}

void OnOpenControlPanelMenu(void*) {
    if (!g_rt || !g_rt->server) return;
    const uint16_t port = g_rt->server->BoundPort();
    if (port == 0) return;
    const std::wstring url = L"http://127.0.0.1:" + std::to_wstring(port) + L"/";
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void OnObsFrontendEvent(enum obs_frontend_event event, void*) {
    if (!g_rt || !g_rt->recorder || !g_rt->config) return;
    const auto cfg = g_rt->config->Get();

    switch (event) {
        case OBS_FRONTEND_EVENT_RECORDING_STARTED:
            if (cfg.syncWithObsRecording) {
                blog(LOG_INFO, "[obs-oopz-capture] OBS recording started -> starting synchronized multi-track capture.");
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
                blog(LOG_INFO, "[obs-oopz-capture] OBS recording stopped (%s) -> finalizing tracks & markers.",
                     lastVideo.c_str());
                g_rt->recorder->StopSession(lastVideo);
            }
            break;
        case OBS_FRONTEND_EVENT_EXIT:
            if (g_rt->recorder && g_rt->recorder->GetStatus().active) {
                g_rt->recorder->StopSession();
            }
            break;
        default:
            break;
    }
}

} // namespace

bool obs_module_load(void) {
    blog(LOG_INFO, "[obs-oopz-capture] Loading plugin v1.0.0...");

    g_rt = std::make_unique<PluginRuntime>();
    g_rt->config = std::make_unique<oopz::ConfigManager>();
    g_rt->config->LoadFromFile(oopz::ConfigManager::GetDefaultConfigPath());

    g_rt->hub = std::make_unique<oopz::MemberAudioHub>(*g_rt->config);
    g_rt->smartRouter = std::make_unique<oopz::DesktopSmartRouter>(*g_rt->config, *g_rt->hub);
    g_rt->recorder = std::make_unique<oopz::MultiTrackRecorder>(*g_rt->config, *g_rt->hub);
    g_rt->mockGen = std::make_unique<oopz::MockSignalGenerator>(*g_rt->hub);

    g_rt->recorder->SetObsChapterCallback([](const std::string& chapterName) {
        if (obs_frontend_recording_active() && !obs_frontend_recording_paused()) {
            obs_frontend_recording_add_chapter(chapterName.c_str());
        }
    });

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

    oopz::LocalServerCallbacks serverCbs;
    serverCbs.onToggleMock = [](bool enable) {
        if (!g_rt || !g_rt->mockGen) return;
        if (enable) g_rt->mockGen->Start();
        else g_rt->mockGen->Stop();
    };
    serverCbs.onToggleManualRecording = [](bool start) -> bool {
        if (!g_rt || !g_rt->recorder) return false;
        if (start) return g_rt->recorder->StartSession(false);
        return g_rt->recorder->StopSession();
    };
    serverCbs.onListProcesses = []() {
        return oopz::WasapiProcessCapture::ListRunningProcesses();
    };
    serverCbs.onOpenFolder = [](const std::string& path) {
        std::wstring w = oopz::Utf8ToWide(path);
        ShellExecuteW(nullptr, L"explore", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    };
    serverCbs.onRestartDesktopCapture = []() {
        if (!g_rt) return;
        if (g_rt->desktopWs) g_rt->desktopWs->Restart();
        if (g_rt->wasapi) g_rt->wasapi->Restart();
    };

    const auto dataDir = ResolveDataDirectory();
    g_rt->server = std::make_unique<oopz::LocalServer>(
        *g_rt->config, *g_rt->hub, dataDir, std::move(serverCbs));

    const uint16_t desiredPort = g_rt->config->Get().serverPort;
    if (g_rt->server->Start(desiredPort)) {
        blog(LOG_INFO, "[obs-oopz-capture] Control & Bridge Server listening on http://127.0.0.1:%u/",
             g_rt->server->BoundPort());
    } else {
        blog(LOG_WARNING, "[obs-oopz-capture] Failed to start local server on port %u", desiredPort);
    }

    g_rt->desktopWs->Start();
    g_rt->wasapi->Start();

    // Register OBS native audio sources
    oopz::RegisterOopzMemberSource(g_rt->hub.get(), g_rt->config.get());
    oopz::RegisterOopzMixSource(g_rt->hub.get(), g_rt->config.get());

    // Register OBS Tools menu & recording lifecycle hooks
    obs_frontend_add_tools_menu_item(obs_module_text("ToolsMenuOpenPanel"), OnOpenControlPanelMenu, nullptr);
    obs_frontend_add_event_callback(OnObsFrontendEvent, nullptr);

    blog(LOG_INFO, "[obs-oopz-capture] Loaded successfully (dataDir=%s).", oopz::PathToUtf8(dataDir).c_str());
    return true;
}

void obs_module_unload(void) {
    blog(LOG_INFO, "[obs-oopz-capture] Unloading plugin...");
    obs_frontend_remove_event_callback(OnObsFrontendEvent, nullptr);
    if (g_rt) {
        if (g_rt->mockGen) g_rt->mockGen->Stop();
        if (g_rt->recorder) g_rt->recorder->StopSession();
        if (g_rt->wasapi) g_rt->wasapi->Stop();
        if (g_rt->desktopWs) g_rt->desktopWs->Stop();
        if (g_rt->server) g_rt->server->Stop();
        g_rt.reset();
    }
    blog(LOG_INFO, "[obs-oopz-capture] Unloaded cleanly.");
}
