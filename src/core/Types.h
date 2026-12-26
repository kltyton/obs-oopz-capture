#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace oopz {

constexpr uint32_t kDefaultSampleRate = 48000;
constexpr uint32_t kDefaultChannels = 2;
constexpr uint32_t kFrameBlockSamples = 480; // 10ms @ 48kHz
constexpr int kMaxSlots = 16;
constexpr uint16_t kDefaultDesktopWsPort = 10274;

// Special synthetic track IDs
constexpr const char* kTrackIdSelf = "__self__";
constexpr const char* kTrackIdFullMix = "__full_mix__";
constexpr const char* kTrackIdOverlap = "__overlap__";
constexpr const char* kTrackIdUnassigned = "__unassigned__";

enum class CaptureMode : int {
    AutoWebFirst = 0,        // 自动切换：开了网页版用网页版，否则用桌面端
    WebOnly = 1,             // 默认推荐：内置 OOPZ 网页版（多人同时说话独立分轨）
    DesktopOnly = 2,         // 仅桌面端（单人轮流说话分轨）
    Hybrid = 3,              // 混合增强
    CompanionWebDesktop = 4  // 方案 2：桌面端主号正常通话 + 后台静默录轨小号独立分轨
};

enum class OverlapPolicy : int {
    DedicatedOverlapTrack = 0, // 多人同时说话分流到叠麦轨
    DuplicateToSpeakers = 1,   // 同时复制给每个发言人
    PrimarySpeakerOnly = 2     // 保留最早开口的主发言人
};

enum class AudioFileFormat : int {
    Wav16 = 0,
    Wav24 = 1,
    WavFloat32 = 2,
    Flac16 = 3,
    Flac24 = 4
};

enum class SourceKind : int {
    Unknown = 0,
    WebBridge = 1,
    DesktopClient = 2,
    Mock = 3
};

enum class MixSourceMode : int {
    AllMembers = 0,
    UnassignedOverflow = 1,
    OverlapAndUnassigned = 2
};

struct ProcessInfoItem {
    uint32_t pid = 0;
    std::string name;
};

struct SlotBinding {
    int slotIndex = 1; // 1..16
    std::string memberId;
    std::string memberName;
    bool remembered = false;
};

struct PluginConfig {
    int configSchemaVersion = 3;
    CaptureMode captureMode = CaptureMode::WebOnly;
    bool firstRunTracksCreated = false;
    bool autoAssignTrack1Master = false;

    // Web & Companion app settings
    bool autoLaunchWebOnStart = true;
    bool companionStartMinimized = false;
    bool webMuteOriginalPage = false;

    // Desktop client settings
    std::string desktopWsHost = "127.0.0.1";
    uint16_t desktopWsPort = kDefaultDesktopWsPort;
    std::string desktopProcessName = "oopz.exe";
    uint32_t desktopTargetPid = 0; // 0 = auto detect by process name
    bool autoEnableDesktopOverlay = true;
    bool autoHideDesktopOverlay = false;
    OverlapPolicy overlapPolicy = OverlapPolicy::DuplicateToSpeakers;
    int desktopTailHoldMs = 350;
    int desktopLookaheadMs = 50;
    std::string selfMemberName;
    std::string selfMemberId;

    // Optional Cloud Account / Token API settings (Advanced; secrets encrypted via Windows DPAPI on disk)
    bool cloudApiEnabled = false;
    std::string cloudBaseUrl = "https://gateway.oopz.cn";
    std::string cloudPhone;
    std::string cloudPassword;
    std::string cloudPersonUid;
    std::string cloudDeviceId;
    std::string cloudJwtToken;
    std::string cloudPrivateKeyPem;

    // Slot bindings
    std::vector<SlotBinding> slotBindings;

    // Recording & Export settings
    bool syncWithObsRecording = true;
    bool recordPerMemberFiles = true;
    bool recordFullMixFile = true;
    bool recordUnassignedFile = true;
    AudioFileFormat audioFormat = AudioFileFormat::Wav16;
    int outputChannels = 1; // 1 = mono, 2 = stereo
    bool followObsOutputDir = true;
    std::string customOutputDir;

