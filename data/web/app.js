let currentConfig = null;
let lastState = null;
let configHydrated = false;
let ws = null;

function showToast(msg) {
  const el = document.getElementById('toast');
  el.textContent = msg;
  el.classList.add('show');
  clearTimeout(window.__toastTimer);
  window.__toastTimer = setTimeout(() => el.classList.remove('show'), 2600);
}

// Tabs
document.querySelectorAll('.tab').forEach((btn) => {
  btn.addEventListener('click', () => {
    document.querySelectorAll('.tab').forEach((b) => b.classList.remove('active'));
    document.querySelectorAll('.panel').forEach((p) => p.classList.remove('active'));
    btn.classList.add('active');
    document.getElementById('tab-' + btn.dataset.tab).classList.add('active');
  });
});

// Copy URL helpers
document.querySelectorAll('[data-copy]').forEach((btn) => {
  btn.addEventListener('click', async () => {
    const input = document.getElementById(btn.dataset.copy);
    try {
      await navigator.clipboard.writeText(input.value);
      showToast('已复制到剪贴板');
    } catch (_) {
      input.select();
      document.execCommand('copy');
      showToast('已复制');
    }
  });
});

function formatDuration(ms) {
  const totalSec = Math.floor(ms / 1000);
  const h = String(Math.floor(totalSec / 3600)).padStart(2, '0');
  const m = String(Math.floor((totalSec % 3600) / 60)).padStart(2, '0');
  const s = String(totalSec % 60).padStart(2, '0');
  return `${h}:${m}:${s}`;
}

function sourceKindLabel(k) {
  if (k === 1) return '网页版物理纯净分轨';
  if (k === 2) return '桌面客户端智能分轨';
  if (k === 3) return '模拟测试音源';
  return '等待音源接入...';
}

function hydrateConfigForm(cfg) {
  currentConfig = cfg;
  document.getElementById('cfgCaptureMode').value = String(cfg.captureMode ?? 0);
  document.getElementById('cfgVisibleSlots').value = cfg.visibleSlotCount ?? 4;

  document.getElementById('cfgSyncObs').checked = !!cfg.syncWithObsRecording;
  document.getElementById('cfgPerMember').checked = !!cfg.recordPerMemberFiles;
  document.getElementById('cfgFullMix').checked = !!cfg.recordFullMixFile;
  document.getElementById('cfgUnassigned').checked = !!cfg.recordUnassignedFile;
  document.getElementById('cfgAudioFormat').value = String(cfg.audioFormat ?? 0);
  document.getElementById('cfgOutputChannels').value = String(cfg.outputChannels ?? 1);
  document.getElementById('cfgFollowObsDir').checked = !!cfg.followObsOutputDir;
  document.getElementById('cfgCustomOutputDir').value = cfg.customOutputDir || '';

  document.getElementById('cfgExportSrt').checked = !!cfg.exportSrt;
  document.getElementById('cfgExportAudacity').checked = !!cfg.exportAudacityLabels;
  document.getElementById('cfgExportJson').checked = !!cfg.exportJsonTimeline;
  document.getElementById('cfgObsChapters').checked = !!cfg.writeObsChapters;
  document.getElementById('cfgChapterInterval').value = cfg.chapterMinIntervalSec ?? 5;
  document.getElementById('cfgMergeGap').value = cfg.markerMergeGapMs ?? 300;
  document.getElementById('cfgMinDur').value = cfg.markerMinDurationMs ?? 120;

  document.getElementById('cfgServerPort').value = cfg.serverPort ?? 47821;
  document.getElementById('cfgWebMutePage').checked = !!cfg.webMuteOriginalPage;
  document.getElementById('cfgDesktopHost').value = cfg.desktopWsHost || '127.0.0.1';
  document.getElementById('cfgDesktopPort').value = cfg.desktopWsPort ?? 10274;
  document.getElementById('cfgDesktopProc').value = cfg.desktopProcessName || 'Oopz.exe';
  document.getElementById('cfgOverlapPolicy').value = String(cfg.overlapPolicy ?? 0);
  document.getElementById('cfgTailHold').value = cfg.desktopTailHoldMs ?? 350;
  document.getElementById('valTailHold').textContent = cfg.desktopTailHoldMs ?? 350;
  document.getElementById('cfgLookahead').value = cfg.desktopLookaheadMs ?? 50;
  document.getElementById('valLookahead').textContent = cfg.desktopLookaheadMs ?? 50;
  document.getElementById('cfgSelfName').value = cfg.selfMemberName || '';

  const ov = cfg.overlay || {};
  document.getElementById('ovLayout').value = ov.layout || 'horizontal';
  document.getElementById('ovAvatarSize').value = ov.avatarSize ?? 56;
  document.getElementById('valOvAvatar').textContent = ov.avatarSize ?? 56;
  document.getElementById('ovBorderRadius').value = ov.borderRadius ?? 50;
  document.getElementById('valOvRadius').textContent = ov.borderRadius ?? 50;
  document.getElementById('ovFontSize').value = ov.fontSize ?? 15;
  document.getElementById('valOvFont').textContent = ov.fontSize ?? 15;
  document.getElementById('ovOpacity').value = ov.inactiveOpacity ?? 0.55;
  document.getElementById('valOvOpacity').textContent = ov.inactiveOpacity ?? 0.55;
  document.getElementById('ovAccent').value = ov.accentColor || '#38bdf8';
  document.getElementById('ovShowNames').checked = ov.showNames !== false;
  document.getElementById('ovBounce').checked = ov.bounceOnTalk !== false;
  document.getElementById('ovOnlyTalking').checked = !!ov.onlyShowTalking;
  document.getElementById('ovHideMuted').checked = !!ov.hideMuted;
}

