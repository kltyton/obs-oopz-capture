#pragma once

#include "export/AudioFileWriter.h"

#include <fstream>
#include <vector>

namespace oopz {

// Zero-dependency standards-compliant RFC 9639 / Xiph FLAC lossless encoder.
// Supports 16-bit & 24-bit PCM, 1 or 2 channels, 48kHz, CONSTANT silence
// compression, FIXED predictors + Rice entropy coding, CRC-8/CRC-16, and
// exact STREAMINFO MD5 verification.
class FlacWriter : public IAudioFileWriter {
public:
    explicit FlacWriter(uint16_t bitsPerSample = 16);
    ~FlacWriter() override;

    bool Open(const std::filesystem::path& path, uint32_t sampleRate, uint16_t channels) override;
    bool WriteFrames(const float* interleavedSamples, uint32_t frameCount) override;
    bool WriteSilence(uint64_t frameCount) override;
    bool Close() override;
    uint64_t TotalFramesWritten() const override { return totalFrames_; }

private:
    bool FlushBlock(const int32_t* const* chData, uint32_t blockSize);
    void UpdateMd5(const int32_t* const* chData, uint32_t blockSize);
    void DestroyMd5();

    uint16_t bitsPerSample_ = 16;
    uint32_t sampleRate_ = 48000;
    uint16_t channels_ = 1;
    uint32_t blockSize_ = 4096;

    std::ofstream file_;
    bool open_ = false;
    uint64_t totalFrames_ = 0;
    uint64_t frameNumber_ = 0;
    uint32_t minFrameSize_ = 0xFFFFFF;
    uint32_t maxFrameSize_ = 0;
    uint32_t minBlockSize_ = 0xFFFF;
    uint32_t maxBlockSize_ = 0;

    std::vector<int32_t> pending_[2];
    std::vector<uint8_t> md5Scratch_;

    void* md5Alg_ = nullptr;
    void* md5Hash_ = nullptr;
};

} // namespace oopz
