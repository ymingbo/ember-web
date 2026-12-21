const byId = id => document.getElementById(id);
const wsUrl = path => {
  const url = new URL(path, location.href);
  url.protocol = location.protocol === 'https:' ? 'wss:' : 'ws:';
  return url.href;
};
async function json(path, options) {
  const response = await fetch(path, { cache: 'no-store', ...options });
  if (!response.ok) {
    const error = new Error(await response.text());
    error.status = response.status;
    throw error;
  }
  return response.json();
}
async function refresh() {
  try {
    const status = await json('./status');
    byId('status').textContent = `节点在线 · ${status.onlineCount} 人在线`;
    byId('endpoint').value = wsUrl('./ws');
    byId('remote').hidden = false;
    byId('startup-help').hidden = true;
  } catch {
    byId('status').textContent = '暂时无法读取节点状态';
    byId('remote').hidden = true;
    byId('startup-help').hidden = false;
  } finally { setTimeout(refresh, 3000); }
}
refresh();
async function loadBulletin() {
  const heading = byId('bulletin-heading');
  const summary = byId('bulletin-summary');
  try {
    const { text } = await json('./api/bulletin');
    const [title, ...lines] = text.trim().split(/\r?\n/);
    const excerpt = lines.map(line => line.trim()).filter(Boolean).join(' ');
    heading.textContent = title || '站内公告';
    summary.textContent = excerpt.length > 120 ? `${excerpt.slice(0, 120)}…` : excerpt;
  } catch {
    heading.textContent = '暂时无法读取公告';
  }
}
loadBulletin();

async function copyDialAddress() {
  const field = byId('endpoint');
  const status = byId('copy-status');
  try {
    await navigator.clipboard.writeText(field.value);
    status.textContent = '拨号地址已复制';
  } catch {
    field.focus();
    field.select();
    status.textContent = '地址已选中，可手动复制';
  }
}
byId('copy-endpoint').addEventListener('click', copyDialAddress);
byId('endpoint').addEventListener('click', copyDialAddress);

const loginDialog = byId('login-dialog');
let siteName = null;
let sessionRevision = 0;
let sessionBusy = false;
let afterLogin;

function showSiteStatus(message = '') {
  const status = byId('site-status');
  status.textContent = message;
  status.hidden = !message;
}
function updateSiteAccount(name) {
  const changed = name !== siteName;
  if (changed) {
    ++mailRequest;
    stopChat();
    clearChat();
    byId('mail-send').reset();
    byId('mail-messages').replaceChildren();
    mailRoom.hidden = true;
    byId('forum-publish').reset();
    setForumReply(null);
    if (chatDialog.open) showChat(name ? 'retry' : 'login', name ? '请重新连接' : '请先登录复活站');
    if (mailDialog.open) showMailLogin(!name, name ? '请重新打开信箱' : '请先登录复活站');
  }
  siteName = name;
  byId('site-login').hidden = Boolean(name);
  byId('open-register').hidden = Boolean(name);
  byId('site-user').hidden = !name;
  byId('site-user').textContent = name ?? '';
  byId('site-logout').hidden = !name;
  byId('account-name-view').textContent = name ?? '';
  updateForumAuthor();
  if (changed && name) connectChat();
}
async function refreshSiteAccount() {
  const revision = sessionRevision;
  const { name } = await json('./session');
  if (revision === sessionRevision && !sessionBusy) updateSiteAccount(name);
  return siteName;
}
function requestLogin(dialog, next) {
  if (dialog?.open) dialog.close();
  afterLogin = next;
  byId('login-status').textContent = '';
  if (!loginDialog.open) loginDialog.showModal();
}
byId('site-login').addEventListener('click', () => requestLogin());
loginDialog.addEventListener('close', () => {
  if (loginDialog.open) return;
  byId('login-password').value = '';
  afterLogin = undefined;
});
byId('login-form').addEventListener('submit', async event => {
  event.preventDefault();
  if (sessionBusy) return;
  const button = event.submitter;
  const password = byId('login-password');
  const body = { name: byId('login-name').value, password: password.value, remember: byId('login-remember').checked };
  password.value = '';
  button.disabled = true;
  sessionBusy = true;
  ++sessionRevision;
  byId('login-status').textContent = '正在登录…';
  try {
    const { name } = await json('./session', postJson(body));
    updateSiteAccount(name);
    showSiteStatus();
    const next = afterLogin;
    afterLogin = undefined;
    if (loginDialog.open) loginDialog.close();
    next?.();
  } catch (error) { byId('login-status').textContent = error.message; }
  finally { sessionBusy = false; button.disabled = false; }
});
byId('site-logout').addEventListener('click', async event => {
  if (sessionBusy) return;
  const button = event.currentTarget;
  button.disabled = true;
  sessionBusy = true;
  ++sessionRevision;
  try {
    await json('./session', { method: 'DELETE' });
    updateSiteAccount(null);
    showSiteStatus('已退出登录');
  } catch (error) { showSiteStatus(error.message); }
  finally { button.disabled = false; sessionBusy = false; }
});

