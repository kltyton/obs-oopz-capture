#pragma once

#include <cstdint>
#include <filesystem>

namespace oopz {

class IAudioFileWriter {
public:
    virtual ~IAudioFileWriter() = default;
    virtual bool Open(const std::filesystem::path& path, uint32_t sampleRate, uint16_t channels) = 0;
    // Input is always interleaved stereo or mono matching `channels` float32 in [-1.0, 1.0].
    virtual bool WriteFrames(const float* interleavedSamples, uint32_t frameCount) = 0;
    virtual bool WriteSilence(uint64_t frameCount) = 0;
    virtual bool Close() = 0;
    virtual uint64_t TotalFramesWritten() const = 0;
};

} // namespace oopz
