#pragma once

#include "core/Types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace oopz {

enum class WsOpcode : uint8_t {
    Continuation = 0x0,
    Text = 0x1,
    Binary = 0x2,
    Close = 0x8,
    Ping = 0x9,
    Pong = 0xA
};

struct WsFrame {
    bool fin = true;
    WsOpcode opcode = WsOpcode::Text;
    std::vector<uint8_t> payload;
};

struct Ooc1AudioFrame {
    uint16_t trackSlot = 0;
    uint16_t channels = 1;
    uint32_t sampleRate = kDefaultSampleRate;
    uint32_t frameCount = 0;
    uint64_t clientTimestampMs = 0;
    std::vector<float> samples; // interleaved, size = frameCount * channels
};

class WsCodec {
public:
    static std::string Base64Encode(const uint8_t* data, size_t len);
    static std::string ComputeAcceptKey(const std::string& clientKey);
    static std::string GenerateClientKey();

    static std::vector<uint8_t> EncodeServerFrame(WsOpcode opcode, const uint8_t* data, size_t len);
    static std::vector<uint8_t> EncodeServerText(const std::string& text);
    static std::vector<uint8_t> EncodeClientFrame(WsOpcode opcode, const uint8_t* data, size_t len);

    // Parses one frame from buffer. Returns >0 bytes consumed, 0 if incomplete, -1 on protocol error.
    static int TryDecodeFrame(const uint8_t* buf, size_t len, WsFrame& outFrame, bool requireMasked);

    // Parses an OOC1 binary PCM audio packet.
    static bool ParseOoc1Packet(const uint8_t* data, size_t len, Ooc1AudioFrame& out);
    static std::vector<uint8_t> BuildOoc1Packet(uint16_t slot, uint16_t channels, uint32_t sampleRate,
                                                const float* samples, uint32_t frameCount,
                                                uint64_t timestampMs = 0);
};

} // namespace oopz
