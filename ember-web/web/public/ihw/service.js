// Same-origin local iHW service. Runs in its own browser tab.
const channel = new BroadcastChannel('ember-ihw-v1');
const server = crypto.getRandomValues(new Uint32Array(4)).join('-');
const sessions = new Map();
const encoder = new TextEncoder();
const ascii = text => Array.from(encoder.encode(text));
const end = [0x7e, 0x08];
// GB2312 bytes of 公告栏.TXT, the filename used by the original client.
const filename = [0xb9, 0xab, 0xb8, 0xe6, 0xc0, 0xb8, ...ascii('.TXT')];
const documentResponse = Array.from(new Uint8Array(await (await fetch('./bulletin.gb2312')).arrayBuffer()));
const status = document.querySelector('#status');
const toggle = document.querySelector('#toggle');
let running = true;

function refresh() {
  status.textContent = running ? `正在等待拨号 · ${sessions.size} 个会话` : '服务已停止';
  toggle.textContent = running ? '停止服务' : '启动服务';
}

function send(client, type, bytes = [], close = false) {
  channel.postMessage({ from: 'service', server, client, type, bytes, close });
}

function reply(client, bytes, close = false) {
  send(client, 'data', [...bytes, ...end], close);
  if (close) sessions.delete(client);
  refresh();
}

function stop() {
  for (const client of sessions.keys()) send(client, 'close');
  sessions.clear();
  running = false;
  refresh();
}

toggle.addEventListener('click', () => {
  if (running) stop();
  else { running = true; refresh(); }
});
window.addEventListener('pagehide', stop);
channel.onmessage = ({ data }) => {
  if (!running || data?.from !== 'modem' || typeof data.client !== 'string') return;
  const { client, type } = data;
  if (type === 'dial') {
    if (sessions.size >= 8) return;
    sessions.set(client, 'username');
    send(client, 'answer', [...ascii('Welcome to the local iHW service'), ...end]);
    refresh();
    return;
  }
  if (type === 'reject' && data.server === server) {
    sessions.delete(client);
    refresh();
    return;
  }
  if (data.server !== server || !sessions.has(client)) return;
  if (type === 'close') {
    sessions.delete(client);
    refresh();
    return;
  }
  if (type !== 'line' || !Array.isArray(data.bytes) || data.bytes.length > 128 || !data.bytes.every(b => Number.isInteger(b) && b >= 0 && b <= 255)) return;
  const line = new TextDecoder('gbk').decode(Uint8Array.from(data.bytes));
  const phase = sessions.get(client);
  if (phase === 'username') {
    if (line !== 'demo') return reply(client, ascii('Unknown user'), true);
    sessions.set(client, 'password');
    return reply(client, ascii('Password:'));
  }
  if (phase === 'password') {
    if (line !== 'demo') return reply(client, ascii('Invalid password'), true);
    sessions.set(client, 'online');
    return reply(client, ascii('(credit):'));
  }
  switch (line.toUpperCase()) {
    case 'LS YUXING2': return reply(client, [...filename, 13, 10]);
    case 'LD 公告栏.TXT A': return reply(client, [0x2a, ...documentResponse]);
    case 'EXIT': return reply(client, ascii('Bye'), true);
    default: return reply(client, []);
  }
};
refresh();