const accountDialog = byId('account-dialog');
byId('site-user').addEventListener('click', () => {
  byId('password-status').textContent = '';
  byId('delete-status').textContent = '';
  byId('password-form').reset();
  byId('delete-form').reset();
  if (!accountDialog.open) accountDialog.showModal();
});
byId('password-form').addEventListener('submit', async event => {
  event.preventDefault();
  const current = byId('password-current');
  const secret = byId('password-new');
  const confirm = byId('password-confirm');
  if (secret.value !== confirm.value) {
    byId('password-status').textContent = '两次输入的新口令不一致';
    return;
  }
  const button = byId('password-form').querySelector('[type=submit]');
  button.disabled = true;
  try {
    await json('./api/password', { method: 'POST', headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({ current: current.value, password: secret.value }) });
    byId('password-status').textContent = '口令已修改，请记住新口令。';
    current.value = secret.value = confirm.value = '';
  } catch (error) { byId('password-status').textContent = error.message; }
  finally { button.disabled = false; }
});
byId('delete-form').addEventListener('submit', async event => {
  event.preventDefault();
  const button = byId('delete-form').querySelector('[type=submit]');
  button.disabled = true;
  try {
    await json('./api/account', { method: 'DELETE', headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({ password: byId('delete-confirm').value }) });
    accountDialog.close();
    ++sessionRevision;
    updateSiteAccount(null);
    showSiteStatus('账号已注销。账号与邮箱将无法再访问，感谢使用。');
  } catch (error) { byId('delete-status').textContent = error.message; }
  finally { button.disabled = false; }
});

const registerDialog = byId('register-dialog');
const chatDialog = byId('chat-dialog');
byId('open-register').addEventListener('click', () => registerDialog.showModal());
registerDialog.addEventListener('close', () => { byId('register-password').value = ''; });

byId('register').addEventListener('submit', async event => {
  event.preventDefault();
  const button = event.submitter;
  const password = byId('register-password');
  button.disabled = true;
  try {
    const account = await json('./api/register', { method: 'POST', headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({ name: byId('register-name').value, password: password.value }) });
    byId('register-status').textContent = `注册成功。请用 ${account.name} 和您设置的口令登录。`;
    byId('login-name').value = account.name;
    password.value = '';
  } catch (error) { byId('register-status').textContent = error.message; }
  finally { button.disabled = false; }
});
let socket;
let timer;
let pendingMessage;
let reconnect;
let chatOnline = false;
let incomingCaller;
const chatStatus = byId('chat-status');
const room = byId('chat-room');
const peerSelect = byId('peer');
const input = byId('text');
const inbox = byId('inbox');
const chatLogin = byId('chat-login');
const retry = byId('chat-retry');
const receiveOn = byId('chat-receive-on');

function showChat(state, status) {
  chatLogin.hidden = state !== 'login';
  room.hidden = state !== 'online';
  retry.hidden = state !== 'retry';
  chatStatus.textContent = status;
}
function stopChat() {
  const connection = socket;
  socket = undefined;
  connection?.close();
  clearInterval(timer);
  clearTimeout(reconnect);
  timer = reconnect = undefined;
  pendingMessage = undefined;
  chatOnline = false;
}
async function openChat() {
  try {
    const name = await refreshSiteAccount();
    if (!name) showChat('login', '登录后即可加入网上对话');
    else if (!socket) connectChat();
  } catch (error) { showChat('retry', error.message); }
}
function showChatDialog() {
  if (!chatDialog.open) chatDialog.showModal();
  void openChat();
}
byId('open-chat').addEventListener('click', event => {
  event.preventDefault();
  showChatDialog();
});
chatLogin.addEventListener('click', () => requestLogin(chatDialog, showChatDialog));

