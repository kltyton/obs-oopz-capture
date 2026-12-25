#include "export/FlacWriter.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace oopz {

namespace {

class BitWriter {
public:
    std::vector<uint8_t> bytes;

    void WriteBits(uint64_t val, int bits) {
        while (bits > 0) {
            int space = 8 - bitPos_;
            int take = std::min(bits, space);
            uint8_t chunk = static_cast<uint8_t>((val >> (bits - take)) & ((1ull << take) - 1ull));
            curByte_ = static_cast<uint8_t>((curByte_ << take) | chunk);
            bitPos_ += take;
            bits -= take;
            if (bitPos_ == 8) {
                bytes.push_back(curByte_);
                curByte_ = 0;
                bitPos_ = 0;
            }
        }
    }

    void WriteSignedBits(int64_t val, int bits) {
        uint64_t mask = (bits == 64) ? ~0ull : ((1ull << bits) - 1ull);
        WriteBits(static_cast<uint64_t>(val) & mask, bits);
    }

    void WriteUnary(uint32_t zeros) {
        while (zeros >= 32) {
            WriteBits(0, 32);
            zeros -= 32;
        }
        if (zeros > 0) WriteBits(0, static_cast<int>(zeros));
        WriteBits(1, 1);
    }

    void AlignZero() {
        if (bitPos_ > 0) {
            curByte_ <<= (8 - bitPos_);
            bytes.push_back(curByte_);
            curByte_ = 0;
            bitPos_ = 0;
        }
    }

    void WriteUtf8Number(uint64_t v) {
        if (v < 0x80) {
            WriteBits(v, 8);
        } else if (v < 0x800) {
            WriteBits(0xC0 | (v >> 6), 8);
            WriteBits(0x80 | (v & 0x3F), 8);
        } else if (v < 0x10000) {
            WriteBits(0xE0 | (v >> 12), 8);
            WriteBits(0x80 | ((v >> 6) & 0x3F), 8);
            WriteBits(0x80 | (v & 0x3F), 8);
        } else if (v < 0x200000) {
            WriteBits(0xF0 | (v >> 18), 8);
            WriteBits(0x80 | ((v >> 12) & 0x3F), 8);
            WriteBits(0x80 | ((v >> 6) & 0x3F), 8);
            WriteBits(0x80 | (v & 0x3F), 8);
        } else if (v < 0x4000000) {
            WriteBits(0xF8 | (v >> 24), 8);
            WriteBits(0x80 | ((v >> 18) & 0x3F), 8);
            WriteBits(0x80 | ((v >> 12) & 0x3F), 8);
            WriteBits(0x80 | ((v >> 6) & 0x3F), 8);
            WriteBits(0x80 | (v & 0x3F), 8);
        } else {
            WriteBits(0xFC | (v >> 30), 8);
            WriteBits(0x80 | ((v >> 24) & 0x3F), 8);
            WriteBits(0x80 | ((v >> 18) & 0x3F), 8);
            WriteBits(0x80 | ((v >> 12) & 0x3F), 8);
            WriteBits(0x80 | ((v >> 6) & 0x3F), 8);
            WriteBits(0x80 | (v & 0x3F), 8);
        }
    }

private:
    uint8_t curByte_ = 0;
    int bitPos_ = 0;
};

uint8_t Crc8Flac(const uint8_t* data, size_t len) {
    uint8_t crc = 0;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 0x80) ? static_cast<uint8_t>((crc << 1) ^ 0x07) : static_cast<uint8_t>(crc << 1);
        }
    }
    return crc;
}

uint16_t Crc16Flac(const uint8_t* data, size_t len) {
    uint16_t crc = 0;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8;
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x8005) : static_cast<uint16_t>(crc << 1);
        }
    }
    return crc;
}

inline uint32_t ZigZag(int32_t v) {
    return (v >= 0) ? (static_cast<uint32_t>(v) << 1)
                    : ((static_cast<uint32_t>(-(v + 1)) << 1) | 1u);
}