function collectConfigFromForm() {
  return {
    captureMode: Number(document.getElementById('cfgCaptureMode').value),
    visibleSlotCount: Number(document.getElementById('cfgVisibleSlots').value) || 4,
    syncWithObsRecording: document.getElementById('cfgSyncObs').checked,
    recordPerMemberFiles: document.getElementById('cfgPerMember').checked,
    recordFullMixFile: document.getElementById('cfgFullMix').checked,
    recordUnassignedFile: document.getElementById('cfgUnassigned').checked,
    audioFormat: Number(document.getElementById('cfgAudioFormat').value),
    outputChannels: Number(document.getElementById('cfgOutputChannels').value),
    followObsOutputDir: document.getElementById('cfgFollowObsDir').checked,
    customOutputDir: document.getElementById('cfgCustomOutputDir').value.trim(),
    exportSrt: document.getElementById('cfgExportSrt').checked,
    exportAudacityLabels: document.getElementById('cfgExportAudacity').checked,
    exportJsonTimeline: document.getElementById('cfgExportJson').checked,
    writeObsChapters: document.getElementById('cfgObsChapters').checked,
    chapterMinIntervalSec: Number(document.getElementById('cfgChapterInterval').value) || 5,
    markerMergeGapMs: Number(document.getElementById('cfgMergeGap').value) || 300,
    markerMinDurationMs: Number(document.getElementById('cfgMinDur').value) || 120,
    serverPort: Number(document.getElementById('cfgServerPort').value) || 47821,
    webMuteOriginalPage: document.getElementById('cfgWebMutePage').checked,
    desktopWsHost: document.getElementById('cfgDesktopHost').value.trim() || '127.0.0.1',
    desktopWsPort: Number(document.getElementById('cfgDesktopPort').value) || 10274,
    desktopProcessName: document.getElementById('cfgDesktopProc').value.trim() || 'Oopz.exe',
    desktopTargetPid: Number(document.getElementById('procSelect').value) || 0,
    overlapPolicy: Number(document.getElementById('cfgOverlapPolicy').value),
    desktopTailHoldMs: Number(document.getElementById('cfgTailHold').value),
    desktopLookaheadMs: Number(document.getElementById('cfgLookahead').value),
    selfMemberName: document.getElementById('cfgSelfName').value.trim(),
    overlay: {
      enabled: true,
      layout: document.getElementById('ovLayout').value,
      avatarSize: Number(document.getElementById('ovAvatarSize').value),
      borderRadius: Number(document.getElementById('ovBorderRadius').value),
      fontSize: Number(document.getElementById('ovFontSize').value),
      inactiveOpacity: Number(document.getElementById('ovOpacity').value),
      accentColor: document.getElementById('ovAccent').value,
      showNames: document.getElementById('ovShowNames').checked,
      bounceOnTalk: document.getElementById('ovBounce').checked,
      onlyShowTalking: document.getElementById('ovOnlyTalking').checked,
      hideMuted: document.getElementById('ovHideMuted').checked,
    },
  };
}