function showIncomingChat() {
  if (!incomingCaller || !siteName) return;
  if (document.querySelector('dialog[open]:not(#chat-dialog)')) return;
  if (!chatDialog.open) chatDialog.showModal();
  if (!input.value && Array.from(peerSelect.options).some(option => option.value === incomingCaller)) {
    peerSelect.value = incomingCaller;
    updateSendButton();
  }
  incomingCaller = undefined;
}
for (const dialog of document.querySelectorAll('dialog:not(#chat-dialog)')) {
  dialog.addEventListener('close', showIncomingChat);
}

function clearChat() {
  incomingCaller = undefined;
  input.value = '';
  peerSelect.replaceChildren();
  inbox.replaceChildren();
  byId('chat-empty').hidden = false;
}
function appendMessage(name, text, outgoing = false) {
  const nearBottom = inbox.scrollHeight - inbox.scrollTop - inbox.clientHeight < 24;
  const row = document.createElement('div');
  const sender = document.createElement('strong');
  const body = document.createElement('p');
  row.className = outgoing ? 'chat-message chat-message-out' : 'chat-message';
  sender.textContent = name;
  body.textContent = text;
  row.append(sender, body);
  byId('chat-empty').hidden = true;
  inbox.append(row);
  if (inbox.children.length > 100) inbox.firstElementChild.remove();
  if (nearBottom || outgoing) inbox.scrollTop = inbox.scrollHeight;
}
function updateSendButton() {
  byId('send-button').disabled = !peerSelect.value || Boolean(pendingMessage);
}
function updatePeers(peers) {
  const selected = peerSelect.value;
  const available = peers.filter(peer => peer.canReceive);
  const options = available.map(peer => new Option(`${peer.name} · ${peer.kind}`, peer.name));
  const placeholder = new Option(options.length ? '选择收件人' : '暂无可接收消息的用户', '');
  placeholder.disabled = true;
  peerSelect.replaceChildren(placeholder, ...options);
  peerSelect.selectedIndex = options.findIndex(option => option.value === selected) + 1;
  peerSelect.disabled = !options.length;
  const unavailable = peers.length - available.length;
  const status = unavailable ? `${peers.length} 人在线 · ${unavailable} 人暂不支持收信` : `${peers.length} 人在线`;
  byId('peer-status').textContent = status;
  updateSendButton();
}
peerSelect.addEventListener('change', updateSendButton);

