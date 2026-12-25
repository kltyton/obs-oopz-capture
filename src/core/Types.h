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
constexpr uint16_t kDefaultServerPort = 47821;
constexpr uint16_t kDefaultDesktopWsPort = 10274;

// Special synthetic track IDs
constexpr const char* kTrackIdFullMix = "__full_mix__";
constexpr const char* kTrackIdOverlap = "__overlap__";
constexpr const char* kTrackIdUnassigned = "__unassigned__";

enum class CaptureMode : int {
    AutoWebFirst = 0, // Prefer Web Bridge when active, fallback to Desktop WASAPI+WS
    WebOnly = 1,
    DesktopOnly = 2,
    Hybrid = 3 // Web audio + Desktop avatar/state enrichment
};

enum class OverlapPolicy : int {
    DedicatedOverlapTrack = 0, // Route multi-speaker frames to _overlap track
    DuplicateToSpeakers = 1,   // Copy frame to every active speaker's track
    PrimarySpeakerOnly = 2     // Keep earliest active speaker on their track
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

struct OverlayConfig {
    bool enabled = true;
    std::string layout = "horizontal"; // horizontal | vertical | grid
    int avatarSize = 56;
    int borderRadius = 50; // percent
    int fontSize = 15;
    bool showNames = true;
    bool showMutedIcon = true;
    bool onlyShowTalking = false;
    bool hideMuted = false;
    bool bounceOnTalk = true;
    std::string accentColor = "#38bdf8";
    double inactiveOpacity = 0.55;
    int gap = 14;
};

struct SlotBinding {
    int slotIndex = 1; // 1..16
    std::string memberId;
    std::string memberName;
    bool remembered = false;
};

struct PluginConfig {
    CaptureMode captureMode = CaptureMode::AutoWebFirst;
    uint16_t serverPort = kDefaultServerPort;

    // Web bridge settings
    bool webMuteOriginalPage = false;

    // Desktop client settings
    std::string desktopWsHost = "127.0.0.1";
    uint16_t desktopWsPort = kDefaultDesktopWsPort;
    std::string desktopProcessName = "Oopz.exe";
    uint32_t desktopTargetPid = 0; // 0 = auto detect by process name
    OverlapPolicy overlapPolicy = OverlapPolicy::DedicatedOverlapTrack;
    int desktopTailHoldMs = 350;
    int desktopLookaheadMs = 50;
    std::string selfMemberName; // Excluded from desktop remote speaker routing
    std::string selfMemberId;

    // Slot management
    int visibleSlotCount = 4;
    std::vector<SlotBinding> slotBindings; // Saved remembered bindings

    // Recording & Export settings
    bool syncWithObsRecording = true;
    bool recordPerMemberFiles = true;
    bool recordFullMixFile = true;
    bool recordUnassignedFile = true;
    AudioFileFormat audioFormat = AudioFileFormat::Wav16;
    int outputChannels = 1; // 1 = mono (recommended for voice), 2 = stereo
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

    // Per-member persistent gain (dB) and mute overrides
    std::map<std::string, float> memberGainDb;
    std::map<std::string, bool> memberMuted;

    OverlayConfig overlay;
};

struct MemberInfo {
    std::string id; // UID (web) or normalized name/raw_id (desktop)
    std::string name;
    std::string avatarUrl;       // HTTPS URL or /api/avatar?path=...
    std::string localAvatarPath; // Desktop cached file path
    SourceKind sourceKind = SourceKind::Unknown;
    bool talking = false;
    bool muted = false;
    bool isSelf = false;
    bool active = true;
    int assignedSlot = 0; // 1..16, 0 = unassigned/overflow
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
    bool webBridgeConnected = false;
    bool webInVoice = false;
    std::string webChannelName;
    int webTrackCount = 0;

    bool desktopWsConnected = false;
    bool desktopInVoice = false;
    bool desktopWasapiActive = false;
    uint32_t desktopCapturedPid = 0;
    std::string desktopLastError;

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

inline uint64_t NowEpochMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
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
    if (out.empty()) {
        return "unnamed";
    }
    if (out.size() > 64) {
        out.resize(64);
    }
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
