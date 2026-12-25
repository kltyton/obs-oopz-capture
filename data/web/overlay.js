const stage = document.getElementById('stage');

function colorFromId(id) {
  const palette = ['#38bdf8', '#a78bfa', '#34d399', '#fbbf24', '#fb7185', '#22d3ee', '#f97316'];
  let h = 0;
  for (let i = 0; i < id.length; i++) h = (h * 31 + id.charCodeAt(i)) >>> 0;
  return palette[h % palette.length];
}

function render(payload) {
  const style = payload.style || {};
  if (style.enabled === false) {
    stage.innerHTML = '';
    return;
  }

  stage.className = 'stage ' + (style.layout || 'horizontal');
  stage.style.gap = (style.gap ?? 14) + 'px';

  let members = payload.members || [];
  if (style.hideMuted) members = members.filter((m) => !m.muted);
  if (style.onlyShowTalking) members = members.filter((m) => m.talking);

  const avSize = style.avatarSize ?? 56;
  const radius = (style.borderRadius ?? 50) + '%';
  const fontSize = (style.fontSize ?? 15) + 'px';
  const inactiveOpacity = style.inactiveOpacity ?? 0.55;
  const accent = style.accentColor || '#38bdf8';

  stage.innerHTML = members.map((m) => {
    const talking = !!m.talking;
    const ringColor = talking ? (accent || colorFromId(m.id)) : 'rgba(255,255,255,0.18)';
    const glow = talking ? `0 0 14px ${ringColor}` : 'none';
    const bg = colorFromId(m.id);
    const initial = (m.name || '?').slice(0, 1).toUpperCase();
    const imgHtml = m.avatarUrl
      ? `<img src="${m.avatarUrl}" onerror="this.remove()" />`
      : `<span>${initial}</span>`;
    const mutedHtml = (m.muted && style.showMutedIcon !== false)
      ? `<span class="muted-badge">🔇</span>`
      : '';
    const nameHtml = (style.showNames !== false)
      ? `<div class="name-pill" style="font-size:${fontSize};border-color:${talking ? ringColor : 'rgba(255,255,255,0.14)'}">${m.name}</div>`
      : '';

    return `
      <div class="item ${talking ? 'talking' : ''} ${style.bounceOnTalk !== false ? 'bounce' : ''}"
           style="opacity:${talking ? 1 : inactiveOpacity}">
        <div class="avatar-wrap" style="width:${avSize}px;height:${avSize}px;border-radius:${radius};border-color:${ringColor};box-shadow:${glow};background:${bg};font-size:${Math.round(avSize * 0.42)}px;">
          ${imgHtml}
          ${mutedHtml}
        </div>
        ${nameHtml}
      </div>`;
  }).join('');
}

function connect() {
  const proto = location.protocol === 'https:' ? 'wss:' : 'ws:';
  const ws = new WebSocket(`${proto}//${location.host}/ws/overlay`);
  ws.onmessage = (ev) => {
    try { render(JSON.parse(ev.data)); } catch (_) {}
  };
  ws.onclose = () => setTimeout(connect, 1500);
}

connect();