function connectChat() {
  if (!siteName || socket) return;
  clearTimeout(reconnect);
  let status = '';
  const connection = new WebSocket(wsUrl('./chat'));
  socket = connection;
  showChat('connecting', '正在连接…');
  connection.onopen = () => connection.send(JSON.stringify({ type: 'resume' }));
  connection.onmessage = ({ data }) => {
    if (connection !== socket) return;
    const message = JSON.parse(data);
    if (message.error) {
      if (chatOnline) {
        pendingMessage = undefined;
        updateSendButton();
        chatStatus.textContent = message.error;
        return;
      }
      stopChat();
      if (message.code === 'sign_in_required') updateSiteAccount(null);
      showChat(message.code === 'sign_in_required' ? 'login' : 'retry', message.error);
      return;
    }
    if (message.sent) {
      if (pendingMessage) {
        appendMessage(`发给 ${pendingMessage.recipient}`, pendingMessage.text, true);
        if (input.value === pendingMessage.text) input.value = '';
        pendingMessage = undefined;
        updateSendButton();
      }
      chatStatus.textContent = status;
      return;
    }
    if (message.peers) {
      if (!chatOnline) {
        chatOnline = true;
        status = `${message.name} 已上线`;
        showChat('online', status);
        timer = setInterval(() => {
          if (connection.readyState === WebSocket.OPEN) connection.send('{}');
        }, 1500);
      }
      receiveOn.value = message.receiveOn;
      updatePeers(message.peers);
      showIncomingChat();
    }
    if (message.messages?.length) {
      for (const item of message.messages) appendMessage(item.name, item.text);
      if (!chatDialog.open) incomingCaller = message.messages.at(-1).name;
      if (connection.readyState === WebSocket.OPEN) connection.send('{}');
      // Open only after the recipient list has caught up with this call.
    }
  };
  connection.onclose = () => {
    if (connection !== socket) return;
    stopChat();
    showChat('retry', '对话已断开，正在重连…');
    scheduleChatReconnect();
  };
}
function scheduleChatReconnect(delay = 3000) {
  clearTimeout(reconnect);
  if (!siteName || socket) return;
  reconnect = setTimeout(async () => {
    try {
      if (await refreshSiteAccount()) connectChat();
    } catch (error) {
      showChat('retry', error.message);
      scheduleChatReconnect(Math.min(delay * 2, 30000));
    }
  }, delay);
}
receiveOn.addEventListener('change', () => {
  if (chatOnline && socket?.readyState === WebSocket.OPEN) {
    socket.send(JSON.stringify({ type: 'receive', on: receiveOn.value }));
  }
});
retry.addEventListener('click', openChat);
byId('send').addEventListener('submit', event => {
  event.preventDefault();
  const to = peerSelect.value;
  if (socket?.readyState !== WebSocket.OPEN || !to || pendingMessage) return;
  pendingMessage = { text: input.value, recipient: peerSelect.options[peerSelect.selectedIndex].text };
  socket.send(JSON.stringify({ type: 'send', to, text: pendingMessage.text }));
  updateSendButton();
});
const forumDialog = byId('forum-dialog');
const forumStatus = byId('forum-status');
let forumReply = null;
let discussion = 'forum';
function setForumReply(post) {
  forumReply = post;
  byId('forum-reply-target').hidden = !post;
  byId('forum-reply-target').textContent = post ? `回复 #${post.id} · ${post.title}` : '';
  byId('forum-new-topic').hidden = !post;
  byId('forum-submit').textContent = post ? '发表回复' : (discussion === 'board' ? '发表留言' : '发表主题');
  if (post) byId('forum-subject').value = /^re:/i.test(post.title) ? post.title : `Re: ${post.title.slice(0, 28)}`;
}
byId('forum-new-topic').addEventListener('click', () => {
  setForumReply(null);
  byId('forum-subject').value = '';
});
async function encodeAttachment(file) {
  if (!file) return undefined;
  if (file.size < 1 || file.size > 1024) throw new Error('附件大小须为 1–1024 字节');
  const bytes = new Uint8Array(await file.arrayBuffer());
  return { name: file.name, data: btoa(String.fromCharCode(...bytes)) };
}

