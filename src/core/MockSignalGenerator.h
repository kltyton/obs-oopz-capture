#pragma once

#include "core/MemberAudioHub.h"

#include <atomic>
#include <thread>

namespace oopz {

// Built-in 4-speaker simulator with distinct tones and overlap intervals,
// enabling full end-to-end testing of OBS mixer tracks, multi-track WAV/FLAC recording,
// SRT/Audacity/JSON markers, and Overlay visuals without needing live OOPZ teammates.
class MockSignalGenerator {
public:
    explicit MockSignalGenerator(MemberAudioHub& hub);
    ~MockSignalGenerator();

    void Start();
    void Stop();
    bool IsRunning() const { return running_.load(); }

private:
    void RunLoop();

    MemberAudioHub& hub_;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

} // namespace oopz