    // Marker & Chapter exports
    bool exportSrt = true;
    bool exportAudacityLabels = true;
    bool exportJsonTimeline = true;
    bool writeObsChapters = true;
    int chapterMinIntervalSec = 5;
    int markerMergeGapMs = 300;
    int markerMinDurationMs = 120;

    // Per-member gain (dB) and mute
    std::map<std::string, float> memberGainDb;
    std::map<std::string, bool> memberMuted;
};

struct MemberInfo {
    std::string id;
    std::string name;
    std::string avatarUrl;
    std::string localAvatarPath;
    std::vector<std::string> aliases;
    SourceKind sourceKind = SourceKind::Unknown;
    bool talking = false;
    bool muted = false;
    bool isSelf = false;
    bool active = true;
    int assignedSlot = 0; // 1..16, 0 = overflow
    float rmsLevel = 0.0f;
    float peakLevel = 0.0f;
    float gainDb = 0.0f;
    bool userMuted = false;
    uint64_t lastSeenNs = 0;
    uint64_t lastAudioNs = 0;
};

struct SpeakingSegment {
    uint64_t startMs = 0;
    uint64_t endMs = 0;
    std::string memberId;
    std::string memberName;
    bool isOverlap = false;
    std::vector<std::string> overlapMembers;
    SourceKind sourceKind = SourceKind::Unknown;
};

struct RecordingStatus {
    bool active = false;
    bool paused = false;
    bool triggeredByObs = false;
    uint64_t elapsedMs = 0;
    std::string sessionDir;
    int trackFileCount = 0;
    int markerCount = 0;
};

struct SystemStatus {
    bool webAppLaunched = false;
    bool webBridgeConnected = false;
    bool webInVoice = false;
    std::string webChannelName;
    int webTrackCount = 0;
    uint64_t webAudioPackets = 0;
    std::string webLastError;

    bool desktopWsConnected = false;
    bool desktopInVoice = false;
    bool desktopLocalInVoiceRoom = false;
    bool desktopOverlayAutoEnabledPendingRestart = false;
    uint64_t desktopWsMessages = 0;
    bool desktopWasapiActive = false;
    uint32_t desktopCapturedPid = 0;
    uint64_t desktopWasapiFrames = 0;
    float desktopWasapiPeak = 0.0f;
    std::string desktopLastError;

    bool cloudApiConnected = false;
    bool cloudApiInVoice = false;
    std::string cloudApiChannelName;
    std::string cloudApiStatusText;
    std::string cloudApiLastError;

    std::string selfDetectedName;
    bool webSelfAudioActive = false;
    bool mockActive = false;
    SourceKind effectiveSource = SourceKind::Unknown;
    RecordingStatus recording;
};

// Binary frame header for Web Bridge -> Plugin ("OOC1", 24 bytes)
#pragma pack(push, 1)
struct Ooc1Header {
    uint32_t magic;            // 'O','O','C','1' -> 0x31434F4F
    uint16_t trackSlot;        // 1..65535
    uint16_t channels;         // 1 or 2
    uint32_t sampleRate;       // e.g., 48000
    uint32_t frameCount;       // frames per channel
    uint64_t clientTimestampMs;
};
#pragma pack(pop)
static_assert(sizeof(Ooc1Header) == 24, "Ooc1Header must be 24 bytes");
constexpr uint32_t kOoc1Magic = 0x31434F4Fu;

inline uint64_t NowSteadyNs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
}

inline std::string SanitizeFileName(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (c < 0x20 || c == '<' || c == '>' || c == ':' || c == '"' ||
            c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) {
        out.pop_back();
    }
    if (out.empty()) return "unnamed";
    if (out.size() > 64) out.resize(64);
    return out;
}

inline std::filesystem::path Utf8ToPath(const std::string& utf8) {
    if (utf8.empty()) return {};
    return std::filesystem::path(std::u8string(
        reinterpret_cast<const char8_t*>(utf8.data()),
        reinterpret_cast<const char8_t*>(utf8.data() + utf8.size())));
}

inline std::string PathToUtf8(const std::filesystem::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

inline std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    return Utf8ToPath(utf8).wstring();
}

inline std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    return PathToUtf8(std::filesystem::path(wide));
}

} // namespace oopz