async function saveConfig(silent = false) {
  const payload = collectConfigFromForm();
  const res = await fetch('/api/config', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(payload),
  });
  if (res.ok) {
    if (!silent) showToast('配置已保存并实时生效');
  } else {
    showToast('保存配置失败');
  }
}

document.querySelectorAll('.save-cfg-btn').forEach((btn) => {
  btn.addEventListener('click', () => saveConfig(false));
});

document.getElementById('cfgCaptureMode').addEventListener('change', () => saveConfig(false));
document.getElementById('cfgVisibleSlots').addEventListener('change', () => saveConfig(true));

['cfgTailHold', 'cfgLookahead', 'ovAvatarSize', 'ovBorderRadius', 'ovFontSize', 'ovOpacity'].forEach((id) => {
  const el = document.getElementById(id);
  const map = {
    cfgTailHold: 'valTailHold',
    cfgLookahead: 'valLookahead',
    ovAvatarSize: 'valOvAvatar',
    ovBorderRadius: 'valOvRadius',
    ovFontSize: 'valOvFont',
    ovOpacity: 'valOvOpacity',
  };
  el.addEventListener('input', () => {
    document.getElementById(map[id]).textContent = el.value;
  });
});

document.getElementById('btnToggleMock').addEventListener('click', async () => {
  const enable = !(lastState && lastState.status && lastState.status.mockActive);
  await fetch('/api/mock/toggle', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ enable }),
  });
  showToast(enable ? '已开启 4 人模拟测试信号' : '已停止模拟测试');
});

document.getElementById('btnManualRec').addEventListener('click', async () => {
  const active = lastState && lastState.status && lastState.status.recording && lastState.status.recording.active;
  const res = await fetch('/api/recording/manual', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ start: !active }),
  });
  if (res.ok) showToast(active ? '已停止录制并导出多轨与标记文件' : '已开始手动同步多轨录制');
});

document.getElementById('btnOpenRecFolder').addEventListener('click', async () => {
  await fetch('/api/open-folder', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ path: '__recording__' }),
  });
});

document.getElementById('btnOpenExtFolder').addEventListener('click', async () => {
  await fetch('/api/open-folder', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ path: '__extension__' }),
  });
  showToast('已打开 Chrome/Edge 扩展目录');
});

async function refreshProcesses() {
  const res = await fetch('/api/processes');
  if (!res.ok) return;
  const data = await res.json();
  const sel = document.getElementById('procSelect');
  const cur = sel.value;
  sel.innerHTML = '<option value="0">自动按进程名匹配 (推荐)</option>';
  (data.processes || []).slice(0, 80).forEach((p) => {
    const opt = document.createElement('option');
    opt.value = String(p.pid);
    opt.textContent = `${p.name} (PID ${p.pid})`;
    sel.appendChild(opt);
  });
  sel.value = cur || '0';
}
document.getElementById('btnRefreshProcs').addEventListener('click', refreshProcesses);

