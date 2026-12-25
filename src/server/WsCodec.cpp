#include "server/WsCodec.h"

#include <windows.h>
#include <bcrypt.h>

#include <cstring>
#include <random>

namespace oopz {

namespace {

bool ComputeSha1(const uint8_t* data, size_t len, uint8_t outHash[20]) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    bool ok = false;

    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA1_ALGORITHM, nullptr, 0) == 0) {
        if (BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0) == 0) {
            if (BCryptHashData(hHash, const_cast<PUCHAR>(data), static_cast<ULONG>(len), 0) == 0 &&
                BCryptFinishHash(hHash, outHash, 20, 0) == 0) {
                ok = true;
            }
            BCryptDestroyHash(hHash);
        }
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }
    return ok;
}

} // namespace

std::string WsCodec::Base64Encode(const uint8_t* data, size_t len) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t n = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < len) n |= static_cast<uint32_t>(data[i + 1]) << 8;
        if (i + 2 < len) n |= static_cast<uint32_t>(data[i + 2]);

        out.push_back(kTable[(n >> 18) & 0x3F]);
        out.push_back(kTable[(n >> 12) & 0x3F]);
        out.push_back(i + 1 < len ? kTable[(n >> 6) & 0x3F] : '=');
        out.push_back(i + 2 < len ? kTable[n & 0x3F] : '=');
    }
    return out;
}

std::string WsCodec::ComputeAcceptKey(const std::string& clientKey) {
    const std::string combined = clientKey + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    uint8_t digest[20]{};
    if (!ComputeSha1(reinterpret_cast<const uint8_t*>(combined.data()), combined.size(), digest)) {
        return {};
    }
    return Base64Encode(digest, 20);
}

std::string WsCodec::GenerateClientKey() {
    uint8_t rnd[16]{};
    std::random_device rd;
    for (int i = 0; i < 16; ++i) {
        rnd[i] = static_cast<uint8_t>(rd() & 0xFF);
    }
    return Base64Encode(rnd, 16);
}

std::vector<uint8_t> WsCodec::EncodeServerFrame(WsOpcode opcode, const uint8_t* data, size_t len) {
    std::vector<uint8_t> frame;
    frame.reserve(len + 10);
    frame.push_back(static_cast<uint8_t>(0x80u | static_cast<uint8_t>(opcode)));

    if (len < 126) {
        frame.push_back(static_cast<uint8_t>(len));
    } else if (len <= 0xFFFF) {
        frame.push_back(126);
        frame.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
        frame.push_back(static_cast<uint8_t>(len & 0xFF));
    } else {
        frame.push_back(127);
        for (int shift = 56; shift >= 0; shift -= 8) {
            frame.push_back(static_cast<uint8_t>((static_cast<uint64_t>(len) >> shift) & 0xFF));
        }
    }

    if (len > 0 && data) {
        frame.insert(frame.end(), data, data + len);
    }
    return frame;
}

