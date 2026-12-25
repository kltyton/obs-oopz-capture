#include "core/MockSignalGenerator.h"

#include <chrono>
#include <cmath>
#include <vector>

namespace oopz {

namespace {
constexpr double kTwoPi = 6.2831853071795864769;
}

MockSignalGenerator::MockSignalGenerator(MemberAudioHub& hub) : hub_(hub) {}

MockSignalGenerator::~MockSignalGenerator() {
    Stop();
}

void MockSignalGenerator::Start() {
    if (running_.exchange(true)) return;
    hub_.SetMockActive(true);
    thread_ = std::thread(&MockSignalGenerator::RunLoop, this);
}

void MockSignalGenerator::Stop() {
    if (!running_.exchange(false)) return;
    if (thread_.joinable()) {
        thread_.join();
    }
    hub_.SetMockActive(false);
}

void MockSignalGenerator::RunLoop() {
    struct MockPeer {
        std::string id;
        std::string name;
        double freqHz;
        double phase = 0.0;
    };

    std::vector<MockPeer> peers = {
        {"mock_u1", "张三 (模拟)", 329.63}, // E4
        {"mock_u2", "李四 (模拟)", 392.00}, // G4
        {"mock_u3", "王五 (模拟)", 493.88}, // B4
        {"mock_u4", "赵六 (模拟)", 587.33}, // D5
    };

    std::vector<float> buf(kFrameBlockSamples * 2, 0.0f);
    std::vector<float> mixBuf(kFrameBlockSamples * 2, 0.0f);

    uint64_t tick = 0;
    auto nextWake = std::chrono::steady_clock::now();

    while (running_.load()) {
        // 12-second repeating scenario:
        // 0-2.5s: Peer 0 talks
        // 2.5-5.0s: Peer 1 talks
        // 5.0-7.5s: Peer 0 + Peer 2 overlap!
        // 7.5-9.5s: Peer 3 talks
        // 9.5-11.0s: Peer 1 + Peer 3 overlap!
        // 11.0-12.0s: Silence pause
        const uint64_t cycleMs = (tick * 10) % 12000;
        bool talking[4] = {false, false, false, false};
        if (cycleMs < 2500) {
            talking[0] = true;
        } else if (cycleMs < 5000) {
            talking[1] = true;
        } else if (cycleMs < 7500) {
            talking[0] = true;
            talking[2] = true;
        } else if (cycleMs < 9500) {
            talking[3] = true;
        } else if (cycleMs < 11000) {
            talking[1] = true;
            talking[3] = true;
        }

        const uint64_t nowNs = NowSteadyNs();

        // Update member metadata every 100ms
        if (tick % 10 == 0) {
            std::vector<MemberInfo> infos;
            infos.reserve(peers.size());
            for (size_t i = 0; i < peers.size(); ++i) {
                MemberInfo m;
                m.id = peers[i].id;
                m.name = peers[i].name;
                m.sourceKind = SourceKind::Mock;
                m.talking = talking[i];
                m.muted = false;
                m.active = true;
                infos.push_back(std::move(m));
            }
            hub_.UpsertMockMembers(infos);
        }

        std::fill(mixBuf.begin(), mixBuf.end(), 0.0f);
        for (size_t i = 0; i < peers.size(); ++i) {
            if (!talking[i]) continue;

            // Gentle syllable amplitude envelope
            const double envFreq = 3.5 + 0.5 * static_cast<double>(i);
            const double tSec = static_cast<double>(tick) * 0.01;
            const float env = 0.16f * (0.65f + 0.35f * static_cast<float>(std::sin(kTwoPi * envFreq * tSec)));
            const double phaseInc = kTwoPi * peers[i].freqHz / static_cast<double>(kDefaultSampleRate);

            for (uint32_t f = 0; f < kFrameBlockSamples; ++f) {
                const float sample = env * static_cast<float>(
                    std::sin(peers[i].phase) * 0.75 + std::sin(peers[i].phase * 2.0) * 0.25);
                peers[i].phase += phaseInc;
                if (peers[i].phase >= kTwoPi) peers[i].phase -= kTwoPi;

                buf[f * 2] = sample;
                buf[f * 2 + 1] = sample;
                mixBuf[f * 2] = std::clamp(mixBuf[f * 2] + sample, -1.0f, 1.0f);
                mixBuf[f * 2 + 1] = std::clamp(mixBuf[f * 2 + 1] + sample, -1.0f, 1.0f);
            }

            hub_.PushMemberAudio48kStereo(peers[i].id, peers[i].name, SourceKind::Mock,
                                          buf.data(), kFrameBlockSamples, nowNs);
        }

        hub_.PushSyntheticTrack48kStereo(kTrackIdFullMix, "Full Mix", SourceKind::Mock,
                                         mixBuf.data(), kFrameBlockSamples, nowNs);

        ++tick;
        nextWake += std::chrono::milliseconds(10);
        std::this_thread::sleep_until(nextWake);
    }
}

} // namespace oopz
