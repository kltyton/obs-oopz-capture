#include "capture/WebAppLauncher.h"
#include "server/WsCodec.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <sstream>

namespace oopz {

namespace {

const char* kEmbeddedOopzBridgeJsTemplate = R"JS(
(function () {
    'use strict';
    try { if (window.top !== window.self) return; } catch (_) { return; }
    if (window.__obsOopzManagedBridge === '__BRIDGE_PORT__') return;
    window.__obsOopzManagedBridge = '__BRIDGE_PORT__';

    const WS_URL = 'ws://127.0.0.1:__BRIDGE_PORT__/ws/web-bridge';
    const NativeWebSocket = window.WebSocket;
    const nativeFetch = typeof window.fetch === 'function' ? window.fetch.bind(window) : null;
    const NativeXHR = window.XMLHttpRequest;
    const NativeAudioContext = window.AudioContext || window.webkitAudioContext;
    const NativeRTCPeerConnection = window.RTCPeerConnection || window.webkitRTCPeerConnection;

    let ws = null;
    let muteOriginalPage = false;
    let reconnectTimer = null;
    let selfUid = '';
    let selfName = '';
    let selfAvatar = '';
    let selfTrackRec = null;
    let currentChannelId = '';
    let currentChannelName = '';

    const userDirectory = new Map();
    const trackIdToUid = new Map();
    const capturedTracks = new Map();
    let nextSlot = 1;

    function isLikelyUid(v) {
        if (typeof v !== 'string') return false;
        const s = v.trim();
        return s.length >= 6 && s.length <= 64 && /^[a-zA-Z0-9_-]+$/.test(s);
    }

    function upsertUser(uid, name, avatar) {
        if (!isLikelyUid(uid)) return;
        const prev = userDirectory.get(uid) || { uid, name: '', avatar: '' };
        if (typeof name === 'string' && name.trim().length > 0 && name.trim().length <= 64) {
            prev.name = name.trim();
        }
        if (typeof avatar === 'string' && /^https?:\/\//i.test(avatar.trim())) {
            prev.avatar = avatar.trim();
        }
        userDirectory.set(uid, prev);
    }

    function walkJsonForUsers(node, depth) {
        if (!node || typeof node !== 'object' || depth > 6) return;
        if (Array.isArray(node)) {
            for (let i = 0; i < Math.min(node.length, 250); i++) walkJsonForUsers(node[i], depth + 1);
            return;
        }
        const uid = node.uid || node.person || node.userId || node.user_id;
        const name = node.name || node.nickname || node.nickName || node.displayName || node.personName;
        const avatar = node.avatar || node.avatarUrl || node.headImg || node.icon;
        if (typeof uid === 'string' && isLikelyUid(uid) && (name || avatar)) {
            upsertUser(uid, name, avatar);
        }
        const keys = Object.keys(node);
        for (let i = 0; i < Math.min(keys.length, 200); i++) {
            const val = node[keys[i]];
            if (val && typeof val === 'object') walkJsonForUsers(val, depth + 1);
        }
    }

    function ingestJsonText(url, text) {
        if (typeof text !== 'string' || text.length < 2 || text.length > 1024 * 1024) return;
        const t = text.trim();
        if (t[0] !== '{' && t[0] !== '[') return;
        try {
            const parsed = JSON.parse(t);
            walkJsonForUsers(parsed, 0);
            const u = String(url || '').toLowerCase();
            if (u.includes('persondetail') && parsed.data && isLikelyUid(parsed.data.uid)) {
                selfUid = String(parsed.data.uid);
                if (parsed.data.name || parsed.data.nickname) selfName = String(parsed.data.name || parsed.data.nickname);
                const av = parsed.data.avatar || parsed.data.avatarUrl || parsed.data.headImg || parsed.data.icon;
                if (typeof av === 'string' && /^https?:\/\//i.test(av.trim())) selfAvatar = av.trim();
            }
            if (u.includes('channel/enter') && parsed.data) {
                const ch = parsed.data.channelId || parsed.data.channel;
                if (ch) currentChannelId = String(ch);
                if (parsed.data.channelName || parsed.data.name) currentChannelName = String(parsed.data.channelName || parsed.data.name);
            }
        } catch (_) {}
    }

    let sharedAudioCtx = null;
    let workletReadyPromise = null;
    const WORKLET_CODE = `
class ObsOopzPcmProcessor extends AudioWorkletProcessor {
    constructor() {
        super();
        this._buf = new Float32Array(480);
        this._pos = 0;
        this._stopped = false;
        this.port.onmessage = (e) => { if (e.data === 'stop') this._stopped = true; };
    }
    process(inputs) {
        if (this._stopped) return false;
        const input = inputs[0];
        if (!input || input.length === 0) return true;
        const ch0 = input[0];
        const ch1 = input.length > 1 ? input[1] : null;
        if (!ch0 || ch0.length === 0) return true;
        for (let i = 0; i < ch0.length; i++) {
            this._buf[this._pos++] = ch1 ? 0.5 * (ch0[i] + ch1[i]) : ch0[i];
            if (this._pos >= this._buf.length) {
                const copy = this._buf.slice();
                this.port.postMessage(copy.buffer, [copy.buffer]);
                this._pos = 0;
            }
        }
        return true;
    }
}
registerProcessor('obs-oopz-pcm-processor', ObsOopzPcmProcessor);
`;

    function ensureAudioContext() {
        if (!NativeAudioContext) return null;
        if (!sharedAudioCtx || sharedAudioCtx.state === 'closed') {
            try { sharedAudioCtx = new NativeAudioContext({ sampleRate: 48000 }); }
            catch (_) { sharedAudioCtx = new NativeAudioContext(); }
            workletReadyPromise = null;
        }
        if (sharedAudioCtx.state === 'suspended') sharedAudioCtx.resume().catch(() => {});
        return sharedAudioCtx;
    }

    function ensureWorkletLoaded(ctx) {
        if (!ctx || !ctx.audioWorklet || typeof Blob === 'undefined') return Promise.resolve(false);
        if (!workletReadyPromise) {
            const blob = new Blob([WORKLET_CODE], { type: 'application/javascript' });
            const url = URL.createObjectURL(blob);
            workletReadyPromise = ctx.audioWorklet.addModule(url)
                .then(() => { URL.revokeObjectURL(url); return true; })
                .catch(() => { URL.revokeObjectURL(url); return false; });
        }
        return workletReadyPromise;
    }

    function sendOoc1Frame(slot, sampleRate, float32Samples) {
        if (!ws || ws.readyState !== NativeWebSocket.OPEN || float32Samples.length === 0) return;
        const buf = new ArrayBuffer(24 + float32Samples.length * 4);
        const view = new DataView(buf);
        view.setUint32(0, 0x31434F4F, true);
        view.setUint16(4, slot, true);
        view.setUint16(6, 1, true);
        view.setUint32(8, sampleRate, true);
        view.setUint32(12, float32Samples.length, true);
        view.setBigUint64(16, BigInt(Math.floor(performance.now())), true);
        new Float32Array(buf, 24).set(float32Samples);
        try { ws.send(buf); } catch (_) {}
    }

    function detachTrack(trackId) {
        const rec = capturedTracks.get(trackId);
        if (!rec) return;
        capturedTracks.delete(trackId);
        try { if (rec.workletNode) rec.workletNode.port.postMessage('stop'); } catch (_) {}
        try { if (rec.workletNode) rec.workletNode.disconnect(); } catch (_) {}
        try { if (rec.scriptNode) rec.scriptNode.disconnect(); } catch (_) {}
        try { if (rec.zeroGain) rec.zeroGain.disconnect(); } catch (_) {}
        try { if (rec.sourceNode) rec.sourceNode.disconnect(); } catch (_) {}
        pushStateNow();
    }

    function updateVad(rec, samples) {
        let sum = 0;
        for (let i = 0; i < samples.length; i++) sum += samples[i] * samples[i];
        rec.talking = Math.sqrt(sum / samples.length) > 0.008;
    }

    async function attachSelfAudioTrack(track) {
        if (!track || track.kind !== 'audio' || track.readyState === 'ended') return;
        if (selfTrackRec && selfTrackRec.trackId === track.id) return;
        if (selfTrackRec) {
            try { if (selfTrackRec.workletNode) selfTrackRec.workletNode.port.postMessage('stop'); } catch (_) {}
            try { if (selfTrackRec.workletNode) selfTrackRec.workletNode.disconnect(); } catch (_) {}
            try { if (selfTrackRec.scriptNode) selfTrackRec.scriptNode.disconnect(); } catch (_) {}
            try { if (selfTrackRec.zeroGain) selfTrackRec.zeroGain.disconnect(); } catch (_) {}
            try { if (selfTrackRec.sourceNode) selfTrackRec.sourceNode.disconnect(); } catch (_) {}
            selfTrackRec = null;
        }
        const rec = {
            slot: 0,
            trackId: track.id,
            track,
            sampleRate: 48000,
            talking: false,
            sourceNode: null,
            workletNode: null,
            scriptNode: null,
            zeroGain: null,
        };
        selfTrackRec = rec;
        track.addEventListener('ended', () => {
            if (selfTrackRec === rec) {
                try { if (rec.workletNode) rec.workletNode.port.postMessage('stop'); } catch (_) {}
                try { if (rec.workletNode) rec.workletNode.disconnect(); } catch (_) {}
                try { if (rec.scriptNode) rec.scriptNode.disconnect(); } catch (_) {}
                try { if (rec.zeroGain) rec.zeroGain.disconnect(); } catch (_) {}
                try { if (rec.sourceNode) rec.sourceNode.disconnect(); } catch (_) {}
                selfTrackRec = null;
                pushStateNow();
            }
        }, { once: true });

        const ctx = ensureAudioContext();
        if (!ctx) return;
        rec.sampleRate = ctx.sampleRate || 48000;
        try {
            const sourceNode = ctx.createMediaStreamSource(new MediaStream([track]));
            const zeroGain = ctx.createGain();
            zeroGain.gain.value = 0.0;
            rec.sourceNode = sourceNode;
            rec.zeroGain = zeroGain;
            const ok = await ensureWorkletLoaded(ctx);
            if (selfTrackRec !== rec) return;
            if (ok && typeof AudioWorkletNode !== 'undefined') {
                const node = new AudioWorkletNode(ctx, 'obs-oopz-pcm-processor', {
                    numberOfInputs: 1, numberOfOutputs: 1, outputChannelCount: [1],
                });
                node.port.onmessage = (ev) => {
                    if (!(ev.data instanceof ArrayBuffer)) return;
                    const samples = new Float32Array(ev.data);
                    updateVad(rec, samples);
                    sendOoc1Frame(0, rec.sampleRate, samples);
                };
                sourceNode.connect(node);
                node.connect(zeroGain);
                zeroGain.connect(ctx.destination);
                rec.workletNode = node;
            } else if (typeof ctx.createScriptProcessor === 'function') {
                const sp = ctx.createScriptProcessor(512, 1, 1);
                sp.onaudioprocess = (ev) => {
                    const samples = new Float32Array(ev.inputBuffer.getChannelData(0));
                    updateVad(rec, samples);
                    sendOoc1Frame(0, rec.sampleRate, samples);
                };
                sourceNode.connect(sp);
                sp.connect(zeroGain);
                zeroGain.connect(ctx.destination);
                rec.scriptNode = sp;
            }
            pushStateNow();
        } catch (_) {
            if (selfTrackRec === rec) selfTrackRec = null;
        }
    }

    async function attachRemoteAudioTrack(track, hintUid, streamId) {
        if (!track || track.kind !== 'audio' || track.readyState === 'ended') return;
        if (selfTrackRec && selfTrackRec.trackId === track.id) return;
        if (capturedTracks.has(track.id)) {
            if (hintUid && isLikelyUid(hintUid)) {
                capturedTracks.get(track.id).uid = hintUid;
                trackIdToUid.set(track.id, hintUid);
            }
            return;
        }
        const slot = nextSlot++;
        const rec = {
            slot,
            trackId: track.id,
            uid: hintUid || trackIdToUid.get(track.id) || (streamId ? trackIdToUid.get(streamId) : '') || '',
            track,
            sampleRate: 48000,
            talking: false,
            sourceNode: null,
            workletNode: null,
            scriptNode: null,
            zeroGain: null,
        };
        capturedTracks.set(track.id, rec);
        track.addEventListener('ended', () => detachTrack(track.id), { once: true });

        const ctx = ensureAudioContext();
        if (!ctx) return;
        rec.sampleRate = ctx.sampleRate || 48000;

        try {
            const sourceNode = ctx.createMediaStreamSource(new MediaStream([track]));
            const zeroGain = ctx.createGain();
            zeroGain.gain.value = 0.0;
            rec.sourceNode = sourceNode;
            rec.zeroGain = zeroGain;

            const ok = await ensureWorkletLoaded(ctx);
            if (!capturedTracks.has(track.id)) return;

            if (ok && typeof AudioWorkletNode !== 'undefined') {
                const node = new AudioWorkletNode(ctx, 'obs-oopz-pcm-processor', {
                    numberOfInputs: 1, numberOfOutputs: 1, outputChannelCount: [1],
                });
                node.port.onmessage = (ev) => {
                    if (!(ev.data instanceof ArrayBuffer)) return;
                    const samples = new Float32Array(ev.data);
                    updateVad(rec, samples);
                    sendOoc1Frame(rec.slot, rec.sampleRate, samples);
                };
                sourceNode.connect(node);
                node.connect(zeroGain);
                zeroGain.connect(ctx.destination);
                rec.workletNode = node;
            } else if (typeof ctx.createScriptProcessor === 'function') {
                const sp = ctx.createScriptProcessor(512, 1, 1);
                sp.onaudioprocess = (ev) => {
                    const samples = new Float32Array(ev.inputBuffer.getChannelData(0));
                    updateVad(rec, samples);
                    sendOoc1Frame(rec.slot, rec.sampleRate, samples);
                };
                sourceNode.connect(sp);
                sp.connect(zeroGain);
                zeroGain.connect(ctx.destination);
                rec.scriptNode = sp;
            }
            pushStateNow();
        } catch (_) {
            detachTrack(track.id);
        }
    }

    function wrapTrtcLib(lib) {
        if (!lib || lib.__obsOopzWrapped) return lib;
        lib.__obsOopzWrapped = true;
        if (typeof lib.createClient === 'function') {
            const orig = lib.createClient.bind(lib);
            lib.createClient = function (...args) {
                const client = orig(...args);
                if (client && typeof client.on === 'function') {
                    const bind = (ev) => {
                        try {
                            const stream = ev && (ev.stream || ev);
                            const uid = (stream && typeof stream.getUserId === 'function' && stream.getUserId()) ||
                                (ev && (ev.userId || ev.uid)) || '';
                            const at = stream && typeof stream.getAudioTrack === 'function' ? stream.getAudioTrack() : null;
                            if (at && uid) {
                                trackIdToUid.set(at.id, String(uid));
                                attachRemoteAudioTrack(at, String(uid), '');
                            }
                        } catch (_) {}
                    };
                    client.on('stream-subscribed', bind);
                    client.on('stream-updated', bind);
                }
                return client;
            };
        }
        return lib;
    }

    try {
        if (window.TRTC) wrapTrtcLib(window.TRTC);
        else {
            let v = undefined;
            Object.defineProperty(window, 'TRTC', { configurable: true, get: () => v, set: (x) => { v = wrapTrtcLib(x); } });
        }
    } catch (_) {}

    if (NativeRTCPeerConnection) {
        const origAddTrack = NativeRTCPeerConnection.prototype.addTrack;
        if (typeof origAddTrack === 'function') {
            NativeRTCPeerConnection.prototype.addTrack = function (track, ...streams) {
                try {
                    if (track && track.kind === 'audio') attachSelfAudioTrack(track);
                } catch (_) {}
                return origAddTrack.call(this, track, ...streams);
            };
        }
        const WrappedPC = function (...args) {
            const pc = Reflect.construct(NativeRTCPeerConnection, args, new.target || NativeRTCPeerConnection);
            try {
                pc.addEventListener('track', (ev) => {
                    if (ev && ev.track && ev.track.kind === 'audio') {
                        const sid = (ev.streams && ev.streams[0] && ev.streams[0].id) || '';
                        let hintUid = '';
                        const m = sid.match(/([0-9a-fA-F]{16,40})/);
                        if (m) hintUid = m[1];
                        attachRemoteAudioTrack(ev.track, hintUid, sid);
                    }
                });
            } catch (_) {}
            return pc;
        };
        WrappedPC.prototype = NativeRTCPeerConnection.prototype;
        Object.setPrototypeOf(WrappedPC, NativeRTCPeerConnection);
        if (window.RTCPeerConnection) window.RTCPeerConnection = WrappedPC;
        if (window.webkitRTCPeerConnection) window.webkitRTCPeerConnection = WrappedPC;
    }

    if (navigator.mediaDevices && typeof navigator.mediaDevices.getUserMedia === 'function') {
        const origGum = navigator.mediaDevices.getUserMedia.bind(navigator.mediaDevices);
        navigator.mediaDevices.getUserMedia = function (constraints) {
            const p = origGum(constraints);
            p.then((stream) => {
                try {
                    if (stream && typeof stream.getAudioTracks === 'function') {
                        for (const t of stream.getAudioTracks()) {
                            if (t.readyState === 'live') attachSelfAudioTrack(t);
                        }
                    }
                } catch (_) {}
            }).catch(() => {});
            return p;
        };
    }

    if (NativeAudioContext && NativeAudioContext.prototype.createMediaStreamSource) {
        const orig = NativeAudioContext.prototype.createMediaStreamSource;
        NativeAudioContext.prototype.createMediaStreamSource = function (stream) {
            try {
                if (this !== sharedAudioCtx && stream && typeof stream.getAudioTracks === 'function') {
                    for (const t of stream.getAudioTracks()) {
                        if (t.readyState === 'live') attachRemoteAudioTrack(t, '', stream.id || '');
                    }
                }
            } catch (_) {}
            return orig.call(this, stream);
        };
    }

    if (nativeFetch) {
        window.fetch = function (input, init) {
            const url = typeof input === 'string' ? input : (input && input.url) || '';
            const p = nativeFetch(input, init);
            p.then((resp) => {
                try {
                    if (resp && resp.ok && url.includes('oopz')) {
                        resp.clone().text().then((txt) => ingestJsonText(url, txt)).catch(() => {});
                    }
                } catch (_) {}
            }).catch(() => {});
            return p;
        };
    }

    if (NativeXHR) {
        const origOpen = NativeXHR.prototype.open;
        const origSend = NativeXHR.prototype.send;
        NativeXHR.prototype.open = function (m, url, ...rest) {
            this.__oopzUrl = String(url || '');
            return origOpen.call(this, m, url, ...rest);
        };
        NativeXHR.prototype.send = function (...args) {
            this.addEventListener('load', () => {
                try {
                    if (this.__oopzUrl && this.__oopzUrl.includes('oopz') && typeof this.responseText === 'string') {
                        ingestJsonText(this.__oopzUrl, this.responseText);
                    }
                } catch (_) {}
            });
            return origSend.apply(this, args);
        };
    }

    function applyPageMute() {
        try {
            document.querySelectorAll('audio').forEach((el) => {
                if (el.dataset.obsOrigMuted === undefined) el.dataset.obsOrigMuted = String(el.muted);
                el.muted = muteOriginalPage ? true : (el.dataset.obsOrigMuted === 'true');
            });
        } catch (_) {}
    }

    function pushStateNow() {
        if (!ws || ws.readyState !== NativeWebSocket.OPEN) return;
        const tracks = [];
        for (const rec of capturedTracks.values()) {
            if (rec.track.readyState === 'ended') continue;
            const uid = rec.uid || trackIdToUid.get(rec.trackId) || ('slot_' + rec.slot);
            const info = userDirectory.get(uid);
            tracks.push({
                slot: rec.slot,
                uid,
                name: (info && info.name) || ('OOPZ 好友 ' + rec.slot),
                avatar: (info && info.avatar) || '',
                talking: rec.talking,
                muted: !!rec.track.muted,
                sampleRate: rec.sampleRate,
                channels: 1,
            });
        }
        const selfInfo = selfUid ? userDirectory.get(selfUid) : null;
        const resolvedSelfName = selfName || (selfInfo && selfInfo.name) || '';
        const resolvedSelfAvatar = selfAvatar || (selfInfo && selfInfo.avatar) || '';
        try {
            ws.send(JSON.stringify({
                type: 'state',
                inVoice: tracks.length > 0 || !!currentChannelId || !!selfTrackRec,
                channelId: currentChannelId,
                channelName: currentChannelName || document.title || 'OOPZ Web',
                selfUid,
                selfName: resolvedSelfName,
                selfAvatar: resolvedSelfAvatar,
                selfMuted: selfTrackRec ? (!selfTrackRec.track.enabled || !!selfTrackRec.track.muted) : false,
                tracks,
            }));
        } catch (_) {}
    }

    function connectBridge() {
        if (ws && (ws.readyState === NativeWebSocket.OPEN || ws.readyState === NativeWebSocket.CONNECTING)) return;
        try {
            ws = new NativeWebSocket(WS_URL);
            ws.binaryType = 'arraybuffer';
            ws.onopen = () => pushStateNow();
            ws.onmessage = (ev) => {
                if (typeof ev.data === 'string') {
                    try {
                        const msg = JSON.parse(ev.data);
                        if (msg.type === 'bridge_config') {
                            muteOriginalPage = !!msg.muteOriginalPage;
                            applyPageMute();
                        }
                    } catch (_) {}
                }
            };
            ws.onclose = () => {
                ws = null;
                if (!reconnectTimer) {
                    reconnectTimer = setTimeout(() => { reconnectTimer = null; connectBridge(); }, 1500);
                }
            };
            ws.onerror = () => {};
        } catch (_) {}
    }

    setInterval(() => {
        for (const [id, rec] of capturedTracks.entries()) {
            if (rec.track.readyState === 'ended') detachTrack(id);
        }
        if (muteOriginalPage) applyPageMute();
        pushStateNow();
    }, 500);

    connectBridge();
})();
)JS";

bool IsProcessRunning(uint32_t pid) {
    if (pid == 0) return false;
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!h) return false;
    DWORD r = WaitForSingleObject(h, 0);
    CloseHandle(h);
    return r == WAIT_TIMEOUT;
}

} // namespace