async function refreshForum() {
  const panel = byId('forum-posts');
  const area = discussion;
  const { posts } = await json(`./api/${area}/posts`);
  if (area !== discussion) return;
  panel.replaceChildren(...posts.map(post => {
    const card = document.createElement('details');
    const title = document.createElement('summary');
    title.textContent = `${post.title} · ${post.author}`;
    const body = document.createElement('p');
    body.textContent = post.body;
    card.id = `forum-post-${post.id}`;
    card.append(title, body);
    if (post.attachment_name) {
      const link = document.createElement('a');
      link.href = `./api/${area}/attachment/${post.id}`;
      link.download = post.attachment_name;
      link.textContent = `下载 ${post.attachment_name}（${post.attachment_size} 字节）`;
      const row = document.createElement('p');
      row.append(link);
      card.append(row);
    }
    if (post.reply_to) {
      const related = document.createElement('p');
      related.className = 'muted';
      related.textContent = `回复 #${post.reply_to}`;
      card.append(related);
    }
    const reply = document.createElement('button');
    reply.className = 'btn';
    reply.type = 'button';
    reply.textContent = '回复';
    reply.addEventListener('click', () => {
      const edit = () => {
        if (!forumDialog.open) showForum();
        setForumReply(post);
        byId('forum-body').focus();
      };
      if (siteName) edit();
      else requestLogin(forumDialog, edit);
    });
    card.append(reply);
    return card;
  }));
  if (!posts.length) panel.textContent = area === 'board' ? '还没有留言，来写第一条吧。' : '暂无主题';
}
function updateForumAuthor() {
  byId('forum-publish').hidden = !siteName;
  byId('forum-login').hidden = Boolean(siteName);
  byId('forum-author').textContent = siteName ? `发帖账号 · ${siteName}` : '';
}
function showForum() {
  if (!forumDialog.open) forumDialog.showModal();
  forumStatus.textContent = '';
  refreshForum().catch(error => { forumStatus.textContent = error.message; });
  refreshSiteAccount().catch(error => { forumStatus.textContent = error.message; });
}
function selectDiscussion(area) {
  if (area !== discussion) {
    discussion = area;
    byId('forum-publish').reset();
    byId('forum-posts').replaceChildren();
    setForumReply(null);
  }
  const board = area === 'board';
  byId('forum-world').hidden = !board;
  byId('forum-title').textContent = board ? '裕兴世界 · 留言板' : '时空论坛';
  byId('forum-login').textContent = board ? '登录后留言' : '登录后发帖';
  byId('forum-new-topic').textContent = board ? '另写留言' : '改为发表主题';
  document.querySelector('label[for="forum-subject"]').textContent = board ? '留言标题' : '帖子标题';
  byId('forum-posts').setAttribute('aria-label', board ? '留言' : '帖子');
  showForum();
}
byId('open-board').addEventListener('click', () => {
  byId('world-dialog').close();
  selectDiscussion('board');
});
byId('forum-world').addEventListener('click', () => {
  forumDialog.close();
  byId('open-world').click();
});
byId('forum-refresh').addEventListener('click', () => {
  forumStatus.textContent = '';
  refreshForum().catch(error => { forumStatus.textContent = error.message; });
});
byId('open-forum').addEventListener('click', event => {
  event.preventDefault();
  selectDiscussion('forum');
});
byId('forum-login').addEventListener('click', () => requestLogin(forumDialog, showForum));
byId('forum-publish').addEventListener('submit', async event => {
  event.preventDefault();
  const button = event.submitter;
  button.disabled = true;
  try {
    const area = discussion;
    const draft = { title: byId('forum-subject').value, body: byId('forum-body').value, replyTo: forumReply?.id };
    const revision = sessionRevision;
    draft.attachment = await encodeAttachment(byId('forum-attachment').files[0]);
    if (revision !== sessionRevision || area !== discussion) return;
    await json(`./api/${area}/posts`, postJson(draft));
    if (revision !== sessionRevision || area !== discussion) return;
    byId('forum-attachment').value = '';
    byId('forum-subject').value = '';
    byId('forum-body').value = '';
    forumStatus.textContent = forumReply ? '回复已发表' : (area === 'board' ? '留言已发表' : '主题已发表');
    setForumReply(null);
    await refreshForum();
  } catch (error) {
    if (error.status === 401) updateSiteAccount(null);
    forumStatus.textContent = error.message;
  }
  finally { button.disabled = false; }
});

function openService(name, load) {
  byId(`open-${name}`).addEventListener('click', event => {
    event.preventDefault();
    byId(`${name}-dialog`).showModal();
    load?.();
  });
}

async function serviceText(output, path) {
  output.textContent = '正在读取…';
  try {
    const data = await json(path);
    return data.text;
  } catch (error) {
    output.textContent = error.message;
    return null;
  }
}

const gallery = byId('software-gallery');
const diskList = byId('disk-list');
const diskStatus = byId('disk-status');
let disks = null;
let worldRequest = 0;
let worldSection = 'bulletin';

function renderDisks() {
  if (!disks) return;
  const query = byId('disk-search').value.trim().toLowerCase();
  const category = byId('disk-category').value;
  const machine = byId('disk-machine').value;
  const visible = disks.filter(item => (!category || item.category === category) &&
    (!machine || item.machine === machine) && [item.title, item.filename, item.description]
      .some(value => value?.toLowerCase().includes(query)));
  diskStatus.textContent = visible.length ? `共 ${visible.length} 款软件` :
    disks.length ? '没有匹配的软件，请调整筛选条件。' : '暂无已发布的软件。';
  diskList.replaceChildren(...visible.map(item => {
    const card = byId('disk-template').content.firstElementChild.cloneNode(true);
    card.querySelector('h3').textContent = item.title;
    card.querySelector('strong').textContent = `${item.category} · ${item.machine}`;
    card.querySelector('p').textContent = item.description;
    card.querySelector('.muted').textContent = `${item.filename} · ${item.size.toLocaleString('zh-CN')} 字节`;
    card.querySelector('code').textContent = item.sha256;
    const link = card.querySelector('a');
    link.href = `./api/software/${item.id}/image`;
    link.download = item.filename;
    link.setAttribute('aria-label', `下载镜像 · ${item.title}`);
    return card;
  }));
}
gallery.addEventListener('input', renderDisks);
byId('disk-retry').addEventListener('click', readWorld);

