#include "obs/OopzSources.h"

#include <obs-module.h>
#include <util/platform.h>

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>
#include <vector>

namespace oopz {

namespace {

MemberAudioHub* g_mixHub = nullptr;
ConfigManager* g_mixConfig = nullptr;

struct MixSourceContext {
    obs_source_t* source = nullptr;
    uint64_t sinkHandle = 0;

    std::mutex cfgMutex;
    MixSourceMode mixMode = MixSourceMode::AllMembers;
    int overflowAfterSlot = 4;
    float gainLinear = 1.0f;

    // 10ms accumulator for clean multi-speaker WebBridge summing without timestamp collisions
    std::mutex mixMutex;
    std::vector<float> accumLeft;
    std::vector<float> accumRight;
    uint32_t accumFrames = 0;
    bool hasData = false;

    std::atomic<bool> running{false};
    std::thread flushThread;
};

bool OnMixOpenPanelClicked(obs_properties_t*, obs_property_t*, void*) {
    if (!g_mixConfig) return false;
    const auto cfg = g_mixConfig->Get();
    const std::wstring url = L"http://127.0.0.1:" + std::to_wstring(cfg.serverPort) + L"/";
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return false;
}

const char* MixSourceGetName(void*) {
    return obs_module_text("SourceMixName");
}

void MixSourceUpdate(void* data, obs_data_t* settings) {
    auto* ctx = static_cast<MixSourceContext*>(data);
    std::lock_guard<std::mutex> lock(ctx->cfgMutex);
    ctx->mixMode = static_cast<MixSourceMode>(obs_data_get_int(settings, "mix_mode"));
    ctx->overflowAfterSlot = static_cast<int>(std::clamp<long long>(obs_data_get_int(settings, "overflow_after"), 1, kMaxSlots));
    const double db = obs_data_get_double(settings, "gain_db");
    ctx->gainLinear = (db <= -60.0) ? 0.0f : static_cast<float>(std::pow(10.0, db / 20.0));
}

void MixFlushLoop(MixSourceContext* ctx) {
    std::vector<float> outL;
    std::vector<float> outR;
    auto nextWake = std::chrono::steady_clock::now();

    while (ctx->running.load()) {
        nextWake += std::chrono::milliseconds(10);
        std::this_thread::sleep_until(nextWake);

        uint32_t frames = 0;
        {
            std::lock_guard<std::mutex> lock(ctx->mixMutex);
            if (!ctx->hasData || ctx->accumFrames == 0) continue;
            frames = ctx->accumFrames;
            outL.assign(ctx->accumLeft.begin(), ctx->accumLeft.begin() + frames);
            outR.assign(ctx->accumRight.begin(), ctx->accumRight.begin() + frames);
            std::fill(ctx->accumLeft.begin(), ctx->accumLeft.begin() + frames, 0.0f);
            std::fill(ctx->accumRight.begin(), ctx->accumRight.begin() + frames, 0.0f);
            ctx->accumFrames = 0;
            ctx->hasData = false;
        }

        float gain = 1.0f;
        {
            std::lock_guard<std::mutex> lock(ctx->cfgMutex);
            gain = ctx->gainLinear;
        }
        for (uint32_t i = 0; i < frames; ++i) {
            outL[i] = std::clamp(outL[i] * gain, -1.0f, 1.0f);
            outR[i] = std::clamp(outR[i] * gain, -1.0f, 1.0f);
        }

        struct obs_source_audio audio{};
        audio.data[0] = reinterpret_cast<const uint8_t*>(outL.data());
        audio.data[1] = reinterpret_cast<const uint8_t*>(outR.data());
        audio.frames = frames;
        audio.speakers = SPEAKERS_STEREO;
        audio.format = AUDIO_FORMAT_FLOAT_PLANAR;
        audio.samples_per_sec = kDefaultSampleRate;
        audio.timestamp = os_gettime_ns();
        obs_source_output_audio(ctx->source, &audio);
    }
}

void* MixSourceCreate(obs_data_t* settings, obs_source_t* source) {
    auto* ctx = new MixSourceContext();
    ctx->source = source;
    ctx->accumLeft.assign(4096, 0.0f);
    ctx->accumRight.assign(4096, 0.0f);
    MixSourceUpdate(ctx, settings);

    ctx->running.store(true);
    ctx->flushThread = std::thread(MixFlushLoop, ctx);

    if (g_mixHub) {
        ctx->sinkHandle = g_mixHub->AddAudioSink([ctx](const StereoAudioChunk& chunk) {
            if (!ctx->source || !chunk.stereoInterleaved || chunk.frameCount == 0) return;

            MixSourceMode mode;
            int overflowAfter;
            {
                std::lock_guard<std::mutex> lock(ctx->cfgMutex);
                mode = ctx->mixMode;
                overflowAfter = ctx->overflowAfterSlot;
            }

            bool accept = false;
            switch (mode) {
                case MixSourceMode::AllMembers:
                    if (chunk.sourceKind == SourceKind::WebBridge) {
                        accept = (chunk.trackId != kTrackIdFullMix);
                    } else {
                        accept = (chunk.trackId == kTrackIdFullMix);
                    }
                    break;
                case MixSourceMode::UnassignedOverflow:
                    accept = (chunk.trackId != kTrackIdFullMix &&
                              chunk.trackId != kTrackIdOverlap &&
                              chunk.trackId != kTrackIdUnassigned &&
                              (chunk.assignedSlot == 0 || chunk.assignedSlot > overflowAfter));
                    break;
                case MixSourceMode::OverlapAndUnassigned:
                    accept = (chunk.trackId == kTrackIdOverlap || chunk.trackId == kTrackIdUnassigned);
                    break;
            }
            if (!accept) return;

            std::lock_guard<std::mutex> lock(ctx->mixMutex);
            const uint32_t frames = std::min<uint32_t>(chunk.frameCount, static_cast<uint32_t>(ctx->accumLeft.size()));
            for (uint32_t i = 0; i < frames; ++i) {
                ctx->accumLeft[i] += chunk.stereoInterleaved[i * 2];
                ctx->accumRight[i] += chunk.stereoInterleaved[i * 2 + 1];
            }
            ctx->accumFrames = std::max(ctx->accumFrames, frames);
            ctx->hasData = true;
        });
    }

    return ctx;
}

void MixSourceDestroy(void* data) {
    auto* ctx = static_cast<MixSourceContext*>(data);
    if (g_mixHub && ctx->sinkHandle != 0) {
        g_mixHub->RemoveAudioSink(ctx->sinkHandle);
    }
    ctx->running.store(false);
    if (ctx->flushThread.joinable()) {
        ctx->flushThread.join();
    }
    delete ctx;
}

void MixSourceDefaults(obs_data_t* settings) {
    obs_data_set_default_int(settings, "mix_mode", static_cast<int>(MixSourceMode::AllMembers));
    obs_data_set_default_int(settings, "overflow_after", 4);
    obs_data_set_default_double(settings, "gain_db", 0.0);
}

obs_properties_t* MixSourceProperties(void*) {
    obs_properties_t* props = obs_properties_create();
    obs_property_t* list = obs_properties_add_list(
        props, "mix_mode", obs_module_text("PropMixMode"),
        OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(list, obs_module_text("PropMixModeAll"), static_cast<int>(MixSourceMode::AllMembers));
    obs_property_list_add_int(list, obs_module_text("PropMixModeOverflow"), static_cast<int>(MixSourceMode::UnassignedOverflow));
    obs_property_list_add_int(list, obs_module_text("PropMixModeOverlapOnly"), static_cast<int>(MixSourceMode::OverlapAndUnassigned));

    obs_properties_add_int(props, "overflow_after", "兜底起始槽位之后 (Slot > N)", 1, kMaxSlots, 1);
    obs_properties_add_float_slider(props, "gain_db", obs_module_text("PropGainDb"), -30.0, 18.0, 0.5);
    obs_properties_add_button2(props, "open_panel", obs_module_text("PropOpenPanel"), OnMixOpenPanelClicked, nullptr);
    return props;
}

struct obs_source_info g_mixSourceInfo{};

} // namespace

void RegisterOopzMixSource(MemberAudioHub* hub, ConfigManager* config) {
    g_mixHub = hub;
    g_mixConfig = config;

    g_mixSourceInfo = {};
    g_mixSourceInfo.id = "obs_oopz_mix_source";
    g_mixSourceInfo.type = OBS_SOURCE_TYPE_INPUT;
    g_mixSourceInfo.output_flags = OBS_SOURCE_AUDIO;
    g_mixSourceInfo.get_name = MixSourceGetName;
    g_mixSourceInfo.create = MixSourceCreate;
    g_mixSourceInfo.destroy = MixSourceDestroy;
    g_mixSourceInfo.get_defaults = MixSourceDefaults;
    g_mixSourceInfo.get_properties = MixSourceProperties;
    g_mixSourceInfo.update = MixSourceUpdate;

    obs_register_source(&g_mixSourceInfo);
}

} // namespace oopz
