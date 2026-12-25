#include "export/WavWriter.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace oopz {

namespace {

void WriteU16LE(std::ostream& os, uint16_t v) {
    uint8_t b[2] = {static_cast<uint8_t>(v & 0xFF), static_cast<uint8_t>((v >> 8) & 0xFF)};
    os.write(reinterpret_cast<const char*>(b), 2);
}

void WriteU32LE(std::ostream& os, uint32_t v) {
    uint8_t b[4] = {
        static_cast<uint8_t>(v & 0xFF),
        static_cast<uint8_t>((v >> 8) & 0xFF),
        static_cast<uint8_t>((v >> 16) & 0xFF),
        static_cast<uint8_t>((v >> 24) & 0xFF),
    };
    os.write(reinterpret_cast<const char*>(b), 4);
}

} // namespace

WavWriter::WavWriter(WavSampleFormat fmt) : format_(fmt) {
    switch (fmt) {
        case WavSampleFormat::Pcm16: bytesPerSample_ = 2; break;
        case WavSampleFormat::Pcm24: bytesPerSample_ = 3; break;
        case WavSampleFormat::Float32: bytesPerSample_ = 4; break;
    }
}

WavWriter::~WavWriter() {
    Close();
}

bool WavWriter::Open(const std::filesystem::path& path, uint32_t sampleRate, uint16_t channels) {
    Close();
    if (channels < 1 || channels > 2 || sampleRate == 0) return false;

    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    file_.open(path, std::ios::binary | std::ios::trunc);
    if (!file_) return false;

    sampleRate_ = sampleRate;
    channels_ = channels;
    totalFrames_ = 0;
    dataBytes_ = 0;

    const uint16_t audioFormat = (format_ == WavSampleFormat::Float32) ? 3 : 1;
    const uint16_t bitsPerSample = static_cast<uint16_t>(bytesPerSample_ * 8);
    const uint16_t blockAlign = static_cast<uint16_t>(channels_ * bytesPerSample_);
    const uint32_t byteRate = sampleRate_ * blockAlign;

    // 44-byte canonical RIFF WAVE header
    file_.write("RIFF", 4);
    WriteU32LE(file_, 36); // patched on Close
    file_.write("WAVE", 4);

    file_.write("fmt ", 4);
    WriteU32LE(file_, 16);
    WriteU16LE(file_, audioFormat);
    WriteU16LE(file_, channels_);
    WriteU32LE(file_, sampleRate_);
    WriteU32LE(file_, byteRate);
    WriteU16LE(file_, blockAlign);
    WriteU16LE(file_, bitsPerSample);

    file_.write("data", 4);
    WriteU32LE(file_, 0); // patched on Close

    open_ = file_.good();
    return open_;
}

bool WavWriter::WriteFrames(const float* interleavedSamples, uint32_t frameCount) {
    if (!open_ || !interleavedSamples || frameCount == 0) return open_;

    const size_t totalSamples = static_cast<size_t>(frameCount) * channels_;
    const size_t outBytes = totalSamples * bytesPerSample_;
    scratch_.resize(outBytes);

    if (format_ == WavSampleFormat::Pcm16) {
        for (size_t i = 0; i < totalSamples; ++i) {
            float clamped = std::clamp(interleavedSamples[i], -1.0f, 1.0f);
            int32_t s = static_cast<int32_t>(std::lrintf(clamped * 32767.0f));
            s = std::clamp(s, -32768, 32767);
            scratch_[i * 2] = static_cast<uint8_t>(s & 0xFF);
            scratch_[i * 2 + 1] = static_cast<uint8_t>((s >> 8) & 0xFF);
        }
    } else if (format_ == WavSampleFormat::Pcm24) {
        for (size_t i = 0; i < totalSamples; ++i) {
            float clamped = std::clamp(interleavedSamples[i], -1.0f, 1.0f);
            int32_t s = static_cast<int32_t>(std::llround(static_cast<double>(clamped) * 8388607.0));
            s = std::clamp(s, -8388608, 8388607);
            scratch_[i * 3] = static_cast<uint8_t>(s & 0xFF);
            scratch_[i * 3 + 1] = static_cast<uint8_t>((s >> 8) & 0xFF);
            scratch_[i * 3 + 2] = static_cast<uint8_t>((s >> 16) & 0xFF);
        }
    } else {
        std::memcpy(scratch_.data(), interleavedSamples, outBytes);
    }

    file_.write(reinterpret_cast<const char*>(scratch_.data()), static_cast<std::streamsize>(outBytes));
    if (!file_) return false;
    totalFrames_ += frameCount;
    dataBytes_ += outBytes;
    return true;
}

bool WavWriter::WriteSilence(uint64_t frameCount) {
    if (!open_ || frameCount == 0) return open_;
    const size_t chunkFrames = 4096;
    const size_t chunkBytes = chunkFrames * channels_ * bytesPerSample_;
    scratch_.assign(chunkBytes, 0);

    uint64_t remaining = frameCount;
    while (remaining > 0) {
        const size_t n = static_cast<size_t>(std::min<uint64_t>(remaining, chunkFrames));
        const size_t bytes = n * channels_ * bytesPerSample_;
        file_.write(reinterpret_cast<const char*>(scratch_.data()), static_cast<std::streamsize>(bytes));
        if (!file_) return false;
        remaining -= n;
        totalFrames_ += n;
        dataBytes_ += bytes;
    }
    return true;
}

bool WavWriter::Close() {
    if (!open_) return true;
    open_ = false;

    const uint32_t clampedData = (dataBytes_ > 0xFFFFF000ull)
                                     ? 0xFFFFF000u
                                     : static_cast<uint32_t>(dataBytes_);
    const uint32_t riffSize = 36u + clampedData;

    file_.seekp(4, std::ios::beg);
    WriteU32LE(file_, riffSize);
    file_.seekp(40, std::ios::beg);
    WriteU32LE(file_, clampedData);
    file_.flush();
    bool ok = file_.good();
    file_.close();
    return ok;
}

} // namespace oopz