function renderMembers(members) {
  const grid = document.getElementById('membersGrid');
  if (!members || members.length === 0) {
    if (!grid.querySelector('.empty-state')) {
      grid.innerHTML = '<div class="empty-state">尚未检测到频道成员。请打开 OOPZ 网页版/客户端加入语音频道，或点击上方「开启 4 人模拟测试」。</div>';
    }
    return;
  }

  const keySig = members.map((m) => `${m.id}:${m.assignedSlot}:${m.isSelf}:${m.userMuted}:${m.name}`).join('|');
  if (grid.dataset.sig !== keySig) {
    grid.dataset.sig = keySig;
    grid.innerHTML = members.map((m) => {
      const initials = (m.name || '?').slice(0, 1).toUpperCase();
      const av = m.avatarUrl
        ? `<img class="avatar" src="${m.avatarUrl}" onerror="this.style.display='none'" />`
        : `<div class="avatar">${initials}</div>`;
      const slotTag = m.isSelf ? '我自己 (已过滤)' : (m.assignedSlot > 0 ? `Slot ${m.assignedSlot}` : '兜底/未分配');
      return `
        <div class="member-card" data-mid="${m.id}">
          <div class="member-head">
            ${av}
            <div class="member-title">
              <div class="member-name">${m.name}</div>
              <div class="member-sub">${slotTag} · ${sourceKindLabel(m.sourceKind)}</div>
            </div>
            <button class="btn small ${m.userMuted ? 'danger' : 'ghost'}" onclick="toggleMemberMute('${m.id}', ${!m.userMuted})">
              ${m.userMuted ? '🔇 已静音' : '🔊 正常'}
            </button>
          </div>
          <div class="vu-track"><div class="vu-fill" data-vu="${m.id}"></div></div>
          <div class="member-controls">
            <span style="font-size:11px;color:#94a3b8;">增益</span>
            <input type="range" min="-24" max="12" step="1" value="${Math.round(m.gainDb || 0)}"
                   onchange="setMemberGain('${m.id}', Number(this.value))" />
            <span style="font-size:11px;width:36px;">${Math.round(m.gainDb || 0)}dB</span>
            <button class="btn small ghost" onclick="markSelf('${m.id}', '${(m.name || '').replace(/'/g, '')}', ${m.isSelf})">
              ${m.isSelf ? '取消自己' : '设为自己'}
            </button>
          </div>
        </div>`;
    }).join('');
  }

  // Live lightweight DOM update for talking glow & VU bar
  members.forEach((m) => {
    const card = grid.querySelector(`.member-card[data-mid="${CSS.escape(m.id)}"]`);
    if (card) card.classList.toggle('talking', !!m.talking);
    const vu = grid.querySelector(`.vu-fill[data-vu="${CSS.escape(m.id)}"]`);
    if (vu) {
      const pct = Math.min(100, Math.round((m.rmsLevel || 0) * 320));
      vu.style.width = pct + '%';
    }
  });
}

function renderSlots(slots, members, visibleCount) {
  const grid = document.getElementById('slotsGrid');
  const count = Math.max(1, Math.min(16, visibleCount || 4));
  const sig = `${count}|` + slots.slice(0, count).map((s) => `${s.slotIndex}:${s.memberId}:${s.remembered}`).join('|') +
              '|' + (members || []).map((m) => m.id).join(',');
  if (grid.dataset.sig === sig) return;
  grid.dataset.sig = sig;

  const opts = ['<option value="">（自动分配 / 空闲）</option>']
    .concat((members || []).filter((m) => !m.isSelf).map((m) => `<option value="${m.id}">${m.name}</option>`))
    .join('');

  grid.innerHTML = slots.slice(0, count).map((s) => `
    <div class="slot-card">
      <div class="slot-title">
        <span>OBS 槽位 Slot ${s.slotIndex}</span>
        <span class="badge">${s.remembered ? '🔒 已记忆' : (s.memberId ? '⚡ 自动' : '空闲')}</span>
      </div>
      <div class="form-row">
        <select onchange="bindSlot(${s.slotIndex}, this.value)">
          ${opts}
        </select>
      </div>
      <div class="btn-row">
        <button class="btn small ghost" onclick="bindSlot(${s.slotIndex}, '')">清除绑定</button>
      </div>
    </div>`).join('');

  slots.slice(0, count).forEach((s, idx) => {
    const sel = grid.querySelectorAll('select')[idx];
    if (sel && s.memberId) {
      if (!Array.from(sel.options).some((o) => o.value === s.memberId)) {
        const o = document.createElement('option');
        o.value = s.memberId;
        o.textContent = (s.memberName || s.memberId) + ' (离线已记忆)';
        sel.appendChild(o);
      }
      sel.value = s.memberId;
    }
  });
}