WebAppLauncher::WebAppLauncher(MemberAudioHub& hub, WebBridgeServer& bridgeServer)
    : hub_(hub), bridgeServer_(bridgeServer) {}

WebAppLauncher::~WebAppLauncher() {
    Stop();
}

std::wstring WebAppLauncher::FindInstalledChromiumBrowser() {
    std::vector<std::wstring> cands;
    auto addEnv = [&](const wchar_t* envName, const wchar_t* rel) {
        wchar_t buf[MAX_PATH]{};
        if (GetEnvironmentVariableW(envName, buf, MAX_PATH) > 0) {
            cands.push_back(std::wstring(buf) + rel);
        }
    };
    addEnv(L"ProgramFiles(x86)", L"\\Microsoft\\Edge\\Application\\msedge.exe");
    addEnv(L"ProgramFiles", L"\\Microsoft\\Edge\\Application\\msedge.exe");
    addEnv(L"ProgramFiles", L"\\Google\\Chrome\\Application\\chrome.exe");
    addEnv(L"ProgramFiles(x86)", L"\\Google\\Chrome\\Application\\chrome.exe");
    addEnv(L"LOCALAPPDATA", L"\\Google\\Chrome\\Application\\chrome.exe");

    for (const auto& p : cands) {
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return p;
        }
    }
    return {};
}

