// ==UserScript==
// @name         OBS-OOPZ-Capture Web Bridge
// @namespace    https://github.com/obs-oopz-capture
// @version      1.0.0
// @description  零侵入旁路捕获 OOPZ 网页版每位远端好友的独立 WebRTC/TRTC 音轨，实时低延迟推送至 OBS-OOPZ-Capture 插件实现 100% 纯净多人分轨录制。
// @author       obs-oopz-capture
// @match        https://web.oopz.cn/*
// @match        https://oopz.cn/*
// @run-at       document-start
// @grant        none
// @noframes
// ==/UserScript==

(function () {
    'use strict';

    try {
        if (window.top !== window.self) return;
    } catch (_) {
        return;
    }

    if (window.__obsOopzCaptureBridgeInstalled) return;
    window.__obsOopzCaptureBridgeInstalled = '1.0.0';

    const DEFAULT_PORT = Number('__OBS_OOPZ_PORT__') || 47821;
    const PORT_STORAGE_KEY = 'obs_oopz_capture_port';
    function getServerPort() {
        try {
            const saved = Number(localStorage.getItem(PORT_STORAGE_KEY));
            if (saved >= 1024 && saved <= 65535) return saved;
        } catch (_) {}
        return DEFAULT_PORT;
    }

    const NativeWebSocket = window.WebSocket;
    const nativeFetch = typeof window.fetch === 'function' ? window.fetch.bind(window) : null;
    const NativeXHR = window.XMLHttpRequest;
    const NativeAudioContext = window.AudioContext || window.webkitAudioContext;
    const NativeRTCPeerConnection = window.RTCPeerConnection || window.webkitRTCPeerConnection;

    // -----------------------------------------------------------------------
    // 1. State & Member Directory
    // -----------------------------------------------------------------------
    let ws = null;
    let wsConnected = false;
    let muteOriginalPage = false;
    let reconnectTimer = null;
    let stateTimer = null;

    let selfUid = '';
    let selfName = '';
    let currentChannelId = '';
    let currentChannelName = '';

    const userDirectory = new Map();       // uid -> { uid, name, avatar }
    const trackIdToUid = new Map();        // mediaStreamTrack.id / stream.id -> uid
    const trtcClients = new Set();
    const capturedTracks = new Map();      // track.id -> record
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
            for (let i = 0; i < Math.min(node.length, 250); i++) {
                walkJsonForUsers(node[i], depth + 1);
            }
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
            if (val && typeof val === 'object') {
                walkJsonForUsers(val, depth + 1);
            }
        }
    }

    function ingestApiObject(url, parsed) {
        if (!parsed || typeof parsed !== 'object') return;
        const u = String(url || '').toLowerCase();
        try {
            walkJsonForUsers(parsed, 0);
            if (u.includes('persondetail') && parsed.data && isLikelyUid(parsed.data.uid)) {
                selfUid = String(parsed.data.uid);
                if (parsed.data.name || parsed.data.nickname) {
                    selfName = String(parsed.data.name || parsed.data.nickname);
                }
            }
            if (u.includes('channel/enter') && parsed.data) {
                const ch = parsed.data.channelId || parsed.data.channel;
                if (ch) currentChannelId = String(ch);
                if (parsed.data.channelName || parsed.data.name) {
                    currentChannelName = String(parsed.data.channelName || parsed.data.name);
                }
            }
        } catch (_) {}
    }

    function ingestJsonText(url, text) {
        if (typeof text !== 'string' || text.length < 2 || text.length > 1024 * 1024) return;
        const t = text.trim();
        if (t[0] !== '{' && t[0] !== '[') return;
        try {
            ingestApiObject(url, JSON.parse(t));
        } catch (_) {}
    }

    // -----------------------------------------------------------------------
    // 2. Shared AudioContext + Inline AudioWorklet PCM Extractor (OOC1)
    // -----------------------------------------------------------------------
    let sharedAudioCtx = null;
    let workletReadyPromise = null;

    const WORKLET_CODE = `
class ObsOopzPcmProcessor extends AudioWorkletProcessor {
    constructor() {
        super();
        this._buf = new Float32Array(480);
        this._pos = 0;
        this._stopped = false;
        this.port.onmessage = (e) => {
            if (e.data === 'stop') this._stopped = true;
        };
    }
    process(inputs) {
        if (this._stopped) return false;
        const input = inputs[0];
        if (!input || input.length === 0) return true;
        const ch0 = input[0];
        const ch1 = input.length > 1 ? input[1] : null;
        if (!ch0 || ch0.length === 0) return true;

        for (let i = 0; i < ch0.length; i++) {
            const s = ch1 ? 0.5 * (ch0[i] + ch1[i]) : ch0[i];
            this._buf[this._pos++] = s;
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
            try {
                sharedAudioCtx = new NativeAudioContext({ sampleRate: 48000 });
            } catch (_) {
                sharedAudioCtx = new NativeAudioContext();
            }
            workletReadyPromise = null;
        }
        if (sharedAudioCtx.state === 'suspended') {
            sharedAudioCtx.resume().catch(() => {});
        }
        return sharedAudioCtx;
    }

    function ensureWorkletLoaded(ctx) {
        if (!ctx || !ctx.audioWorklet || typeof Blob === 'undefined') {
            return Promise.resolve(false);
        }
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
        if (!ws || ws.readyState !== NativeWebSocket.OPEN) return;
        const frameCount = float32Samples.length;
        if (frameCount === 0) return;

        const buf = new ArrayBuffer(24 + frameCount * 4);
        const view = new DataView(buf);
        view.setUint32(0, 0x31434F4F, true); // "OOC1"
        view.setUint16(4, slot, true);
        view.setUint16(6, 1, true); // mono
        view.setUint32(8, sampleRate, true);
        view.setUint32(12, frameCount, true);
        const nowMs = BigInt(Math.floor(performance.now()));
        view.setBigUint64(16, nowMs, true);
        new Float32Array(buf, 24).set(float32Samples);
        try {
            ws.send(buf);
        } catch (_) {}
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

    async function attachRemoteAudioTrack(track, hintUid, streamId) {
        if (!track || track.kind !== 'audio' || track.readyState === 'ended') return;
        if (capturedTracks.has(track.id)) {
            if (hintUid && isLikelyUid(hintUid)) {
                capturedTracks.get(track.id).uid = hintUid;
                trackIdToUid.set(track.id, hintUid);
            }
            return;
        }

        const slot = nextSlot++;
        const record = {
            slot,
            trackId: track.id,
            streamId: streamId || '',
            uid: hintUid || trackIdToUid.get(track.id) || (streamId ? trackIdToUid.get(streamId) : '') || '',
            track,
            sampleRate: 48000,
            talking: false,
            lastEnergy: 0,
            sourceNode: null,
            workletNode: null,
            scriptNode: null,
            zeroGain: null,
        };
        capturedTracks.set(track.id, record);

        track.addEventListener('ended', () => detachTrack(track.id), { once: true });

        const ctx = ensureAudioContext();
        if (!ctx) return;
        record.sampleRate = ctx.sampleRate || 48000;

        try {
            const clonedStream = new MediaStream([track]);
            const sourceNode = ctx.createMediaStreamSource(clonedStream);
            const zeroGain = ctx.createGain();
            zeroGain.gain.value = 0.0; // Silent tap so we NEVER duplicate audible playback
            record.sourceNode = sourceNode;
            record.zeroGain = zeroGain;

            const workletOk = await ensureWorkletLoaded(ctx);
            if (!capturedTracks.has(track.id)) return;

            if (workletOk && typeof AudioWorkletNode !== 'undefined') {
                const node = new AudioWorkletNode(ctx, 'obs-oopz-pcm-processor', {
                    numberOfInputs: 1,
                    numberOfOutputs: 1,
                    outputChannelCount: [1],
                });
                node.port.onmessage = (ev) => {
                    if (!(ev.data instanceof ArrayBuffer)) return;
                    const samples = new Float32Array(ev.data);
                    updateTalkingVad(record, samples);
                    sendOoc1Frame(record.slot, record.sampleRate, samples);
                };
                sourceNode.connect(node);
                node.connect(zeroGain);
                zeroGain.connect(ctx.destination);
                record.workletNode = node;
            } else if (typeof ctx.createScriptProcessor === 'function') {
                const sp = ctx.createScriptProcessor(512, 1, 1);
                sp.onaudioprocess = (ev) => {
                    const ch0 = ev.inputBuffer.getChannelData(0);
                    const samples = new Float32Array(ch0);
                    updateTalkingVad(record, samples);
                    sendOoc1Frame(record.slot, record.sampleRate, samples);
                };
                sourceNode.connect(sp);
                sp.connect(zeroGain);
                zeroGain.connect(ctx.destination);
                record.scriptNode = sp;
            }
            pushStateNow();
        } catch (_) {
            detachTrack(track.id);
        }
    }

    function updateTalkingVad(record, samples) {
        let sum = 0;
        for (let i = 0; i < samples.length; i++) sum += samples[i] * samples[i];
        const rms = Math.sqrt(sum / samples.length);
        record.lastEnergy = rms;
        record.talking = rms > 0.009;
    }

    // -----------------------------------------------------------------------
    // 3. Hook RTCPeerConnection, TRTC, AudioContext, fetch, XHR, WebSocket
    // -----------------------------------------------------------------------
    function wrapTrtcLib(lib) {
        if (!lib || lib.__obsOopzWrapped) return lib;
        lib.__obsOopzWrapped = true;
        if (typeof lib.createClient === 'function') {
            const origCreateClient = lib.createClient.bind(lib);
            lib.createClient = function (...args) {
                const client = origCreateClient(...args);
                if (client) {
                    trtcClients.add(client);
                    if (typeof client.on === 'function') {
                        const bindStream = (ev) => {
                            try {
                                const stream = ev && (ev.stream || ev);
                                const uid = (stream && typeof stream.getUserId === 'function' && stream.getUserId()) ||
                                    (ev && (ev.userId || ev.uid)) || '';
                                const audioTrack = stream && typeof stream.getAudioTrack === 'function'
                                    ? stream.getAudioTrack()
                                    : null;
                                if (audioTrack && uid) {
                                    trackIdToUid.set(audioTrack.id, String(uid));
                                    attachRemoteAudioTrack(audioTrack, String(uid), '');
                                }
                            } catch (_) {}
                        };
                        client.on('stream-subscribed', bindStream);
                        client.on('stream-updated', bindStream);
                    }
                }
                return client;
            };
        }
        return lib;
    }

    try {
        if (window.TRTC) {
            wrapTrtcLib(window.TRTC);
        } else {
            let trtcVal = undefined;
            Object.defineProperty(window, 'TRTC', {
                configurable: true,
                get: () => trtcVal,
                set: (v) => { trtcVal = wrapTrtcLib(v); },
            });
        }
    } catch (_) {}

    if (NativeRTCPeerConnection) {
        const WrappedPC = function (...args) {
            const pc = Reflect.construct(NativeRTCPeerConnection, args, new.target || NativeRTCPeerConnection);
            try {
                pc.addEventListener('track', (ev) => {
                    if (ev && ev.track && ev.track.kind === 'audio') {
                        const streamId = (ev.streams && ev.streams[0] && ev.streams[0].id) || '';
                        let hintUid = '';
                        if (streamId) {
                            const m = streamId.match(/([0-9a-fA-F]{16,40})/);
                            if (m) hintUid = m[1];
                        }
                        attachRemoteAudioTrack(ev.track, hintUid, streamId);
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

    if (NativeAudioContext && NativeAudioContext.prototype.createMediaStreamSource) {
        const origCreateSrc = NativeAudioContext.prototype.createMediaStreamSource;
        NativeAudioContext.prototype.createMediaStreamSource = function (stream) {
            try {
                if (this !== sharedAudioCtx && stream && typeof stream.getAudioTracks === 'function') {
                    for (const t of stream.getAudioTracks()) {
                        if (t.readyState === 'live') {
                            attachRemoteAudioTrack(t, '', stream.id || '');
                        }
                    }
                }
            } catch (_) {}
            return origCreateSrc.call(this, stream);
        };
    }

    // Intercept fetch & XHR to build uid -> nickname / avatar directory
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
        NativeXHR.prototype.open = function (method, url, ...rest) {
            this.__oopzUrl = String(url || '');
            return origOpen.call(this, method, url, ...rest);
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

    // Optional page mute control for HTMLAudioElement when user wants OBS monitoring only
    function applyOriginalPageMute() {
        try {
            document.querySelectorAll('audio').forEach((el) => {
                if (el.dataset.obsOopzOrigMuted === undefined) {
                    el.dataset.obsOopzOrigMuted = String(el.muted);
                }
                el.muted = muteOriginalPage ? true : (el.dataset.obsOopzOrigMuted === 'true');
            });
        } catch (_) {}
    }

    // -----------------------------------------------------------------------
    // 4. WebSocket Connection to OBS-OOPZ-Capture Plugin
    // -----------------------------------------------------------------------
    function buildStateMessage() {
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
        return {
            type: 'state',
            platform: 'oopz_web',
            inVoice: tracks.length > 0 || !!currentChannelId,
            channelId: currentChannelId,
            channelName: currentChannelName || document.title || 'OOPZ Web',
            selfUid,
            selfName,
            tracks,
        };
    }

    function pushStateNow() {
        if (!ws || ws.readyState !== NativeWebSocket.OPEN) return;
        try {
            ws.send(JSON.stringify(buildStateMessage()));
        } catch (_) {}
    }

    function connectBridge() {
        if (ws && (ws.readyState === NativeWebSocket.OPEN || ws.readyState === NativeWebSocket.CONNECTING)) {
            return;
        }
        const url = `ws://127.0.0.1:${getServerPort()}/ws/web-bridge`;
        try {
            ws = new NativeWebSocket(url);
            ws.binaryType = 'arraybuffer';
            ws.onopen = () => {
                wsConnected = true;
                pushStateNow();
            };
            ws.onmessage = (ev) => {
                if (typeof ev.data === 'string') {
                    try {
                        const msg = JSON.parse(ev.data);
                        if (msg.type === 'bridge_config') {
                            muteOriginalPage = !!msg.muteOriginalPage;
                            applyOriginalPageMute();
                        }
                    } catch (_) {}
                }
            };
            ws.onclose = () => {
                wsConnected = false;
                ws = null;
                scheduleReconnect();
            };
            ws.onerror = () => {
                wsConnected = false;
            };
        } catch (_) {
            scheduleReconnect();
        }
    }

    function scheduleReconnect() {
        if (reconnectTimer) return;
        reconnectTimer = window.setTimeout(() => {
            reconnectTimer = null;
            connectBridge();
        }, 2000);
    }

    // Periodic state sync + status broadcast to extension popup (if installed as MV3 extension)
    stateTimer = window.setInterval(() => {
        for (const [id, rec] of capturedTracks.entries()) {
            if (rec.track.readyState === 'ended') detachTrack(id);
        }
        if (muteOriginalPage) applyOriginalPageMute();
        pushStateNow();
    }, 500);

    // Expose tiny bridge diagnostic API for MV3 extension popup
    window.__obsOopzBridgeStats = () => ({
        connected: wsConnected,
        port: getServerPort(),
        trackCount: capturedTracks.size,
        channelName: currentChannelName,
        members: Array.from(capturedTracks.values()).map((r) => {
            const info = userDirectory.get(r.uid);
            return { slot: r.slot, uid: r.uid, name: (info && info.name) || ('好友 ' + r.slot), talking: r.talking };
        }),
    });

    connectBridge();
})();