window.bindSlot = async (slotIndex, memberId) => {
  await fetch('/api/slot/bind', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ slotIndex, memberId, remember: !!memberId }),
  });
  showToast(memberId ? `已记住绑定到 Slot ${slotIndex}` : `已清除 Slot ${slotIndex} 绑定`);
};

window.setMemberGain = async (memberId, gainDb) => {
  await fetch('/api/member/action', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ action: 'gain', memberId, gainDb }),
  });
};

window.toggleMemberMute = async (memberId, muted) => {
  await fetch('/api/member/action', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ action: 'mute', memberId, muted }),
  });
};

window.markSelf = async (memberId, memberName, currentlySelf) => {
  await fetch('/api/member/action', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ action: currentlySelf ? 'clear_self' : 'mark_self', memberId, memberName }),
  });
  showToast(currentlySelf ? '已取消“我自己”过滤' : `已将 ${memberName} 设为“我自己”并过滤`);
};

function applyState(payload) {
  lastState = payload;
  const st = payload.status || {};
  const port = payload.port || location.port || 47821;

  document.getElementById('dockUrlInput').value = `http://127.0.0.1:${port}/`;
  document.getElementById('overlayUrlInput').value = `http://127.0.0.1:${port}/overlay`;

  const setPill = (id, cls, text) => {
    const el = document.getElementById(id);
    el.className = 'pill ' + cls;
    el.innerHTML = `<i class="dot"></i>${text}`;
  };

  setPill('pillWeb', st.webBridgeConnected ? 'ok' : '', st.webBridgeConnected ? `网页桥接 (${st.webTrackCount}轨)` : '网页桥接未连');
  setPill('pillDesktopWs', st.desktopWsConnected ? 'ok' : '', st.desktopWsConnected ? '桌面 10274 已连' : '桌面 10274 未连');
  setPill('pillWasapi', st.desktopWasapiActive ? 'ok' : '', st.desktopWasapiActive ? `WASAPI PID:${st.desktopCapturedPid}` : 'WASAPI 待机');

  const rec = st.recording || {};
  setPill('pillRec', rec.active ? 'rec' : '', rec.active ? `录制中 ${formatDuration(rec.elapsedMs)}` : '录制就绪');

  const btnMock = document.getElementById('btnToggleMock');
  btnMock.textContent = st.mockActive ? '⏹️ 停止模拟测试' : '🧪 开启 4 人模拟测试';
  btnMock.className = st.mockActive ? 'btn danger' : 'btn secondary';

  const btnRec = document.getElementById('btnManualRec');
  btnRec.textContent = rec.active ? '⏹️ 停止多轨录制' : '⏺️ 手动开始试录';
  btnRec.className = rec.active ? 'btn danger' : 'btn primary';

  document.getElementById('effectiveSourceBadge').textContent = sourceKindLabel(st.effectiveSource);

  const meta = document.getElementById('recMetaBar');
  if (rec.active) {
    meta.textContent = `🔴 正在同步录制 ${rec.trackFileCount} 条独立音轨 | 已记录 ${rec.markerCount} 条说话标记 | 目录: ${rec.sessionDir}`;
  } else if (rec.sessionDir) {
    meta.textContent = `✅ 上次录制已保存至: ${rec.sessionDir}`;
  }

  if (!configHydrated && payload.config) {
    configHydrated = true;
    hydrateConfigForm(payload.config);
  }

  renderMembers(payload.members || []);
  renderSlots(payload.slots || [], payload.members || [], (payload.config && payload.config.visibleSlotCount) || 4);
}

function connectWs() {
  const proto = location.protocol === 'https:' ? 'wss:' : 'ws:';
  ws = new WebSocket(`${proto}//${location.host}/ws/ui`);
  ws.onmessage = (ev) => {
    try { applyState(JSON.parse(ev.data)); } catch (_) {}
  };
  ws.onclose = () => setTimeout(connectWs, 1500);
}

refreshProcesses();
connectWs();