void EncodeSubframe(BitWriter& bw, const int32_t* samples, uint32_t n, int bps) {
    // 1. Check CONSTANT subframe (ideal for silence -> ~4 bytes for entire 4096-sample block!)
    bool isConst = true;
    const int32_t first = samples[0];
    for (uint32_t i = 1; i < n; ++i) {
        if (samples[i] != first) {
            isConst = false;
            break;
        }
    }
    if (isConst) {
        bw.WriteBits(0, 1); // padding 0
        bw.WriteBits(0, 6); // SUBFRAME_CONSTANT (000000)
        bw.WriteBits(0, 1); // no wasted bits
        bw.WriteSignedBits(first, bps);
        return;
    }

    // 2. Try FIXED order 1 or 2 with Rice coding (single partition, order=0) and compare against VERBATIM
    int bestOrder = -1;
    int bestRiceParam = 0;
    uint64_t bestBits = static_cast<uint64_t>(n) * static_cast<uint64_t>(bps); // VERBATIM cost

    std::vector<int32_t> residuals(n);
    std::vector<int32_t> bestResiduals;

    for (int order = 1; order <= 2; ++order) {
        if (n <= static_cast<uint32_t>(order)) continue;
        uint64_t sumAbs = 0;
        for (uint32_t i = static_cast<uint32_t>(order); i < n; ++i) {
            int64_t pred = (order == 1)
                               ? static_cast<int64_t>(samples[i - 1])
                               : (2ll * samples[i - 1] - samples[i - 2]);
            int64_t res = static_cast<int64_t>(samples[i]) - pred;
            if (res < -0x7FFFFFF0ll || res > 0x7FFFFFF0ll) {
                sumAbs = UINT64_MAX;
                break;
            }
            residuals[i] = static_cast<int32_t>(res);
            sumAbs += (res >= 0) ? static_cast<uint64_t>(res) : static_cast<uint64_t>(-res);
        }
        if (sumAbs == UINT64_MAX) continue;

        const uint32_t count = n - static_cast<uint32_t>(order);
        const double mean = static_cast<double>(sumAbs) / static_cast<double>(count);
        int k = 0;
        while (k < 14 && (static_cast<double>(1u << k) < mean)) ++k;

        // Evaluate exact bit cost for k-1, k, k+1 using RICE (4-bit param, k <= 14)
        for (int candK = std::max(0, k - 1); candK <= std::min(14, k + 1); ++candK) {
            uint64_t bits = static_cast<uint64_t>(order) * bps + 2 + 4 + 4;
            bool overflow = false;
            for (uint32_t i = static_cast<uint32_t>(order); i < n; ++i) {
                uint32_t u = ZigZag(residuals[i]);
                uint32_t q = u >> candK;
                if (q > 1024) {
                    overflow = true;
                    break;
                }
                bits += static_cast<uint64_t>(q) + 1u + static_cast<uint64_t>(candK);
            }
            if (!overflow && bits < bestBits) {
                bestBits = bits;
                bestOrder = order;
                bestRiceParam = candK;
                bestResiduals = residuals;
            }
        }
    }

    if (bestOrder > 0) {
        // SUBFRAME_FIXED: 001xxx where xxx = order (1..4)
        bw.WriteBits(0, 1);
        bw.WriteBits(static_cast<uint64_t>(8 + bestOrder), 6);
        bw.WriteBits(0, 1); // no wasted bits
        for (int i = 0; i < bestOrder; ++i) {
            bw.WriteSignedBits(samples[i], bps);
        }
        bw.WriteBits(0, 2); // Coding method 00: partitioned Rice (4-bit param)
        bw.WriteBits(0, 4); // Partition order 0 (1 partition)
        bw.WriteBits(static_cast<uint64_t>(bestRiceParam), 4);
        const uint32_t mask = (bestRiceParam == 0) ? 0u : ((1u << bestRiceParam) - 1u);
        for (uint32_t i = static_cast<uint32_t>(bestOrder); i < n; ++i) {
            const uint32_t u = ZigZag(bestResiduals[i]);
            bw.WriteUnary(u >> bestRiceParam);
            if (bestRiceParam > 0) {
                bw.WriteBits(u & mask, bestRiceParam);
            }
        }
        return;
    }

    // 3. Fallback: SUBFRAME_VERBATIM (000001) — guaranteed lossless for any pathological signal
    bw.WriteBits(0, 1);
    bw.WriteBits(1, 6);
    bw.WriteBits(0, 1);
    for (uint32_t i = 0; i < n; ++i) {
        bw.WriteSignedBits(samples[i], bps);
    }
}

} // namespace

