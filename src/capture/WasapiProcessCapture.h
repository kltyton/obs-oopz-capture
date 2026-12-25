#pragma once

#include "config/ConfigManager.h"
#include "core/MemberAudioHub.h"
#include "core/Types.h"

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace oopz {

class WasapiProcessCapture {
public:
    using AudioCallback = std::function<void(const float* stereo48k, uint32_t frameCount, uint64_t timestampNs)>;

    WasapiProcessCapture(ConfigManager& config, MemberAudioHub& hub, AudioCallback onAudio);
    ~WasapiProcessCapture();

    void Start();
    void Stop();
    void Restart();

    static std::vector<ProcessInfoItem> ListRunningProcesses();
    static uint32_t FindProcessByName(const std::string& processName);

private:
    void RunLoop();
    bool CapturePidUntilExit(uint32_t pid);

    ConfigManager& config_;
    MemberAudioHub& hub_;
    AudioCallback onAudio_;

    std::atomic<bool> running_{false};
    std::atomic<bool> restartRequested_{false};
    std::thread thread_;
};

} // namespace oopz
