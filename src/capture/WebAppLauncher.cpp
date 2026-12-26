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
    if (document.readyState === 'loading') {
        window.__obsOopzEarlyHookInstalled = true;
    }
    if (window.__obsOopzManagedBridge === '__BRIDGE_PORT__') return;
    window.__obsOopzManagedBridge = '__BRIDGE_PORT__';

    const WS_URL = 'ws://127.0.0.1:__BRIDGE_PORT__/ws/web-bridge';
    const NativeWebSocket = window.WebSocket;
    const nativeFetch = typeof window.fetch === 'function' ? window.fetch.bind(window) : null;
    const NativeXHR = window.XMLHttpRequest;
    const NativeAudioContext = window.AudioContext || window.webkitAudioContext;
    const NativeRTCPeerConnection = window.RTCPeerConnection || window.webkitRTCPeerConnection;
    const utf8Decoder = typeof TextDecoder !== 'undefined' ? new TextDecoder('utf-8') : null;

    let ws = null;
    let muteOriginalPage = false;
    let companionMode = false;
    let reconnectTimer = null;
    let selfUid = '';
    let selfPid = '';
    let selfName = '';
    let selfAvatar = '';
    let selfTrackRec = null;
    let currentChannelId = '';
    let currentChannelName = '';
    let lastSentStateJson = '';
    let lastSentStateAt = 0;

    // Alias-aware user directory (links Agora numeric pid/UID <-> OOPZ 32-hex UID <-> userCommonId)
    const userGroups = new Map();       // groupId -> { canonicalUid, name, avatar, ids: Set }
    const aliasToGroup = new Map();     // normalizedId -> groupId
    let nextGroupId = 1;

    const activePeerConnections = new Set();
    const trackedTrtcClients = new Set();
    const trackIdToUid = new Map();
    const primaryTrackIdByUid = new Map();
    const capturedTracks = new Map();
    let nextSlot = 1;

    function normId(raw) {
        if (raw === undefined || raw === null) return '';
        const s = String(raw).trim();
        if (s.length < 2 || s.length > 64 || s === '0' || s === 'null' || s === 'undefined') return '';
        return s;
    }

    function isHexUid(s) {
        return typeof s === 'string' && /^[0-9a-f]{24,40}$/i.test(s);
    }

    function expandIdVariants(idStr) {
        const s = normId(idStr);
        if (!s) return [];
        const out = [s];
        const lower = s.toLowerCase();
        if (lower !== s) out.push(lower);
        if (/^\d+$/.test(s)) {
            const stripped = s.replace(/^0+/, '') || '0';
            if (stripped !== '0' && !out.includes(stripped)) out.push(stripped);
            if (stripped.length > 0 && stripped.length < 9) {
                const pad9 = stripped.padStart(9, '0');
                if (!out.includes(pad9)) out.push(pad9);
            }
        }
        return out;
    }

    function linkAliases(rawIds) {
        const ids = [];
        for (const r of rawIds) {
            for (const v of expandIdVariants(r)) {
                if (!ids.includes(v)) ids.push(v);
            }
        }
        if (ids.length === 0) return null;

        let targetGroupId = null;
        for (const id of ids) {
            const g = aliasToGroup.get(id);
            if (g !== undefined) {
                targetGroupId = g;
                break;
            }
        }
        if (targetGroupId === null) {
            targetGroupId = nextGroupId++;
            userGroups.set(targetGroupId, { canonicalUid: '', name: '', avatar: '', ids: new Set() });
        }
        const target = userGroups.get(targetGroupId);

        for (const id of ids) {
            const existingG = aliasToGroup.get(id);
            if (existingG !== undefined && existingG !== targetGroupId) {
                const other = userGroups.get(existingG);
                if (other) {
                    if (!target.canonicalUid && other.canonicalUid) target.canonicalUid = other.canonicalUid;
                    if (!target.name && other.name) target.name = other.name;
                    if (!target.avatar && other.avatar) target.avatar = other.avatar;
                    for (const oid of other.ids) {
                        target.ids.add(oid);
                        aliasToGroup.set(oid, targetGroupId);
                    }
                    userGroups.delete(existingG);
                }
            }
            target.ids.add(id);
            aliasToGroup.set(id, targetGroupId);
            if (isHexUid(id) && !isHexUid(target.canonicalUid)) {
                target.canonicalUid = id.toLowerCase();
            }
        }
        if (!target.canonicalUid) target.canonicalUid = ids[0];
        return target;
    }

    function upsertUser(rawIds, name, avatar) {
        const grp = linkAliases(rawIds);
        if (!grp) return;
        if (typeof name === 'string') {
            const n = name.trim();
            if (n.length > 0 && n.length <= 64) grp.name = n;
        }
        if (typeof avatar === 'string') {
            const a = avatar.trim();
            if (/^https?:\/\//i.test(a)) grp.avatar = a;
        }
    }

    function lookupUser(rawId) {
        for (const v of expandIdVariants(rawId)) {
            const gid = aliasToGroup.get(v);
            if (gid !== undefined) return userGroups.get(gid) || null;
        }
        return null;
    }

    function unwrapJsonValue(raw, maxDepth) {
        let cur = raw;
        let left = maxDepth || 2;
        while (typeof cur === 'string' && left > 0) {
            const t = cur.trim();
            if (t.length < 2 || t.length > 1024 * 1024) return null;
            const c0 = t[0];
            if (c0 !== '{' && c0 !== '[' && c0 !== '"') return null;
            try {
                cur = JSON.parse(t);
            } catch (_) {
                return null;
            }
            left--;
        }
        return (cur && typeof cur === 'object') ? cur : null;
    }

    function walkJsonForUsers(node, depth, budget) {
        if (!node || typeof node !== 'object' || depth > 10) return;
        if (!budget) budget = { left: 2000 };
        if (budget.left <= 0) return;
        budget.left--;

        if (Array.isArray(node)) {
            for (let i = 0; i < Math.min(node.length, 300) && budget.left > 0; i++) {
                const item = node[i];
                if (item && typeof item === 'object') {
                    walkJsonForUsers(item, depth + 1, budget);
                } else if (typeof item === 'string' && item.length >= 2 && item.length <= 262144) {
                    const sub = unwrapJsonValue(item, 2);
                    if (sub) walkJsonForUsers(sub, depth + 1, budget);
                }
            }
            return;
        }

        const isClearlyContainer =
            Array.isArray(node.channels) ||
            Array.isArray(node.messages) ||
            Array.isArray(node.channelList) ||
            (node.channelMembers && typeof node.channelMembers === 'object');
        const isNonUserEntity =
            typeof node.type === 'string' &&
            /^(VOICE|AUDIO|TEXT|CATEGORY|GROUP|AREA|CHANNEL)$/i.test(node.type);

        const uidNorm = normId(node.uid);
        const hasStrongUserKey =
            isHexUid(uidNorm) ||
            'userAccount' in node || 'userCommonId' in node || 'commonId' in node ||
            'rtcUid' in node || 'agoraUid' in node || 'person' in node ||
            'personUid' in node || 'personId' in node || 'memberId' in node ||
            'personType' in node || 'personRole' in node || 'vipId' in node ||
            'nickname' in node || 'nickName' in node || 'personName' in node ||
            'remarkName' in node || 'defaultName' in node || 'defaultAvatar' in node;
        const hasAvatarKey =
            'avatar' in node || 'avatarUrl' in node || 'headImg' in node || 'headUrl' in node;

        if (!isClearlyContainer && !isNonUserEntity &&
            (hasStrongUserKey || (hasAvatarKey && ('uid' in node || 'pid' in node || 'id' in node)))) {
            const idList = [
                node.uid, node.pid, node.userAccount, node.userCommonId, node.commonId,
                node.rtcUid, node.agoraUid, node.person, node.personUid, node.personId,
                node.memberId, node.userId, node.user_id, node.peerId
            ];
            if (isHexUid(normId(node.id))) idList.push(node.id);
            const name =
                node.remarkName || node.nickname || node.nickName || node.displayName ||
                node.personName || node.name || node.defaultName;
            const avatar =
                node.avatar || node.avatarUrl || node.headImg || node.headUrl ||
                node.defaultAvatar || (hasStrongUserKey ? node.icon : '');
            if (name || avatar || idList.filter((x) => normId(x)).length >= 2) {
                upsertUser(idList, name, avatar);
            }
        }

        const keys = Object.keys(node);
        for (let i = 0; i < Math.min(keys.length, 200) && budget.left > 0; i++) {
            const k = keys[i];
            const val = node[k];
            if (val && typeof val === 'object') {
                walkJsonForUsers(val, depth + 1, budget);
            } else if (typeof val === 'string' && val.length >= 2 && val.length <= 262144) {
                const c0 = val.charCodeAt(0);
                if (c0 === 123 || c0 === 91 || (c0 === 34 && (k === 'body' || k === 'data' || k === 'payload' || k.includes('user')))) {
                    const sub = unwrapJsonValue(val, 2);
                    if (sub) walkJsonForUsers(sub, depth + 1, budget);
                }
            }
        }
    }

    function recordSelfProfile(dataObj) {
        if (!dataObj || typeof dataObj !== 'object') return;
        const u = normId(dataObj.uid);
        const p = normId(dataObj.pid);
        if (u && isHexUid(u)) selfUid = u.toLowerCase();
        else if (u && !selfUid) selfUid = u;
        if (p && /^\d+$/.test(p)) selfPid = p;
        const nm = dataObj.name || dataObj.nickname || dataObj.nickName || '';
        if (typeof nm === 'string' && nm.trim()) selfName = nm.trim();
        const av = dataObj.avatar || dataObj.avatarUrl || dataObj.headImg || dataObj.icon || '';
        if (typeof av === 'string' && /^https?:\/\//i.test(av.trim())) selfAvatar = av.trim();
        upsertUser([dataObj.uid, dataObj.pid, dataObj.userCommonId, dataObj.commonId], selfName, selfAvatar);
    }

    function ingestParsedObject(url, parsed) {
        if (!parsed || typeof parsed !== 'object') return;
        walkJsonForUsers(parsed, 0);
        const u = String(url || '').toLowerCase();
        if ((u.includes('persondetail') || u.includes('selfdetail') || u.includes('login')) &&
            parsed.data && typeof parsed.data === 'object' && normId(parsed.data.uid)) {
            recordSelfProfile(parsed.data);
        }
        if (u.includes('channel/enter') && parsed.data && typeof parsed.data === 'object') {
            const ch = parsed.data.channelId || parsed.data.channel || parsed.data.roomId;
            if (ch) currentChannelId = String(ch);
            if (parsed.data.channelName || parsed.data.name) {
                currentChannelName = String(parsed.data.channelName || parsed.data.name);
            }
        }
    }

    function ingestJsonText(url, text) {
        if (typeof text !== 'string' || text.length < 2 || text.length > 2 * 1024 * 1024) return;
        const parsed = unwrapJsonValue(text, 3);
        if (parsed) ingestParsedObject(url, parsed);
    }

    function isOopzApiUrl(url) {
        if (!url || typeof url !== 'string') return false;
        const lower = url.toLowerCase();
        if (lower.startsWith('data:') || lower.startsWith('blob:')) return false;
        if (!lower.includes('oopz') && !lower.startsWith('/')) return false;
        const qIdx = lower.indexOf('?');
        const pathOnly = qIdx >= 0 ? lower.slice(0, qIdx) : lower;
        if (/\.(png|jpe?g|webp|gif|svg|ico|woff2?|ttf|otf|css|js|mjs|wasm|mp3|wav|ogg|mp4|webm|map)$/.test(pathOnly)) {
            return false;
        }
        return true;
    }

    function scanStorageObj(storage) {
        try {
            if (!storage) return;
            const len = Math.min(storage.length || 0, 400);
            for (let i = 0; i < len; i++) {
                const key = storage.key(i);
                if (!key) continue;
                if (!selfUid) {
                    const m = key.match(/oopz_([0-9a-f]{24,40})_/i);
                    if (m && isHexUid(m[1])) selfUid = m[1].toLowerCase();
                }
                const val = storage.getItem(key);
                if (!val || typeof val !== 'string' || val.length < 2 || val.length > 512 * 1024) continue;
                if (key.includes('user_detail_cache_key')) {
                    const parsed = unwrapJsonValue(val, 3);
                    if (parsed) {
                        let target = parsed;
                        if (target.user_detail_cache_key) {
                            const inner = unwrapJsonValue(target.user_detail_cache_key, 2);
                            if (inner) target = inner;
                        }
                        if (target && target.data && normId(target.data.uid)) {
                            recordSelfProfile(target.data);
                        } else if (target && normId(target.uid)) {
                            recordSelfProfile(target);
                        }
                    }
                } else {
                    const c0 = val.trimStart().charCodeAt(0);
                    if (c0 === 123 || c0 === 91 || c0 === 34) {
                        ingestJsonText('', val);
                    }
                }
            }
        } catch (_) {}
    }

    function scanLocalStorageForUsers() {
        scanStorageObj(window.localStorage);
        scanStorageObj(window.sessionStorage);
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
        this._paused = false;
        this.port.onmessage = (e) => {
            if (e.data === 'stop') this._stopped = true;
            else if (e.data === 'pause') this._paused = true;
            else if (e.data === 'resume') this._paused = false;
        };
    }
    process(inputs) {
        if (this._stopped) return false;
        if (this._paused) return true;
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

    function isLocalSenderTrack(trackId) {
        if (!trackId) return false;
        if (selfTrackRec && selfTrackRec.trackId === trackId) return true;
        for (const pc of activePeerConnections) {
            try {
                if (pc.connectionState === 'closed') { activePeerConnections.delete(pc); continue; }
                if (typeof pc.getSenders === 'function') {
                    for (const s of pc.getSenders()) {
                        if (s && s.track && s.track.id === trackId) return true;
                    }
                }
            } catch (_) {}
        }
        return false;
    }

    function isPcReceiverTrack(trackId) {
        if (!trackId) return false;
        for (const pc of activePeerConnections) {
            try {
                if (pc.connectionState === 'closed') { activePeerConnections.delete(pc); continue; }
                if (typeof pc.getReceivers === 'function') {
                    for (const r of pc.getReceivers()) {
                        if (r && r.track && r.track.id === trackId) return true;
                    }
                }
            } catch (_) {}
        }
        return false;
    }

    function hasActiveRtcSdk() {
        if (window.__AGORA_IRIS_CLIENT_MANAGER__) return true;
        if (Array.isArray(window.__AGORA_IRIS_API_ENGINE_LIST__) && window.__AGORA_IRIS_API_ENGINE_LIST__.length > 0) {
            return true;
        }
        if (trackedTrtcClients.size > 0) return true;
        return false;
    }

    function isLiveRemoteAudioTrack(track) {
        return !!(track && track.kind === 'audio' && track.readyState === 'live' && !isLocalSenderTrack(track.id));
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
        pushStateNow(true);
    }

    function updateVad(rec, samples) {
        let sum = 0;
        for (let i = 0; i < samples.length; i++) sum += samples[i] * samples[i];
        const rms = Math.sqrt(sum / samples.length);
        if (rms > 0.002) rec.hasAudioEnergy = true;
        rec.talking = rms > 0.008;
    }

    function resolveCanonicalUidForRec(rec) {
        const raw = rec.uid || trackIdToUid.get(rec.trackId) || '';
        if (!raw) return '';
        const grp = lookupUser(raw);
        return (grp && grp.canonicalUid) ? grp.canonicalUid : raw;
    }

    function isGhostPlaceholderTrack(rec) {
        const canon = resolveCanonicalUidForRec(rec);
        if (canon) return false;
        if (rec.track && rec.track.muted) return true;
        if (hasActiveRtcSdk() && !rec.fromSdk && !rec.hasAudioEnergy) return true;
        return false;
    }

    function isRecSuppressed(rec) {
        const canon = resolveCanonicalUidForRec(rec);
        if (!canon) return false;
        const primary = primaryTrackIdByUid.get(canon);
        return !!(primary && primary !== rec.trackId && capturedTracks.has(primary));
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
        if (capturedTracks.has(track.id)) detachTrack(track.id);

        const rec = {
            slot: 0,
            trackId: track.id,
            track,
            sampleRate: 48000,
            talking: false,
            hasAudioEnergy: false,
            sourceNode: null,
            workletNode: null,
            scriptNode: null,
            zeroGain: null,
        };
        selfTrackRec = rec;
        window.__obsOopzHasActiveCall = true;
        track.addEventListener('ended', () => {
            if (selfTrackRec === rec) {
                try { if (rec.workletNode) rec.workletNode.port.postMessage('stop'); } catch (_) {}
                try { if (rec.workletNode) rec.workletNode.disconnect(); } catch (_) {}
                try { if (rec.scriptNode) rec.scriptNode.disconnect(); } catch (_) {}
                try { if (rec.zeroGain) rec.zeroGain.disconnect(); } catch (_) {}
                try { if (rec.sourceNode) rec.sourceNode.disconnect(); } catch (_) {}
                selfTrackRec = null;
                pushStateNow(true);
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
                    if (companionMode || !(ev.data instanceof ArrayBuffer)) return;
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
                    if (companionMode) return;
                    const samples = new Float32Array(ev.inputBuffer.getChannelData(0));
                    updateVad(rec, samples);
                    sendOoc1Frame(0, rec.sampleRate, samples);
                };
                sourceNode.connect(sp);
                sp.connect(zeroGain);
                zeroGain.connect(ctx.destination);
                rec.scriptNode = sp;
            }
            pushStateNow(true);
        } catch (_) {
            if (selfTrackRec === rec) selfTrackRec = null;
        }
    }

    async function attachRemoteAudioTrack(track, hintUid, streamId, fromSdk) {
        if (!isLiveRemoteAudioTrack(track)) return;
        const cleanHint = normId(hintUid);
        if (capturedTracks.has(track.id)) {
            const existing = capturedTracks.get(track.id);
            if (fromSdk) existing.fromSdk = true;
            if (cleanHint && existing.uid !== cleanHint) {
                existing.uid = cleanHint;
                trackIdToUid.set(track.id, cleanHint);
                pushStateNow(true);
            }
            return;
        }
        const slot = nextSlot++;
        const rec = {
            slot,
            trackId: track.id,
            uid: cleanHint || trackIdToUid.get(track.id) || (streamId ? trackIdToUid.get(streamId) : '') || '',
            track,
            fromSdk: !!fromSdk,
            hasAudioEnergy: false,
            announced: false,
            sampleRate: 48000,
            talking: false,
            sourceNode: null,
            workletNode: null,
            scriptNode: null,
            zeroGain: null,
        };
        capturedTracks.set(track.id, rec);
        track.addEventListener('ended', () => detachTrack(track.id), { once: true });
        track.addEventListener('unmute', () => pushStateNow(true));
        track.addEventListener('mute', () => pushStateNow(true));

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

            const handlePcm = (samples) => {
                const wasSilent = !rec.hasAudioEnergy;
                updateVad(rec, samples);
                if (wasSilent && rec.hasAudioEnergy && !rec.announced && !isGhostPlaceholderTrack(rec)) {
                    pushStateNow(true);
                }
                if (isRecSuppressed(rec) || isGhostPlaceholderTrack(rec) || !rec.announced) return;
                sendOoc1Frame(rec.slot, rec.sampleRate, samples);
            };

            if (ok && typeof AudioWorkletNode !== 'undefined') {
                const node = new AudioWorkletNode(ctx, 'obs-oopz-pcm-processor', {
                    numberOfInputs: 1, numberOfOutputs: 1, outputChannelCount: [1],
                });
                node.port.onmessage = (ev) => {
                    if (!(ev.data instanceof ArrayBuffer)) return;
                    handlePcm(new Float32Array(ev.data));
                };
                sourceNode.connect(node);
                node.connect(zeroGain);
                zeroGain.connect(ctx.destination);
                rec.workletNode = node;
            } else if (typeof ctx.createScriptProcessor === 'function') {
                const sp = ctx.createScriptProcessor(512, 1, 1);
                sp.onaudioprocess = (ev) => {
                    handlePcm(new Float32Array(ev.inputBuffer.getChannelData(0)));
                };
                sourceNode.connect(sp);
                sp.connect(zeroGain);
                zeroGain.connect(ctx.destination);
                rec.scriptNode = sp;
            }
            pushStateNow(true);
        } catch (_) {
            detachTrack(track.id);
        }
    }

    // ---- Agora Iris SDK Interception (used by Flutter web.oopz.cn) ----
    function wrapIrisCoreLib(lib) {
        if (!lib || (typeof lib !== 'object' && typeof lib !== 'function') || lib.__obsOopzWrapped) return lib;
        if (typeof lib.createIrisEventHandler === 'function') {
            try {
                const origCreate = lib.createIrisEventHandler.bind(lib);
                lib.createIrisEventHandler = function (cb) {
                    if (typeof cb === 'function') {
                        return origCreate(function (evParam) {
                            try {
                                if (evParam && typeof evParam.data === 'string' && evParam.data.length >= 2) {
                                    ingestJsonText('', evParam.data);
                                }
                            } catch (_) {}
                            return cb.call(this, evParam);
                        });
                    }
                    return origCreate(cb);
                };
                lib.__obsOopzWrapped = true;
            } catch (_) {}
        }
        return lib;
    }

    try {
        if (window.IrisCore) wrapIrisCoreLib(window.IrisCore);
        else {
            let icVal = undefined;
            Object.defineProperty(window, 'IrisCore', {
                configurable: true, enumerable: true,
                get: () => icVal,
                set: (v) => { icVal = wrapIrisCoreLib(v); }
            });
        }
    } catch (_) {}

    function syncAgoraIrisMappings() {
        if (window.IrisCore) wrapIrisCoreLib(window.IrisCore);
        const managers = [];
        try {
            if (window.__AGORA_IRIS_CLIENT_MANAGER__) managers.push(window.__AGORA_IRIS_CLIENT_MANAGER__);
            const engines = window.__AGORA_IRIS_API_ENGINE_LIST__;
            if (Array.isArray(engines)) {
                for (const eng of engines) {
                    const ics = eng && eng.apiInterceptors;
                    if (!Array.isArray(ics)) continue;
                    for (const ic of ics) {
                        if (ic && ic.irisClientManager && !managers.includes(ic.irisClientManager)) {
                            managers.push(ic.irisClientManager);
                        }
                    }
                }
            }
        } catch (_) {}

        for (const mgr of managers) {
            try {
                if (Array.isArray(mgr.userInfoList)) {
                    for (const ui of mgr.userInfoList) {
                        if (!ui || ui.uid === undefined || ui.uid === null || !ui.userAccount) continue;
                        linkAliases([ui.uid, ui.userAccount]);
                    }
                }
                const clients = mgr && mgr.irisClientList;
                if (!Array.isArray(clients)) continue;
                for (const client of clients) {
                    const rtc = client && client.agoraRTCClient;
                    const chId = (client && client.connection && client.connection.channelId) || (rtc && rtc.channelName) || '';
                    if (chId) {
                        currentChannelId = String(chId);
                        window.__obsOopzHasActiveCall = true;
                    }
                    if (!rtc) continue;
                    const localRtcUid = normId(rtc.uid || (client.connection && client.connection.localUid));
                    if (localRtcUid && /^\d+$/.test(localRtcUid)) {
                        selfPid = localRtcUid;
                        if (selfUid) linkAliases([selfUid, selfPid]);
                    }
                    const remotes = Array.isArray(rtc.remoteUsers) ? rtc.remoteUsers : [];
                    for (const u of remotes) {
                        if (!u || u.uid === undefined || u.uid === null || u.hasAudio === false) continue;
                        const at = u.audioTrack;
                        if (!at) continue;
                        const uidStr = normId(u.uid);
                        if (!uidStr) continue;
                        if (u._uintid !== undefined && u._uintid !== null) {
                            linkAliases([uidStr, u._uintid]);
                        }
                        const grp = lookupUser(uidStr);
                        const canon = (grp && grp.canonicalUid) ? grp.canonicalUid : uidStr;

                        let invokedTrack = null;
                        if (typeof at.getMediaStreamTrack === 'function') {
                            try { invokedTrack = at.getMediaStreamTrack(true); } catch (_) {}
                        }
                        const cands = [
                            at._originMediaStreamTrack,
                            at._rtpTransceiver && at._rtpTransceiver.receiver && at._rtpTransceiver.receiver.track,
                            at.mediaStreamTrack,
                            at._mediaStreamTrack,
                            invokedTrack,
                            at._lowRtpTransceiver && at._lowRtpTransceiver.receiver && at._lowRtpTransceiver.receiver.track
                        ];
                        let primary = null;
                        for (const mst of cands) {
                            if (!isLiveRemoteAudioTrack(mst)) continue;
                            trackIdToUid.set(mst.id, canon);
                            if (capturedTracks.has(mst.id)) {
                                const rec = capturedTracks.get(mst.id);
                                rec.uid = canon;
                                rec.fromSdk = true;
                            }
                            if (!primary) primary = mst;
                        }
                        if (primary) {
                            primaryTrackIdByUid.set(canon, primary.id);
                            if (!capturedTracks.has(primary.id)) {
                                attachRemoteAudioTrack(primary, canon, '', true);
                            }
                        }
                    }
                }
            } catch (_) {}
        }
    }

    // ---- Tencent TRTC v4 + v5 SDK Interception ----
    function trackTrtcClientInstance(client) {
        if (!client || trackedTrtcClients.has(client)) return client;
        trackedTrtcClients.add(client);
        if (typeof client.on === 'function') {
            const bind = (ev) => {
                try {
                    const stream = ev && (ev.stream || ev);
                    const uid = (stream && typeof stream.getUserId === 'function' && stream.getUserId()) ||
                                (ev && (ev.userId || ev.uid)) || '';
                    const at = stream && typeof stream.getAudioTrack === 'function' ? stream.getAudioTrack() : null;
                    if (at && normId(uid)) {
                        trackIdToUid.set(at.id, normId(uid));
                        attachRemoteAudioTrack(at, normId(uid), '', true);
                    }
                } catch (_) {}
            };
            client.on('stream-subscribed', bind);
            client.on('stream-updated', bind);
            client.on('remote-audio-available', bind);
        }
        return client;
    }

    function wrapTrtcLib(lib) {
        if (!lib || lib.__obsOopzWrapped) return lib;
        lib.__obsOopzWrapped = true;
        if (typeof lib.createClient === 'function') {
            const orig = lib.createClient.bind(lib);
            lib.createClient = function (...args) {
                return trackTrtcClientInstance(orig(...args));
            };
        }
        if (typeof lib.create === 'function') {
            const origCreate = lib.create.bind(lib);
            lib.create = function (...args) {
                return trackTrtcClientInstance(origCreate(...args));
            };
        }
        return lib;
    }

    function syncTrtcMappings() {
        if (window.TRTC) wrapTrtcLib(window.TRTC);
        for (const client of trackedTrtcClients) {
            try {
                const room = client && client._room;
                const remoteMap = room && room.remotePublishedUserMap;
                if (!remoteMap || typeof remoteMap.forEach !== 'function') continue;
                remoteMap.forEach((entry, userId) => {
                    const uidStr = normId(userId);
                    if (!uidStr) return;
                    const grp = lookupUser(uidStr);
                    const canon = (grp && grp.canonicalUid) ? grp.canonicalUid : uidStr;
                    const rt = entry && entry.remoteAudioTrack;
                    let t1 = null, t2 = null;
                    if (typeof client.getAudioTrack === 'function') {
                        try { t1 = client.getAudioTrack({ userId }); } catch (_) {}
                    }
                    if (rt && typeof rt.getMediaStreamTrack === 'function') {
                        try { t2 = rt.getMediaStreamTrack(); } catch (_) {}
                    }
                    const cands = [rt && rt.mediaTrack, rt && rt._mediaTrack, rt && rt.mediaStreamTrack, t2, t1];
                    let primary = null;
                    for (const mst of cands) {
                        if (!isLiveRemoteAudioTrack(mst)) continue;
                        trackIdToUid.set(mst.id, canon);
                        if (capturedTracks.has(mst.id)) {
                            const rec = capturedTracks.get(mst.id);
                            rec.uid = canon;
                            rec.fromSdk = true;
                        }
                        if (!primary) primary = mst;
                    }
                    if (primary) {
                        primaryTrackIdByUid.set(canon, primary.id);
                        if (!capturedTracks.has(primary.id)) {
                            attachRemoteAudioTrack(primary, canon, '', true);
                        }
                    }
                });
            } catch (_) {}
        }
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
            activePeerConnections.add(pc);
            try {
                pc.addEventListener('track', (ev) => {
                    if (ev && ev.track && ev.track.kind === 'audio') {
                        const sid = (ev.streams && ev.streams[0] && ev.streams[0].id) || '';
                        let hintUid = '';
                        const m = sid.match(/([0-9a-fA-F]{24,40})/);
                        if (m) hintUid = m[1];
                        attachRemoteAudioTrack(ev.track, hintUid, sid, false);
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
                        if (isLiveRemoteAudioTrack(t) && (!hasActiveRtcSdk() || isPcReceiverTrack(t.id))) {
                            attachRemoteAudioTrack(t, '', stream.id || '', false);
                        }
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
            if (isOopzApiUrl(url)) {
                p.then((resp) => {
                    try {
                        if (resp && resp.ok) {
                            resp.clone().text().then((txt) => ingestJsonText(url, txt)).catch(() => {});
                        }
                    } catch (_) {}
                }).catch(() => {});
            }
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
                    const url = this.__oopzUrl || '';
                    if (!isOopzApiUrl(url)) return;
                    const rt = this.responseType || '';
                    if (rt === '' || rt === 'text') {
                        if (typeof this.responseText === 'string') ingestJsonText(url, this.responseText);
                    } else if (rt === 'json') {
                        if (this.response && typeof this.response === 'object') ingestParsedObject(url, this.response);
                    } else if (rt === 'arraybuffer') {
                        if (this.response instanceof ArrayBuffer && utf8Decoder &&
                            this.response.byteLength >= 2 && this.response.byteLength <= 2 * 1024 * 1024) {
                            const bytes = new Uint8Array(this.response);
                            let idx = 0;
                            while (idx < Math.min(bytes.length, 16) && bytes[idx] <= 32) idx++;
                            if (idx < bytes.length && (bytes[idx] === 123 || bytes[idx] === 91 || bytes[idx] === 34)) {
                                ingestJsonText(url, utf8Decoder.decode(bytes));
                            }
                        }
                    } else if (rt === 'blob') {
                        if (this.response instanceof Blob && this.response.size >= 2 && this.response.size <= 2 * 1024 * 1024) {
                            this.response.text().then((txt) => ingestJsonText(url, txt)).catch(() => {});
                        }
                    }
                } catch (_) {}
            });
            return origSend.apply(this, args);
        };
    }

    // Passive observer on OOPZ's own WebSocket (wss://ws*.oopz.cn) for live channel member pushes
    if (NativeWebSocket) {
        const WrappedWS = function (url, protocols) {
            const inst = protocols !== undefined
                ? new NativeWebSocket(url, protocols)
                : new NativeWebSocket(url);
            try {
                const u = String(url || '');
                if (u.includes('oopz.cn') && !u.includes('127.0.0.1')) {
                    inst.addEventListener('message', (ev) => {
                        try {
                            if (!ev) return;
                            if (typeof ev.data === 'string') {
                                ingestJsonText(u, ev.data);
                            } else if (ev.data instanceof ArrayBuffer && utf8Decoder &&
                                       ev.data.byteLength >= 2 && ev.data.byteLength <= 512 * 1024) {
                                const bytes = new Uint8Array(ev.data);
                                if (bytes[0] === 123 || bytes[0] === 91) {
                                    ingestJsonText(u, utf8Decoder.decode(bytes));
                                }
                            } else if (ev.data instanceof Blob && ev.data.size >= 2 && ev.data.size <= 512 * 1024) {
                                ev.data.text().then((txt) => ingestJsonText(u, txt)).catch(() => {});
                            }
                        } catch (_) {}
                    });
                }
            } catch (_) {}
            return inst;
        };
        WrappedWS.prototype = NativeWebSocket.prototype;
        WrappedWS.CONNECTING = NativeWebSocket.CONNECTING;
        WrappedWS.OPEN = NativeWebSocket.OPEN;
        WrappedWS.CLOSING = NativeWebSocket.CLOSING;
        WrappedWS.CLOSED = NativeWebSocket.CLOSED;
        try { window.WebSocket = WrappedWS; } catch (_) {}
    }

    try {
        if (typeof Storage !== 'undefined' && Storage.prototype && typeof Storage.prototype.setItem === 'function') {
            const origSet = Storage.prototype.setItem;
            Storage.prototype.setItem = function (k, v) {
                origSet.call(this, k, v);
                try {
                    if ((this === window.localStorage || this === window.sessionStorage) &&
                        typeof v === 'string' && v.length >= 2 && v.length <= 512 * 1024) {
                        const c0 = v.trimStart().charCodeAt(0);
                        if (c0 === 123 || c0 === 91 || c0 === 34) {
                            setTimeout(() => {
                                if (String(k || '').includes('user_detail_cache_key')) {
                                    scanStorageObj(this);
                                } else {
                                    ingestJsonText('', v);
                                }
                            }, 0);
                        }
                    }
                } catch (_) {}
            };
        }
    } catch (_) {}

    function applyPageMute() {
        try {
            document.querySelectorAll('audio, video').forEach((el) => {
                if (el.dataset.obsOrigMuted === undefined) el.dataset.obsOrigMuted = String(el.muted);
                el.muted = muteOriginalPage ? true : (el.dataset.obsOrigMuted === 'true');
            });
        } catch (_) {}
    }

    function pushStateNow(force) {
        if (!ws || ws.readyState !== NativeWebSocket.OPEN) return;
        const tracks = [];
        const emittedUids = new Set();
        const activeRecs = [];

        for (const rec of capturedTracks.values()) {
            if (rec.track.readyState === 'ended' || isLocalSenderTrack(rec.trackId)) {
                rec.announced = false;
                continue;
            }
            if (isRecSuppressed(rec) || isGhostPlaceholderTrack(rec)) {
                rec.announced = false;
                continue;
            }
            const rawUid = rec.uid || trackIdToUid.get(rec.trackId) || '';
            const canon = resolveCanonicalUidForRec(rec) || ('slot_' + rec.slot);
            if (emittedUids.has(canon)) {
                rec.announced = false;
                continue;
            }
            emittedUids.add(canon);

            const info = lookupUser(canon);
            const aliases = [];
            if (info && info.ids) {
                for (const id of info.ids) {
                    aliases.push(id);
                    if (aliases.length >= 8) break;
                }
            } else if (rawUid) {
                aliases.push(rawUid);
            }

            tracks.push({
                slot: rec.slot,
                uid: canon,
                aliases,
                name: (info && info.name) || ('OOPZ 好友 ' + rec.slot),
                avatar: (info && info.avatar) || '',
                talking: rec.talking,
                muted: !!rec.track.muted,
                sampleRate: rec.sampleRate,
                channels: 1,
            });
            activeRecs.push(rec);
        }

        const selfInfo = (selfUid && lookupUser(selfUid)) || (selfPid && lookupUser(selfPid)) || null;
        const resolvedSelfUid = selfUid || (selfInfo && isHexUid(selfInfo.canonicalUid) ? selfInfo.canonicalUid : '');
        const resolvedSelfName = selfName || (selfInfo && selfInfo.name) || '';
        const resolvedSelfAvatar = selfAvatar || (selfInfo && selfInfo.avatar) || '';

        const payload = JSON.stringify({
            type: 'state',
            inVoice: tracks.length > 0 || !!currentChannelId || !!selfTrackRec,
            channelId: currentChannelId,
            channelName: currentChannelName || document.title || 'OOPZ Web',
            selfUid: resolvedSelfUid,
            selfPid,
            selfName: resolvedSelfName,
            selfAvatar: resolvedSelfAvatar,
            selfMuted: selfTrackRec ? (!selfTrackRec.track.enabled || !!selfTrackRec.track.muted) : false,
            tracks,
        });

        const now = Date.now();
        if (!force && payload === lastSentStateJson && (now - lastSentStateAt) < 5000) {
            return;
        }
        try {
            ws.send(payload);
            lastSentStateJson = payload;
            lastSentStateAt = now;
            for (const rec of activeRecs) rec.announced = true;
        } catch (_) {}
    }

    function connectBridge() {
        if (ws && (ws.readyState === NativeWebSocket.OPEN || ws.readyState === NativeWebSocket.CONNECTING)) return;
        try {
            ws = new NativeWebSocket(WS_URL);
            ws.binaryType = 'arraybuffer';
            ws.onopen = () => {
                lastSentStateJson = '';
                scanLocalStorageForUsers();
                pushStateNow(true);
            };
            ws.onmessage = (ev) => {
                if (typeof ev.data === 'string') {
                    try {
                        const msg = JSON.parse(ev.data);
                        if (msg.type === 'bridge_config') {
                            muteOriginalPage = !!msg.muteOriginalPage;
                            companionMode = !!msg.companionMode;
                            applyPageMute();
                        }
                    } catch (_) {}
                }
            };
            ws.onclose = () => {
                ws = null;
                lastSentStateJson = '';
                for (const rec of capturedTracks.values()) rec.announced = false;
                if (!reconnectTimer) {
                    reconnectTimer = setTimeout(() => { reconnectTimer = null; connectBridge(); }, 1500);
                }
            };
            ws.onerror = () => {};
        } catch (_) {}
    }

    scanLocalStorageForUsers();
    setTimeout(scanLocalStorageForUsers, 1200);
    setTimeout(scanLocalStorageForUsers, 4000);

    setInterval(() => {
        for (const [id, rec] of capturedTracks.entries()) {
            if (rec.track.readyState === 'ended' || isLocalSenderTrack(id)) detachTrack(id);
        }
        primaryTrackIdByUid.clear();
        syncAgoraIrisMappings();
        syncTrtcMappings();
        if (muteOriginalPage) applyPageMute();
        pushStateNow(false);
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

bool SendAllSocket(SOCKET s, const void* data, size_t len) {
    const auto* ptr = static_cast<const char*>(data);
    size_t sent = 0;
    while (sent < len) {
        int n = send(s, ptr + sent, static_cast<int>(len - sent), 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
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

bool WebAppLauncher::Launch(WebLaunchProfile profile, bool startMinimized) {
    if (IsRunning() && activeProfile_.load() == profile) {
        return true;
    }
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
    const std::string profileFolder =
        (profile == WebLaunchProfile::Companion) ? "oopz-companion-profile" : "oopz-web-profile";
    std::filesystem::path profileDir =
        (appData ? Utf8ToPath(appData) : std::filesystem::temp_directory_path()) /
        "obs-studio" / "plugin_config" / "obs-oopz-capture" / profileFolder;
    std::error_code ec;
    std::filesystem::create_directories(profileDir, ec);

    std::wstring cmd = L"\"" + browserExe + L"\""
        + L" --app=https://web.oopz.cn"
        + L" --user-data-dir=\"" + profileDir.wstring() + L"\""
        + L" --remote-debugging-port=" + std::to_wstring(cdpPort)
        + L" --no-first-run --no-default-browser-check --window-size=1180,760";
    if (profile == WebLaunchProfile::Companion) {
        cmd += L" --mute-audio";
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    if (startMinimized) {
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_SHOWMINNOACTIVE;
    }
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

    activeProfile_.store(profile);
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

    DWORD tv = 1000;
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
    if (!SendAllSocket(s, reqStr.data(), reqStr.size())) {
        closesocket(s);
        return false;
    }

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

// Maintains a persistent CDP WebSocket session to the target tab so that
// Page.addScriptToEvaluateOnNewDocument remains active across initial load and every reload.
bool WebAppLauncher::MaintainCdpSession(const std::string& wsPath, uint16_t cdpPort,
                                        const std::string& jsCode, bool& hasReloadedOnce) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;

    DWORD connectTimeout = 2000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&connectTimeout), sizeof(connectTimeout));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&connectTimeout), sizeof(connectTimeout));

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
    if (!SendAllSocket(s, reqStr.data(), reqStr.size())) {
        closesocket(s);
        return false;
    }

    std::vector<uint8_t> buf;
    char tmp[8192];
    size_t hdrEnd = std::string::npos;
    while (running_.load() && buf.size() < 16384) {
        int n = recv(s, tmp, sizeof(tmp), 0);
        if (n <= 0) break;
        buf.insert(buf.end(), tmp, tmp + n);
        std::string_view sv(reinterpret_cast<const char*>(buf.data()), buf.size());
        hdrEnd = sv.find("\r\n\r\n");
        if (hdrEnd != std::string_view::npos) break;
    }

    if (hdrEnd == std::string::npos ||
        std::string_view(reinterpret_cast<const char*>(buf.data()), hdrEnd).find(" 101 ") == std::string_view::npos) {
        closesocket(s);
        return false;
    }
    buf.erase(buf.begin(), buf.begin() + static_cast<ptrdiff_t>(hdrEnd + 4));

    auto sendCmd = [&](const nlohmann::json& cmdObj) -> bool {
        const std::string payload = cmdObj.dump();
        auto frame = WsCodec::EncodeClientFrame(
            WsOpcode::Text, reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
        return SendAllSocket(s, frame.data(), frame.size());
    };

    int nextCmdId = 1;
    const int idCheckEarly = 3;
    bool ok = true;
    ok = ok && sendCmd({{"id", nextCmdId++}, {"method", "Page.enable"}});
    ok = ok && sendCmd({
        {"id", nextCmdId++},
        {"method", "Page.addScriptToEvaluateOnNewDocument"},
        {"params", {{"source", jsCode}}},
    });
    ok = ok && sendCmd({
        {"id", idCheckEarly},
        {"method", "Runtime.evaluate"},
        {"params", {
            {"expression", "Boolean(window.__obsOopzEarlyHookInstalled) || Boolean(window.__obsOopzHasActiveCall)"},
            {"returnByValue", true},
        }},
    });
    nextCmdId = idCheckEarly + 1;

    if (!ok) {
        closesocket(s);
        return false;
    }

    // Short read timeout so Stop() exits promptly while keeping CDP WebSocket persistently open
    DWORD pollTimeout = 250;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&pollTimeout), sizeof(pollTimeout));

    bool earlyCheckHandled = false;
    bool reloadSent = false;
    bool fallbackEvalSent = false;
    auto sessionStart = std::chrono::steady_clock::now();
    auto reloadSentAt = sessionStart;
    auto lastPingAt = sessionStart;

    std::vector<uint8_t> fragBuf;
    WsOpcode fragOpcode = WsOpcode::Text;
    bool inFrag = false;

    while (running_.load()) {
        while (!buf.empty()) {
            WsFrame frame;
            int consumed = WsCodec::TryDecodeFrame(buf.data(), buf.size(), frame, false);
            if (consumed == 0) break;
            if (consumed < 0) goto done;
            buf.erase(buf.begin(), buf.begin() + consumed);

            if (frame.opcode == WsOpcode::Close) {
                goto done;
            }
            if (frame.opcode == WsOpcode::Ping) {
                auto pong = WsCodec::EncodeClientFrame(WsOpcode::Pong, frame.payload.data(), frame.payload.size());
                SendAllSocket(s, pong.data(), pong.size());
                continue;
            }
            if (frame.opcode == WsOpcode::Pong) {
                continue;
            }

            if (frame.opcode != WsOpcode::Continuation) {
                fragOpcode = frame.opcode;
                fragBuf = std::move(frame.payload);
                inFrag = !frame.fin;
            } else if (inFrag) {
                fragBuf.insert(fragBuf.end(), frame.payload.begin(), frame.payload.end());
                if (frame.fin) inFrag = false;
            }

            if (!inFrag) {
                if (fragOpcode == WsOpcode::Text && !earlyCheckHandled) {
                    try {
                        auto msg = nlohmann::json::parse(fragBuf.begin(), fragBuf.end());
                        if (msg.is_object() && msg.value("id", -1) == idCheckEarly) {
                            earlyCheckHandled = true;
                            bool alreadyEarlyOrInCall = false;
                            if (msg.contains("result") && msg["result"].is_object() &&
                                msg["result"].contains("result") && msg["result"]["result"].is_object() &&
                                msg["result"]["result"].contains("value") &&
                                msg["result"]["result"]["value"].is_boolean()) {
                                alreadyEarlyOrInCall = msg["result"]["result"]["value"].get<bool>();
                            }

                            if (!alreadyEarlyOrInCall && !hasReloadedOnce && !hub_.GetSystemStatus().webInVoice) {
                                // One-time clean reload so document_start hook intercepts initial API/WS boot
                                hasReloadedOnce = true;
                                reloadSent = true;
                                reloadSentAt = std::chrono::steady_clock::now();
                                sendCmd({
                                    {"id", nextCmdId++},
                                    {"method", "Page.reload"},
                                    {"params", {{"ignoreCache", false}}},
                                });
                            } else {
                                fallbackEvalSent = true;
                                sendCmd({
                                    {"id", nextCmdId++},
                                    {"method", "Runtime.evaluate"},
                                    {"params", {{"expression", jsCode}}},
                                });
                            }
                        }
                    } catch (...) {
                    }
                }
                fragBuf.clear();
            }
        }

        const auto now = std::chrono::steady_clock::now();
        // Safety fallback: if bridge hasn't connected 2.5s after initial check/reload, evaluate directly
        if (!fallbackEvalSent && !hub_.GetSystemStatus().webBridgeConnected) {
            const auto refTime = reloadSent ? reloadSentAt : sessionStart;
            if (now - refTime >= std::chrono::milliseconds(2500)) {
                fallbackEvalSent = true;
                sendCmd({
                    {"id", nextCmdId++},
                    {"method", "Runtime.evaluate"},
                    {"params", {{"expression", jsCode}}},
                });
            }
        }

        if (now - lastPingAt >= std::chrono::seconds(15)) {
            auto ping = WsCodec::EncodeClientFrame(WsOpcode::Ping, nullptr, 0);
            if (!SendAllSocket(s, ping.data(), ping.size())) break;
            lastPingAt = now;
        }

        int n = recv(s, tmp, sizeof(tmp), 0);
        if (n > 0) {
            buf.insert(buf.end(), tmp, tmp + n);
        } else if (n == 0) {
            break;
        } else {
            if (WSAGetLastError() == WSAETIMEDOUT) {
                continue;
            }
            break;
        }
    }

done:
    auto closeFrame = WsCodec::EncodeClientFrame(WsOpcode::Close, nullptr, 0);
    SendAllSocket(s, closeFrame.data(), closeFrame.size());
    closesocket(s);
    return true;
}

void WebAppLauncher::MonitorAndInjectLoop(uint16_t cdpPort) {
    int cdpFailStreak = 0;
    bool hasReloadedOnce = false;
    const auto launchStart = std::chrono::steady_clock::now();

    while (running_.load()) {
        std::string jsonBody;
        if (HttpGetLocal(cdpPort, "/json", jsonBody)) {
            cdpFailStreak = 0;
            try {
                auto arr = nlohmann::json::parse(jsonBody);
                if (arr.is_array()) {
                    const uint16_t bridgePort = bridgeServer_.BoundPort();
                    const std::string jsCode = BuildEmbeddedCaptureScript(bridgePort);

                    std::string targetWsPath;
                    for (const auto& item : arr) {
                        if (!item.is_object()) continue;
                        if (item.value("type", "") != "page") continue;
                        const std::string url = item.value("url", "");
                        const std::string wsUrl = item.value("webSocketDebuggerUrl", "");
                        if (wsUrl.empty()) continue;
                        if (url.find("oopz.cn") == std::string::npos) continue;

                        size_t pathPos = wsUrl.find("/devtools/");
                        if (pathPos == std::string::npos) continue;
                        targetWsPath = wsUrl.substr(pathPos);
                        break;
                    }

                    if (!targetWsPath.empty()) {
                        // Blocks while maintaining persistent CDP session until tab closes or Stop()
                        MaintainCdpSession(targetWsPath, cdpPort, jsCode, hasReloadedOnce);
                    }
                }
            } catch (...) {
            }
        } else {
            ++cdpFailStreak;
            if (cdpFailStreak > 40 && !IsProcessRunning(browserPid_.load())) {
                break;
            }
        }

        // Fast 50ms polling during initial 6s launch window so CDP attaches immediately
        const bool fastBoot =
            (std::chrono::steady_clock::now() - launchStart) < std::chrono::seconds(6);
        const int sleepSlices = fastBoot ? 1 : 10;
        for (int i = 0; i < sleepSlices && running_.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    running_.store(false);
    browserPid_.store(0);
    hub_.SetWebAppStatus(false, "");
}

} // namespace oopz