uint16_t WebAppLauncher::PickFreeLocalPort() {
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return 47835;

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    uint16_t port = 47835;
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
        int len = sizeof(addr);
        if (getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
            port = ntohs(addr.sin_port);
        }
    }
    closesocket(s);
    return port;
}

std::string WebAppLauncher::BuildEmbeddedCaptureScript(uint16_t bridgePort) const {
    std::string js = kEmbeddedOopzBridgeJsTemplate;
    const std::string token = "__BRIDGE_PORT__";
    const std::string portStr = std::to_string(bridgePort);
    size_t pos = 0;
    while ((pos = js.find(token, pos)) != std::string::npos) {
        js.replace(pos, token.size(), portStr);
        pos += portStr.size();
    }
    return js;
}

bool WebAppLauncher::Launch() {
    if (IsRunning()) return true;
    Stop();

    const std::wstring browserExe = FindInstalledChromiumBrowser();
    if (browserExe.empty()) {
        std::lock_guard<std::mutex> lock(errMutex_);
        lastError_ = "未找到系统安装的 Microsoft Edge 或 Chrome 浏览器";
        hub_.SetWebAppStatus(false, lastError_);
        return false;
    }

    const uint16_t cdpPort = PickFreeLocalPort();
    const char* appData = std::getenv("APPDATA");
    std::filesystem::path profileDir =
        (appData ? Utf8ToPath(appData) : std::filesystem::temp_directory_path()) /
        "obs-studio" / "plugin_config" / "obs-oopz-capture" / "oopz-web-profile";
    std::error_code ec;
    std::filesystem::create_directories(profileDir, ec);

    std::wstring cmd = L"\"" + browserExe + L"\""
        + L" --app=https://web.oopz.cn"
        + L" --user-data-dir=\"" + profileDir.wstring() + L"\""
        + L" --remote-debugging-port=" + std::to_wstring(cdpPort)
        + L" --no-first-run --no-default-browser-check --window-size=1180,760";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    if (!CreateProcessW(browserExe.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
                        0, nullptr, nullptr, &si, &pi)) {
        std::lock_guard<std::mutex> lock(errMutex_);
        lastError_ = "启动 OOPZ 网页版窗口失败";
        hub_.SetWebAppStatus(false, lastError_);
        return false;
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    browserPid_.store(pi.dwProcessId);
    running_.store(true);
    {
        std::lock_guard<std::mutex> lock(errMutex_);
        lastError_.clear();
    }
    hub_.SetWebAppStatus(true, "");

    monitorThread_ = std::thread(&WebAppLauncher::MonitorAndInjectLoop, this, cdpPort);
    return true;
}

void WebAppLauncher::Stop() {
    running_.store(false);
    if (monitorThread_.joinable()) {
        monitorThread_.join();
    }
    browserPid_.store(0);
    hub_.SetWebAppStatus(false, "");
}

bool WebAppLauncher::IsRunning() const {
    return running_.load() && IsProcessRunning(browserPid_.load());
}

std::string WebAppLauncher::GetLastError() const {
    std::lock_guard<std::mutex> lock(errMutex_);
    return lastError_;
}

bool WebAppLauncher::HttpGetLocal(uint16_t port, const std::string& path, std::string& outBody) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;

    DWORD tv = 1500;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);

    if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        closesocket(s);
        return false;
    }

    std::ostringstream req;
    req << "GET " << path << " HTTP/1.1\r\n"
        << "Host: 127.0.0.1:" << port << "\r\n"
        << "Connection: close\r\n\r\n";
    const std::string reqStr = req.str();
    send(s, reqStr.data(), static_cast<int>(reqStr.size()), 0);

    std::string raw;
    char buf[4096];
    int n = 0;
    while ((n = recv(s, buf, sizeof(buf), 0)) > 0) {
        raw.append(buf, n);
        if (raw.size() > 512 * 1024) break;
    }
    closesocket(s);

    size_t pos = raw.find("\r\n\r\n");
    if (pos == std::string::npos) return false;
    outBody = raw.substr(pos + 4);
    return true;
}