async function readWorld() {
  const serial = ++worldRequest;
  const section = worldSection;
  const output = byId('world-text');
  const software = section === 'software';
  output.hidden = software;
  gallery.hidden = !software;
  disks = null;
  diskList.replaceChildren();
  byId('disk-retry').hidden = true;
  if (!software) {
    output.textContent = '正在读取…';
    try {
      const { text } = await json(`./api/documents/${section}`);
      if (serial === worldRequest) output.textContent = text;
    } catch (error) {
      if (serial === worldRequest) output.textContent = error.message;
    }
    return;
  }
  diskStatus.textContent = '正在读取软件目录…';
  try {
    const { items } = await json('./api/software');
    if (serial !== worldRequest) return;
    disks = items.filter(item => item.published && Number.isSafeInteger(item.id) && item.id > 0);
    renderDisks();
  } catch (error) {
    if (serial !== worldRequest) return;
    diskStatus.textContent = error.message;
    byId('disk-retry').hidden = false;
  }
}
openService('world', readWorld);
byId('world-nav').addEventListener('click', event => {
  const item = event.target.closest('button[data-section]');
  if (!item) return;
  worldSection = item.dataset.section;
  for (const button of byId('world-nav').querySelectorAll('[data-section]')) {
    button.setAttribute('aria-pressed', String(button === item));
  }
  void readWorld();
});
openService('stock', async () => {
  const output = byId('stock-text');
  const text = await serviceText(output, './api/stock');
  if (text !== null) output.textContent = text;
});

const postJson = body => ({ method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) });
openService('internet', () => {
  if (internetIndex < 0 && !readingInternet) void openInternetPage(internetAddress.value);
});
const internetForm = byId('internet-form');
const internetAddress = byId('internet-url');
const internetStatus = byId('internet-status');
const internetText = byId('internet-text');
const internetLinks = byId('internet-links');
const internetBack = byId('internet-back');
const internetForward = byId('internet-forward');
const internetHome = byId('internet-home');
const internetSubmit = internetForm.querySelector('button[type="submit"]');
const internetHistory = [];
let internetIndex = -1;
let readingInternet = false;

function updateInternetControls() {
  internetBack.disabled = readingInternet || internetIndex <= 0;
  internetForward.disabled = readingInternet || internetIndex >= internetHistory.length - 1;
  internetHome.disabled = internetSubmit.disabled = readingInternet;
}
function showInternetPage(page) {
  internetAddress.value = page.url;
  internetStatus.textContent = '';
  internetText.textContent = page.lines.join('\n') || '此页没有可显示的文字。';
  byId('internet-content').hidden = false;
  byId('internet-related').hidden = !page.links.length;
  internetLinks.replaceChildren(...page.links.map(([label, url]) => {
    const item = document.createElement('li');
    const link = document.createElement('button');
    link.type = 'button';
    link.textContent = label;
    link.addEventListener('click', () => void openInternetPage(url));
    item.append(link);
    return item;
  }));
  updateInternetControls();
}
async function openInternetPage(url) {
  if (readingInternet) return;
  readingInternet = true;
  updateInternetControls();
  internetStatus.textContent = '正在读取网页…';
  try {
    const page = await json('./api/text-browser', postJson({ url: url.trim() }));
    internetHistory.splice(internetIndex + 1, internetHistory.length, page);
    if (internetHistory.length > 9) internetHistory.shift();
    internetIndex = internetHistory.length - 1;
    showInternetPage(page);
  } catch (error) {
    internetStatus.textContent = error.message;
  } finally {
    readingInternet = false;
    updateInternetControls();
  }
}
internetForm.addEventListener('submit', event => {
  event.preventDefault();
  void openInternetPage(internetAddress.value);
});
internetHome.addEventListener('click', () => void openInternetPage('http://revival.local/'));
internetBack.addEventListener('click', () => showInternetPage(internetHistory[--internetIndex]));
internetForward.addEventListener('click', () => showInternetPage(internetHistory[++internetIndex]));

