const dot = document.getElementById('dot');
const statusText = document.getElementById('statusText');
const trackCount = document.getElementById('trackCount');
const memberList = document.getElementById('memberList');
const portInput = document.getElementById('portInput');

async function queryActiveTab() {
  const [tab] = await chrome.tabs.query({ active: true, currentWindow: true });
  if (!tab || !tab.id || !tab.url || !tab.url.includes('oopz.cn')) {
    dot.className = 'dot off';
    statusText.textContent = '当前标签页不是 OOPZ 网页版';
    return;
  }
  try {
    const res = await chrome.scripting.executeScript({
      target: { tabId: tab.id },
      world: 'MAIN',
      func: () => (window.__obsOopzBridgeStats ? window.__obsOopzBridgeStats() : null),
    });
    const stats = res && res[0] && res[0].result;
    if (!stats) {
      statusText.textContent = '脚本未激活，请刷新 OOPZ 页面';
      return;
    }
    portInput.value = stats.port || 47821;
    dot.className = stats.connected ? 'dot ok' : 'dot off';
    statusText.textContent = stats.connected ? '已连接到 OBS 插件' : '等待 OBS 插件启动...';
    trackCount.textContent = String(stats.trackCount || 0);
    memberList.innerHTML = (stats.members || [])
      .map((m) => `<div class="member ${m.talking ? 'talking' : ''}">• [Slot ${m.slot}] ${m.name}</div>`)
      .join('');
  } catch (e) {
    statusText.textContent = '读取状态失败';
  }
}

document.getElementById('savePortBtn').addEventListener('click', async () => {
  const port = Number(portInput.value) || 47821;
  const [tab] = await chrome.tabs.query({ active: true, currentWindow: true });
  if (tab && tab.id && tab.url && tab.url.includes('oopz.cn')) {
    await chrome.scripting.executeScript({
      target: { tabId: tab.id },
      world: 'MAIN',
      args: [port],
      func: (p) => {
        localStorage.setItem('obs_oopz_capture_port', String(p));
        location.reload();
      },
    });
  }
});

document.getElementById('openPanelBtn').addEventListener('click', () => {
  const port = Number(portInput.value) || 47821;
  chrome.tabs.create({ url: `http://127.0.0.1:${port}/` });
});

queryActiveTab();
setInterval(queryActiveTab, 1000);