bool WebAppLauncher::InjectIntoTarget(const std::string& wsPath, uint16_t cdpPort, const std::string& jsCode) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;

    DWORD tv = 2000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(cdpPort);

    if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        closesocket(s);
        return false;
    }

    const std::string key = WsCodec::GenerateClientKey();
    std::ostringstream req;
    req << "GET " << wsPath << " HTTP/1.1\r\n"
        << "Host: 127.0.0.1:" << cdpPort << "\r\n"
        << "Upgrade: websocket\r\n"
        << "Connection: Upgrade\r\n"
        << "Sec-WebSocket-Key: " << key << "\r\n"
        << "Sec-WebSocket-Version: 13\r\n\r\n";
    const std::string reqStr = req.str();
    if (send(s, reqStr.data(), static_cast<int>(reqStr.size()), 0) <= 0) {
        closesocket(s);
        return false;
    }

    char hdrBuf[2048];
    int n = recv(s, hdrBuf, sizeof(hdrBuf), 0);
    if (n <= 0 || std::string(hdrBuf, n).find(" 101 ") == std::string::npos) {
        closesocket(s);
        return false;
    }

    auto sendCmd = [&](const nlohmann::json& cmdObj) -> bool {
        const std::string payload = cmdObj.dump();
        auto frame = WsCodec::EncodeClientFrame(
            WsOpcode::Text, reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
        return send(s, reinterpret_cast<const char*>(frame.data()), static_cast<int>(frame.size()), 0) > 0;
    };

    bool ok = true;
    ok = ok && sendCmd({{"id", 1}, {"method", "Page.enable"}});
    ok = ok && sendCmd({
        {"id", 2},
        {"method", "Page.addScriptToEvaluateOnNewDocument"},
        {"params", {{"source", jsCode}}},
    });
    ok = ok && sendCmd({
        {"id", 3},
        {"method", "Runtime.evaluate"},
        {"params", {{"expression", jsCode}}},
    });

    // Drain brief responses so Chromium processes the commands cleanly
    char drain[2048];
    recv(s, drain, sizeof(drain), 0);

    auto closeFrame = WsCodec::EncodeClientFrame(WsOpcode::Close, nullptr, 0);
    send(s, reinterpret_cast<const char*>(closeFrame.data()), static_cast<int>(closeFrame.size()), 0);
    closesocket(s);
    return ok;
}

