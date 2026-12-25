#pragma once

#include "config/ConfigManager.h"
#include "core/MemberAudioHub.h"

#include <atomic>
#include <string>
#include <thread>

namespace oopz {

// Captures the user's default Windows microphone via WASAPI so the user themselves
// automatically gets an independent OBS track, VU meter, speaking ring, and aligned recording file.
class WasapiMicCapture {
public:
    WasapiMicCapture(ConfigManager& config, MemberAudioHub& hub);
    ~WasapiMicCapture();

    void Start();
    void Stop();
    bool IsActive() const { return active_.load(); }

private:
    void RunLoop();
    bool CaptureDefaultMicLoop();

    ConfigManager& config_;
    MemberAudioHub& hub_;

    std::atomic<bool> running_{false};
    std::atomic<bool> active_{false};
    std::thread thread_;
};

} // namespace oopz