FlacWriter::FlacWriter(uint16_t bitsPerSample)
    : bitsPerSample_(bitsPerSample == 24 ? 24 : 16) {}

FlacWriter::~FlacWriter() {
    Close();
}

void FlacWriter::DestroyMd5() {
    if (md5Hash_) {
        BCryptDestroyHash(static_cast<BCRYPT_HASH_HANDLE>(md5Hash_));
        md5Hash_ = nullptr;
    }
    if (md5Alg_) {
        BCryptCloseAlgorithmProvider(static_cast<BCRYPT_ALG_HANDLE>(md5Alg_), 0);
        md5Alg_ = nullptr;
    }
}

bool FlacWriter::Open(const std::filesystem::path& path, uint32_t sampleRate, uint16_t channels) {
    Close();
    if (channels < 1 || channels > 2 || sampleRate != 48000) return false;

    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    file_.open(path, std::ios::binary | std::ios::trunc);
    if (!file_) return false;

    sampleRate_ = sampleRate;
    channels_ = channels;
    blockSize_ = 4096;
    totalFrames_ = 0;
    frameNumber_ = 0;
    minFrameSize_ = 0xFFFFFF;
    maxFrameSize_ = 0;
    minBlockSize_ = 0xFFFF;
    maxBlockSize_ = 0;
    pending_[0].clear();
    pending_[1].clear();

    // Init streaming MD5 via Windows BCrypt
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_MD5_ALGORITHM, nullptr, 0) == 0) {
        if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
            md5Alg_ = alg;
            md5Hash_ = hash;
        } else {
            BCryptCloseAlgorithmProvider(alg, 0);
        }
    }

    // Write "fLaC" + 4-byte metadata block header (last=1, type=0 STREAMINFO, len=34) + 34-byte placeholder
    uint8_t header[42]{};
    header[0] = 'f';
    header[1] = 'L';
    header[2] = 'a';
    header[3] = 'C';
    header[4] = 0x80; // Last metadata block, type 0 (STREAMINFO)
    header[5] = 0x00;
    header[6] = 0x00;
    header[7] = 34;
    file_.write(reinterpret_cast<const char*>(header), sizeof(header));

    open_ = file_.good();
    return open_;
}

void FlacWriter::UpdateMd5(const int32_t* const* chData, uint32_t blockSize) {
    if (!md5Hash_) return;
    const size_t bpsBytes = bitsPerSample_ / 8;
    const size_t totalBytes = static_cast<size_t>(blockSize) * channels_ * bpsBytes;
    md5Scratch_.resize(totalBytes);

    size_t pos = 0;
    for (uint32_t i = 0; i < blockSize; ++i) {
        for (uint16_t c = 0; c < channels_; ++c) {
            const int32_t s = chData[c][i];
            md5Scratch_[pos++] = static_cast<uint8_t>(s & 0xFF);
            md5Scratch_[pos++] = static_cast<uint8_t>((s >> 8) & 0xFF);
            if (bpsBytes == 3) {
                md5Scratch_[pos++] = static_cast<uint8_t>((s >> 16) & 0xFF);
            }
        }
    }

    BCryptHashData(static_cast<BCRYPT_HASH_HANDLE>(md5Hash_),
                   md5Scratch_.data(), static_cast<ULONG>(totalBytes), 0);
}