void WebAppLauncher::MonitorAndInjectLoop(uint16_t cdpPort) {
    std::set<std::string> injectedTargets;
    int cdpFailStreak = 0;

    while (running_.load()) {
        std::string jsonBody;
        if (HttpGetLocal(cdpPort, "/json", jsonBody)) {
            cdpFailStreak = 0;
            try {
                auto arr = nlohmann::json::parse(jsonBody);
                if (arr.is_array()) {
                    const uint16_t bridgePort = bridgeServer_.BoundPort();
                    const std::string jsCode = BuildEmbeddedCaptureScript(bridgePort);

                    for (const auto& item : arr) {
                        if (!item.is_object()) continue;
                        if (item.value("type", "") != "page") continue;
                        const std::string url = item.value("url", "");
                        const std::string wsUrl = item.value("webSocketDebuggerUrl", "");
                        const std::string id = item.value("id", "");
                        if (wsUrl.empty() || id.empty()) continue;
                        if (url.find("oopz.cn") == std::string::npos) continue;

                        // Extract /devtools/page/... path from ws://127.0.0.1:port/devtools/page/...
                        size_t pathPos = wsUrl.find("/devtools/");
                        if (pathPos == std::string::npos) continue;
                        const std::string wsPath = wsUrl.substr(pathPos);

                        // Inject when new page appears or bridge is not yet connected
                        const bool needInject = (injectedTargets.count(id) == 0) ||
                                                !hub_.GetSystemStatus().webBridgeConnected;
                        if (needInject) {
                            if (InjectIntoTarget(wsPath, cdpPort, jsCode)) {
                                injectedTargets.insert(id);
                            }
                        }
                    }
                }
            } catch (...) {
            }
        } else {
            ++cdpFailStreak;
            if (cdpFailStreak > 10 && !IsProcessRunning(browserPid_.load())) {
                break;
            }
        }

        for (int i = 0; i < 10 && running_.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    running_.store(false);
    browserPid_.store(0);
    hub_.SetWebAppStatus(false, "");
}

} // namespace oopz
