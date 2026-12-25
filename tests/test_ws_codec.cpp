#include "server/WsCodec.h"

#include <cmath>
#include <iostream>
#include <vector>

#define ASSERT_TRUE(cond) \
    do { if (!(cond)) { std::cerr << "FAIL at line " << __LINE__ << ": " #cond "\n"; return 1; } } while (0)

int main() {
    using namespace oopz;

    // 1. RFC 6455 official test vector for Sec-WebSocket-Accept
    const std::string accept = WsCodec::ComputeAcceptKey("dGhlIHNhbXBsZSBub25jZQ==");
    ASSERT_TRUE(accept == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    // 2. Client masked frame round-trip (short & medium >126 bytes)
    const std::string msg1 = "hello-oopz";
    auto wire1 = WsCodec::EncodeClientFrame(WsOpcode::Text,
        reinterpret_cast<const uint8_t*>(msg1.data()), msg1.size());
    WsFrame out1;
    int consumed = WsCodec::TryDecodeFrame(wire1.data(), wire1.size(), out1, true);
    ASSERT_TRUE(consumed == static_cast<int>(wire1.size()));
    ASSERT_TRUE(out1.opcode == WsOpcode::Text);
    ASSERT_TRUE(std::string(out1.payload.begin(), out1.payload.end()) == msg1);

    // Server frame (unmasked) with >126 bytes
    std::string msg2(512, 'Z');
    auto wire2 = WsCodec::EncodeServerText(msg2);
    WsFrame out2;
    consumed = WsCodec::TryDecodeFrame(wire2.data(), wire2.size(), out2, false);
    ASSERT_TRUE(consumed == static_cast<int>(wire2.size()));
    ASSERT_TRUE(std::string(out2.payload.begin(), out2.payload.end()) == msg2);
    // Requiring mask on unmasked server frame must fail
    ASSERT_TRUE(WsCodec::TryDecodeFrame(wire2.data(), wire2.size(), out2, true) == -1);

    // 3. OOC1 binary audio packet round-trip
    std::vector<float> pcm(480);
    for (int i = 0; i < 480; ++i) pcm[i] = std::sin(i * 0.05f) * 0.5f;
    auto pkt = WsCodec::BuildOoc1Packet(3, 1, 48000, pcm.data(), 480, 123456789ull);
    Ooc1AudioFrame parsed;
    ASSERT_TRUE(WsCodec::ParseOoc1Packet(pkt.data(), pkt.size(), parsed));
    ASSERT_TRUE(parsed.trackSlot == 3);
    ASSERT_TRUE(parsed.channels == 1);
    ASSERT_TRUE(parsed.sampleRate == 48000);
    ASSERT_TRUE(parsed.frameCount == 480);
    ASSERT_TRUE(parsed.clientTimestampMs == 123456789ull);
    ASSERT_TRUE(parsed.samples.size() == 480);
    ASSERT_TRUE(std::fabs(parsed.samples[10] - pcm[10]) < 1e-6f);

    // Bad magic rejected
    pkt[0] = 'X';
    ASSERT_TRUE(!WsCodec::ParseOoc1Packet(pkt.data(), pkt.size(), parsed));

    std::cout << "test_ws_codec PASSED\n";
    return 0;
}