const mailDialog = byId('mail-dialog');
const mailLogin = byId('mail-login');
const mailRoom = byId('mail-room');
const mailStatus = byId('mail-status');
let mailRequest = 0;
function renderMail(messages, sent) {
  const items = byId('mail-messages');
  items.replaceChildren();
  if (!messages.length) items.textContent = sent ? '暂无已发送邮件' : '收件箱为空';
  for (const message of messages) {
    const entry = document.createElement('details');
    const title = document.createElement('summary');
    title.textContent = `${message.subject} · ${sent ? '发给 ' + message.recipient_name : message.sender_name}`;
    const date = document.createElement('small');
    date.textContent = `${message.created} UTC`;
    if (sent) {
      date.textContent += message.opened_at ? ` · 收件人已打开（${message.opened_at} UTC）` : ' · 尚无打开记录';
    } else if (!message.opened_at) {
      let recording = false;
      let recorded = false;
      entry.addEventListener('toggle', async () => {
        if (recorded || recording || !entry.open || !entry.isConnected) return;
        recording = true;
        try {
          await json('./api/mail/open', postJson({ id: message.id }));
          recorded = true;
        } catch (error) {
          if (entry.isConnected) mailStatus.textContent = error.message;
        } finally { recording = false; }
      });
    }
    const body = document.createElement('p');
    body.textContent = message.body;
    entry.append(title, date, body);
    if (message.attachment_name) {
      const link = document.createElement('a');
      link.href = `./api/mail/attachment/${message.id}`;
      link.download = message.attachment_name;
      link.textContent = `下载 ${message.attachment_name}（${message.attachment_size} 字节）`;
      entry.append(link);
    }
    items.append(entry);
  }
}
function showMailLogin(show, status) {
  mailLogin.hidden = !show;
  mailRoom.hidden = true;
  mailStatus.textContent = status;
}
async function readMail(folder = 'inbox') {
  const request = ++mailRequest;
  showMailLogin(false, '正在读取信箱…');
  try {
    const { name, messages } = await json(`./api/mail/${folder}`, postJson({}));
    if (request !== mailRequest) return;
    mailLogin.hidden = true;
    mailRoom.hidden = false;
    mailStatus.textContent = `${name} · ${folder === 'inbox' ? '收件箱' : '已发送'}`;
    byId('mail-inbox').setAttribute('aria-pressed', String(folder === 'inbox'));
    byId('mail-sent').setAttribute('aria-pressed', String(folder === 'sent'));
    renderMail(messages, folder === 'sent');
  } catch (error) {
    if (request !== mailRequest) return;
    if (error.status === 401) updateSiteAccount(null);
    showMailLogin(error.status === 401, error.message);
  }
}
async function showMail() {
  if (!mailDialog.open) mailDialog.showModal();
  showMailLogin(false, '正在读取信箱…');
  try {
    const name = await refreshSiteAccount();
    if (!mailDialog.open) return;
    if (name) void readMail();
    else showMailLogin(true, '登录后可查看自己的邮件');
  } catch (error) {
    if (mailDialog.open) showMailLogin(false, error.message);
  }
}
byId('open-mail').addEventListener('click', event => {
  event.preventDefault();
  void showMail();
});
mailLogin.addEventListener('click', () => requestLogin(mailDialog, showMail));
mailDialog.addEventListener('close', () => {
  if (mailDialog.open) return;
  ++mailRequest;
  byId('mail-send').reset();
  byId('mail-messages').replaceChildren();
  mailRoom.hidden = true;
});
byId('mail-inbox').addEventListener('click', () => readMail('inbox'));
byId('mail-sent').addEventListener('click', () => readMail('sent'));
byId('mail-send').addEventListener('submit', async event => {
  event.preventDefault();
  const button = event.submitter;
  const request = mailRequest;
  button.disabled = true;
  try {
    const attachment = await encodeAttachment(byId('mail-attachment').files[0]);
    if (request !== mailRequest) return;
    await json('./api/mail/send', postJson({
      to: byId('mail-to').value, subject: byId('mail-subject').value, body: byId('mail-body').value, attachment }));
    if (request !== mailRequest) return;
    event.target.reset();
    await readMail('sent');
  } catch (error) {
    if (request !== mailRequest) return;
    if (error.status === 401) updateSiteAccount(null);
    mailStatus.textContent = error.message;
  } finally { button.disabled = false; }
});

window.addEventListener('online', () => { if (siteName && !socket) connectChat(); });
refreshSiteAccount().catch(error => showSiteStatus(error.message));
