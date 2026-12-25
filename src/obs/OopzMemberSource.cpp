#include "obs/OopzSources.h"

#include <obs-module.h>
#include <util/platform.h>

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>
#include <vector>

namespace oopz {

namespace {

MemberAudioHub* g_memberHub = nullptr;
ConfigManager* g_memberConfig = nullptr;

enum class BindMode : int {
    BySlot = 0,
    ByMemberKey = 1
};

struct MemberSourceContext {
    obs_source_t* source = nullptr;
    uint64_t sinkHandle = 0;

    std::mutex cfgMutex;
    BindMode bindMode = BindMode::BySlot;
    int slotIndex = 1;
    std::string memberKey;
    float gainLinear = 1.0f;

    std::vector<float> leftPlane;
    std::vector<float> rightPlane;
};

bool OnOpenPanelButtonClicked(obs_properties_t*, obs_property_t*, void*) {
    if (!g_memberConfig) return false;
    const auto cfg = g_memberConfig->Get();
    const std::wstring url = L"http://127.0.0.1:" + std::to_wstring(cfg.serverPort) + L"/";
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return false;
}

const char* MemberSourceGetName(void*) {
    return obs_module_text("SourceMemberName");
}

void MemberSourceUpdate(void* data, obs_data_t* settings) {
    auto* ctx = static_cast<MemberSourceContext*>(data);
    std::lock_guard<std::mutex> lock(ctx->cfgMutex);
    ctx->bindMode = static_cast<BindMode>(obs_data_get_int(settings, "bind_mode"));
    ctx->slotIndex = static_cast<int>(std::clamp<long long>(obs_data_get_int(settings, "slot_index"), 1, kMaxSlots));
    const char* key = obs_data_get_string(settings, "member_key");
    ctx->memberKey = key ? key : "";
    const double db = obs_data_get_double(settings, "gain_db");
    ctx->gainLinear = (db <= -60.0) ? 0.0f : static_cast<float>(std::pow(10.0, db / 20.0));
}

void* MemberSourceCreate(obs_data_t* settings, obs_source_t* source) {
    auto* ctx = new MemberSourceContext();
    ctx->source = source;
    MemberSourceUpdate(ctx, settings);

    if (g_memberHub) {
        ctx->sinkHandle = g_memberHub->AddAudioSink([ctx](const StereoAudioChunk& chunk) {
            if (!ctx->source || !chunk.stereoInterleaved || chunk.frameCount == 0) return;
            // Ignore synthetic tracks for member source
            if (chunk.trackId == kTrackIdFullMix ||
                chunk.trackId == kTrackIdOverlap ||
                chunk.trackId == kTrackIdUnassigned) {
                return;
            }

            BindMode mode;
            int slot;
            std::string key;
            float gain;
            {
                std::lock_guard<std::mutex> lock(ctx->cfgMutex);
                mode = ctx->bindMode;
                slot = ctx->slotIndex;
                key = ctx->memberKey;
                gain = ctx->gainLinear;
            }

            bool matched = false;
            if (mode == BindMode::BySlot) {
                matched = (chunk.assignedSlot == slot);
            } else if (!key.empty()) {
                const std::string resolved = g_memberHub->ResolveMemberIdForKey(key);
                matched = (chunk.trackId == resolved || chunk.trackName == key);
            }
            if (!matched) return;

            ctx->leftPlane.resize(chunk.frameCount);
            ctx->rightPlane.resize(chunk.frameCount);
            for (uint32_t i = 0; i < chunk.frameCount; ++i) {
                ctx->leftPlane[i] = std::clamp(chunk.stereoInterleaved[i * 2] * gain, -1.0f, 1.0f);
                ctx->rightPlane[i] = std::clamp(chunk.stereoInterleaved[i * 2 + 1] * gain, -1.0f, 1.0f);
            }

            struct obs_source_audio audio{};
            audio.data[0] = reinterpret_cast<const uint8_t*>(ctx->leftPlane.data());
            audio.data[1] = reinterpret_cast<const uint8_t*>(ctx->rightPlane.data());
            audio.frames = chunk.frameCount;
            audio.speakers = SPEAKERS_STEREO;
            audio.format = AUDIO_FORMAT_FLOAT_PLANAR;
            audio.samples_per_sec = kDefaultSampleRate;
            audio.timestamp = os_gettime_ns();
            obs_source_output_audio(ctx->source, &audio);
        });
    }

    return ctx;
}

void MemberSourceDestroy(void* data) {
    auto* ctx = static_cast<MemberSourceContext*>(data);
    if (g_memberHub && ctx->sinkHandle != 0) {
        g_memberHub->RemoveAudioSink(ctx->sinkHandle);
    }
    delete ctx;
}

void MemberSourceDefaults(obs_data_t* settings) {
    obs_data_set_default_int(settings, "bind_mode", static_cast<int>(BindMode::BySlot));
    obs_data_set_default_int(settings, "slot_index", 1);
    obs_data_set_default_string(settings, "member_key", "");
    obs_data_set_default_double(settings, "gain_db", 0.0);
}

obs_properties_t* MemberSourceProperties(void*) {
    obs_properties_t* props = obs_properties_create();

    obs_property_t* modeList = obs_properties_add_list(
        props, "bind_mode", obs_module_text("PropBindMode"),
        OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(modeList, obs_module_text("PropBindModeSlot"), static_cast<int>(BindMode::BySlot));
    obs_property_list_add_int(modeList, obs_module_text("PropBindModeMember"), static_cast<int>(BindMode::ByMemberKey));

    obs_properties_add_int(props, "slot_index", obs_module_text("PropSlotIndex"), 1, kMaxSlots, 1);

    obs_property_t* memberList = obs_properties_add_list(
        props, "member_key", obs_module_text("PropMemberKey"),
        OBS_COMBO_TYPE_EDITABLE, OBS_COMBO_FORMAT_STRING);
    if (g_memberHub) {
        for (const auto& m : g_memberHub->GetMembers()) {
            if (!m.isSelf) {
                obs_property_list_add_string(memberList, m.name.c_str(), m.name.c_str());
            }
        }
    }

    obs_properties_add_float_slider(props, "gain_db", obs_module_text("PropGainDb"), -30.0, 18.0, 0.5);
    obs_properties_add_button2(props, "open_panel", obs_module_text("PropOpenPanel"), OnOpenPanelButtonClicked, nullptr);
    return props;
}

struct obs_source_info g_memberSourceInfo{};

} // namespace

void RegisterOopzMemberSource(MemberAudioHub* hub, ConfigManager* config) {
    g_memberHub = hub;
    g_memberConfig = config;

    g_memberSourceInfo = {};
    g_memberSourceInfo.id = "obs_oopz_member_source";
    g_memberSourceInfo.type = OBS_SOURCE_TYPE_INPUT;
    g_memberSourceInfo.output_flags = OBS_SOURCE_AUDIO;
    g_memberSourceInfo.get_name = MemberSourceGetName;
    g_memberSourceInfo.create = MemberSourceCreate;
    g_memberSourceInfo.destroy = MemberSourceDestroy;
    g_memberSourceInfo.get_defaults = MemberSourceDefaults;
    g_memberSourceInfo.get_properties = MemberSourceProperties;
    g_memberSourceInfo.update = MemberSourceUpdate;

    obs_register_source(&g_memberSourceInfo);
}

} // namespace oopz