std::vector<uint8_t> WsCodec::EncodeServerText(const std::string& text) {
    return EncodeServerFrame(WsOpcode::Text,
        reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

std::vector<uint8_t> WsCodec::EncodeClientFrame(WsOpcode opcode, const uint8_t* data, size_t len) {
    std::vector<uint8_t> frame;
    frame.reserve(len + 14);
    frame.push_back(static_cast<uint8_t>(0x80u | static_cast<uint8_t>(opcode)));

    if (len < 126) {
        frame.push_back(static_cast<uint8_t>(0x80u | len));
    } else if (len <= 0xFFFF) {
        frame.push_back(0x80u | 126u);
        frame.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
        frame.push_back(static_cast<uint8_t>(len & 0xFF));
    } else {
        frame.push_back(0x80u | 127u);
        for (int shift = 56; shift >= 0; shift -= 8) {
            frame.push_back(static_cast<uint8_t>((static_cast<uint64_t>(len) >> shift) & 0xFF));
        }
    }

    uint8_t mask[4]{};
    std::random_device rd;
    for (int i = 0; i < 4; ++i) mask[i] = static_cast<uint8_t>(rd() & 0xFF);
    frame.insert(frame.end(), mask, mask + 4);

    for (size_t i = 0; i < len; ++i) {
        frame.push_back(static_cast<uint8_t>(data[i] ^ mask[i & 3]));
    }
    return frame;
}

int WsCodec::TryDecodeFrame(const uint8_t* buf, size_t len, WsFrame& outFrame, bool requireMasked) {
    if (len < 2) return 0;

    const uint8_t b0 = buf[0];
    const uint8_t b1 = buf[1];
    const bool fin = (b0 & 0x80u) != 0;
    const uint8_t opcode = b0 & 0x0Fu;
    const bool masked = (b1 & 0x80u) != 0;
    uint64_t payloadLen = b1 & 0x7Fu;

    if (requireMasked && !masked) return -1;

    size_t offset = 2;
    if (payloadLen == 126) {
        if (len < offset + 2) return 0;
        payloadLen = (static_cast<uint64_t>(buf[offset]) << 8) | buf[offset + 1];
        offset += 2;
    } else if (payloadLen == 127) {
        if (len < offset + 8) return 0;
        payloadLen = 0;
        for (int i = 0; i < 8; ++i) {
            payloadLen = (payloadLen << 8) | buf[offset + i];
        }
        offset += 8;
    }

    // Protect against absurd allocations (max 8 MB per frame)
    if (payloadLen > 8ull * 1024ull * 1024ull) return -1;

    uint8_t mask[4]{};
    if (masked) {
        if (len < offset + 4) return 0;
        std::memcpy(mask, buf + offset, 4);
        offset += 4;
    }

    if (len < offset + payloadLen) return 0;

    outFrame.fin = fin;
    outFrame.opcode = static_cast<WsOpcode>(opcode);
    outFrame.payload.resize(static_cast<size_t>(payloadLen));
    if (payloadLen > 0) {
        if (masked) {
            for (size_t i = 0; i < payloadLen; ++i) {
                outFrame.payload[i] = static_cast<uint8_t>(buf[offset + i] ^ mask[i & 3]);
            }
        } else {
            std::memcpy(outFrame.payload.data(), buf + offset, static_cast<size_t>(payloadLen));
        }
    }

    return static_cast<int>(offset + payloadLen);
}

bool WsCodec::ParseOoc1Packet(const uint8_t* data, size_t len, Ooc1AudioFrame& out) {
    if (!data || len < sizeof(Ooc1Header)) return false;

    Ooc1Header hdr{};
    std::memcpy(&hdr, data, sizeof(Ooc1Header));
    if (hdr.magic != kOoc1Magic) return false;
    if (hdr.channels < 1 || hdr.channels > 2) return false;
    if (hdr.sampleRate < 8000 || hdr.sampleRate > 192000) return false;
    if (hdr.frameCount == 0 || hdr.frameCount > 48000) return false;

    const size_t expectedSamples = static_cast<size_t>(hdr.frameCount) * hdr.channels;
    const size_t expectedBytes = sizeof(Ooc1Header) + expectedSamples * sizeof(float);
    if (len < expectedBytes) return false;

    out.trackSlot = hdr.trackSlot;
    out.channels = hdr.channels;
    out.sampleRate = hdr.sampleRate;
    out.frameCount = hdr.frameCount;
    out.clientTimestampMs = hdr.clientTimestampMs;
    out.samples.resize(expectedSamples);
    std::memcpy(out.samples.data(), data + sizeof(Ooc1Header), expectedSamples * sizeof(float));
    return true;
}

std::vector<uint8_t> WsCodec::BuildOoc1Packet(uint16_t slot, uint16_t channels, uint32_t sampleRate,
                                              const float* samples, uint32_t frameCount,
                                              uint64_t timestampMs) {
    Ooc1Header hdr{};
    hdr.magic = kOoc1Magic;
    hdr.trackSlot = slot;
    hdr.channels = channels;
    hdr.sampleRate = sampleRate;
    hdr.frameCount = frameCount;
    hdr.clientTimestampMs = timestampMs;

    const size_t sampleBytes = static_cast<size_t>(frameCount) * channels * sizeof(float);
    std::vector<uint8_t> out(sizeof(Ooc1Header) + sampleBytes);
    std::memcpy(out.data(), &hdr, sizeof(Ooc1Header));
    if (sampleBytes > 0 && samples) {
        std::memcpy(out.data() + sizeof(Ooc1Header), samples, sampleBytes);
    }
    return out;
}

} // namespace oopz
