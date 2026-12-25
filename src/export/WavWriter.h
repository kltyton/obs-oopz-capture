#pragma once

#include "export/AudioFileWriter.h"

#include <fstream>
#include <vector>

namespace oopz {

enum class WavSampleFormat {
    Pcm16,
    Pcm24,
    Float32
};

class WavWriter : public IAudioFileWriter {
public:
    explicit WavWriter(WavSampleFormat fmt = WavSampleFormat::Pcm16);
    ~WavWriter() override;

    bool Open(const std::filesystem::path& path, uint32_t sampleRate, uint16_t channels) override;
    bool WriteFrames(const float* interleavedSamples, uint32_t frameCount) override;
    bool WriteSilence(uint64_t frameCount) override;
    bool Close() override;
    uint64_t TotalFramesWritten() const override { return totalFrames_; }

private:
    WavSampleFormat format_;
    std::ofstream file_;
    uint32_t sampleRate_ = 48000;
    uint16_t channels_ = 1;
    uint16_t bytesPerSample_ = 2;
    uint64_t totalFrames_ = 0;
    uint64_t dataBytes_ = 0;
    bool open_ = false;
    std::vector<uint8_t> scratch_;
};

} // namespace oopz