bool FlacWriter::FlushBlock(const int32_t* const* chData, uint32_t blockSize) {
    if (!open_ || blockSize == 0) return open_;

    UpdateMd5(chData, blockSize);

    BitWriter bw;
    bw.bytes.reserve(blockSize * channels_ + 64);

    // Frame header:
    // Sync code (14 bits = 0x3FFE), reserved (1 bit = 0), blocking strategy (1 bit = 0 fixed)
    bw.WriteBits(0x3FFE, 14);
    bw.WriteBits(0, 1);
    bw.WriteBits(0, 1); // Fixed-blocksize stream (frame number coded)

    // Block size code (4 bits): 0110 = 8-bit (bs-1) at end, 0111 = 16-bit (bs-1), 1100 = 4096
    uint8_t bsCode = 0x07; // 16-bit (blockSize - 1)
    if (blockSize == 4096) bsCode = 0x0C;
    bw.WriteBits(bsCode, 4);

    // Sample rate code (4 bits): 1010 = 48kHz
    bw.WriteBits(0x0A, 4);

    // Channel assignment (4 bits): 0000 = 1ch mono, 0001 = 2ch left/right independent
    bw.WriteBits(channels_ == 1 ? 0x00 : 0x01, 4);

    // Sample size (3 bits): 100 = 16-bit, 110 = 24-bit; reserved 1 bit = 0
    bw.WriteBits(bitsPerSample_ == 16 ? 0x04 : 0x06, 3);
    bw.WriteBits(0, 1);

    // Frame number (UTF-8 coded)
    bw.WriteUtf8Number(frameNumber_);

    // Custom block size if not 4096
    if (bsCode == 0x07) {
        bw.WriteBits(blockSize - 1, 16);
    }

    // Frame header CRC-8
    const uint8_t crc8 = Crc8Flac(bw.bytes.data(), bw.bytes.size());
    bw.WriteBits(crc8, 8);

    // Subframes
    for (uint16_t c = 0; c < channels_; ++c) {
        EncodeSubframe(bw, chData[c], blockSize, bitsPerSample_);
    }

    bw.AlignZero();

    // Frame footer CRC-16
    const uint16_t crc16 = Crc16Flac(bw.bytes.data(), bw.bytes.size());
    bw.WriteBits(crc16, 16);

    file_.write(reinterpret_cast<const char*>(bw.bytes.data()),
                static_cast<std::streamsize>(bw.bytes.size()));
    if (!file_) return false;

    const uint32_t frameSz = static_cast<uint32_t>(bw.bytes.size());
    if (frameSz < minFrameSize_) minFrameSize_ = frameSz;
    if (frameSz > maxFrameSize_) maxFrameSize_ = frameSz;
    if (blockSize < minBlockSize_) minBlockSize_ = blockSize;
    if (blockSize > maxBlockSize_) maxBlockSize_ = blockSize;

    ++frameNumber_;
    totalFrames_ += blockSize;
    return true;
}

bool FlacWriter::WriteFrames(const float* interleavedSamples, uint32_t frameCount) {
    if (!open_ || !interleavedSamples || frameCount == 0) return open_;

    const double scale = (bitsPerSample_ == 16) ? 32767.0 : 8388607.0;
    const int32_t minV = (bitsPerSample_ == 16) ? -32768 : -8388608;
    const int32_t maxV = (bitsPerSample_ == 16) ? 32767 : 8388607;

    for (uint32_t i = 0; i < frameCount; ++i) {
        for (uint16_t c = 0; c < channels_; ++c) {
            float f = std::clamp(interleavedSamples[i * channels_ + c], -1.0f, 1.0f);
            int32_t s = static_cast<int32_t>(std::llround(static_cast<double>(f) * scale));
            pending_[c].push_back(std::clamp(s, minV, maxV));
        }
        if (pending_[0].size() >= blockSize_) {
            const int32_t* ptrs[2] = {pending_[0].data(), channels_ == 2 ? pending_[1].data() : nullptr};
            if (!FlushBlock(ptrs, blockSize_)) return false;
            pending_[0].clear();
            pending_[1].clear();
        }
    }
    return true;
}

bool FlacWriter::WriteSilence(uint64_t frameCount) {
    if (!open_ || frameCount == 0) return open_;

    // Fill any partial pending buffer first
    if (!pending_[0].empty()) {
        const uint32_t need = blockSize_ - static_cast<uint32_t>(pending_[0].size());
        const uint32_t fill = static_cast<uint32_t>(std::min<uint64_t>(need, frameCount));
        for (uint16_t c = 0; c < channels_; ++c) {
            pending_[c].insert(pending_[c].end(), fill, 0);
        }
        frameCount -= fill;
        if (pending_[0].size() >= blockSize_) {
            const int32_t* ptrs[2] = {pending_[0].data(), channels_ == 2 ? pending_[1].data() : nullptr};
            if (!FlushBlock(ptrs, blockSize_)) return false;
            pending_[0].clear();
            pending_[1].clear();
        }
    }

    // Fast path: full blocks of zeros compress as 4-byte CONSTANT subframes!
    if (frameCount >= blockSize_) {
        static const std::vector<int32_t> zeros(4096, 0);
        const int32_t* ptrs[2] = {zeros.data(), zeros.data()};
        while (frameCount >= blockSize_) {
            if (!FlushBlock(ptrs, blockSize_)) return false;
            frameCount -= blockSize_;
        }
    }

    if (frameCount > 0) {
        for (uint16_t c = 0; c < channels_; ++c) {
            pending_[c].insert(pending_[c].end(), static_cast<size_t>(frameCount), 0);
        }
    }
    return true;
}

bool FlacWriter::Close() {
    if (!open_) return true;

    if (!pending_[0].empty()) {
        const int32_t* ptrs[2] = {pending_[0].data(), channels_ == 2 ? pending_[1].data() : nullptr};
        FlushBlock(ptrs, static_cast<uint32_t>(pending_[0].size()));
        pending_[0].clear();
        pending_[1].clear();
    }

    uint8_t md5[16]{};
    if (md5Hash_) {
        BCryptFinishHash(static_cast<BCRYPT_HASH_HANDLE>(md5Hash_), md5, 16, 0);
    }
    DestroyMd5();

    if (minBlockSize_ == 0xFFFF) minBlockSize_ = blockSize_;
    if (maxBlockSize_ == 0) maxBlockSize_ = blockSize_;
    if (minFrameSize_ == 0xFFFFFF) minFrameSize_ = 0;

    // Build 34-byte STREAMINFO payload
    BitWriter si;
    si.WriteBits(blockSize_, 16); // min block size (fixed stream uses nominal blockSize)
    si.WriteBits(blockSize_, 16); // max block size
    si.WriteBits(minFrameSize_ & 0xFFFFFFu, 24);
    si.WriteBits(maxFrameSize_ & 0xFFFFFFu, 24);
    si.WriteBits(sampleRate_, 20);
    si.WriteBits(channels_ - 1, 3);
    si.WriteBits(bitsPerSample_ - 1, 5);
    si.WriteBits(totalFrames_ & 0xFFFFFFFFFull, 36);
    for (int i = 0; i < 16; ++i) {
        si.WriteBits(md5[i], 8);
    }

    file_.seekp(8, std::ios::beg);
    file_.write(reinterpret_cast<const char*>(si.bytes.data()), 34);
    file_.flush();
    bool ok = file_.good();
    file_.close();
    open_ = false;
    return ok;
}

} // namespace oopz
