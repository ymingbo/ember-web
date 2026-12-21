const byId = id => document.getElementById(id);
const TOKEN_STORE = 'ihw-admin-token';
let token = '';
try { token = sessionStorage.getItem(TOKEN_STORE) || ''; } catch { /* storage 不可用则按未登录 */ }

function saveToken(value) {
  token = value;
  try {
    if (value) sessionStorage.setItem(TOKEN_STORE, value);
    else sessionStorage.removeItem(TOKEN_STORE);
  } catch { /* storage 不可用时凭据只留在页面内存 */ }
}

async function request(path, method = 'GET', body) {
  const multipart = body instanceof FormData;
  const response = await fetch(path, {
    method, cache: 'no-store',
    headers: { Authorization: `Bearer ${token}`, ...(body && !multipart && { 'Content-Type': 'application/json' }) },
    body: multipart ? body : JSON.stringify(body),
  });
  if (!response.ok) throw new Error(await response.text());
  return response.status === 204 ? null : response.json();
}

function setStatus(id, text = '', tone = '') {
  const status = byId(id);
  status.dataset.tone = tone;
  if (status.textContent !== text) status.textContent = text;
}

const accountForm = byId('account');
const accountList = byId('accounts');
const accountSearch = byId('account-search');
let accounts = [];
let persistent = false;
let selected = null;
let editorTrigger = null;
let accountsBusy = false;

function updateAccountSelection() {
  for (const row of accountList.querySelectorAll('.account-row')) {
    row.setAttribute('aria-pressed', String(!accountForm.hidden && row.dataset.name === selected?.name));
  }
}

function updateAccountControls() {
  byId('add').disabled = accountsBusy || !persistent;
  byId('refresh').disabled = accountsBusy;
  accountList.inert = accountsBusy;
  accountSearch.disabled = accountsBusy;
  const online = !!selected?.online;
  byId('name').readOnly = accountsBusy || online;
  byId('password').readOnly = accountsBusy || online;
  accountForm.querySelector('button[type="submit"]').disabled = accountsBusy || online;
  byId('delete').disabled = accountsBusy || online;
  byId('cancel').disabled = accountsBusy;
}

function edit(account, trigger) {
  selected = account;
  editorTrigger = trigger;
  accountForm.hidden = false;
  byId('account-title').textContent = account ? `编辑账号 · ${account.name}` : '新增账号';
  byId('name').value = account?.name ?? '';
  byId('password').value = '';
  byId('password').required = !account;
  byId('delete').hidden = !account;
  byId('account-help').textContent = account?.online ? '此账号在线，请先下线。' :
    account ? '新口令留空时保留当前口令。' : '用户名 1–14 位，口令 8–14 位，均使用英文字母或数字。';
  setStatus('account-status');
  updateAccountSelection();
  updateAccountControls();
  byId('name').focus();
}

function closeEditor() {
  selected = null;
  editorTrigger = null;
  accountForm.hidden = true;
  byId('password').value = '';
  updateAccountSelection();
}

function renderAccounts() {
  const query = accountSearch.value.trim().toLowerCase();
  const visible = accounts.filter(account => account.name.toLowerCase().includes(query));
  byId('account-filter').hidden = accounts.length === 0;
  byId('account-count').textContent = query ? `${visible.length} / ${accounts.length} 个` : `${accounts.length} 个`;
  accountList.replaceChildren(...visible.map(account => {
    const button = document.createElement('button');
    button.type = 'button';
    button.className = 'account-row';
    button.dataset.name = account.name;
    button.setAttribute('aria-controls', 'account');
    const name = document.createElement('span');
    name.className = 'account-name';
    name.textContent = account.name;
    const state = document.createElement('span');
    state.className = account.online ? 'account-state online' : 'account-state help';
    state.textContent = account.online ? '在线' : '离线';
    button.append(name, state);
    button.addEventListener('click', () => edit(account, button));
    return button;
  }));
  if (!visible.length) {
    const empty = document.createElement('p');
    empty.className = 'help';
    empty.textContent = accounts.length ? '没有匹配的账号。' :
      persistent ? '还没有注册账号。' : '服务端未配置账号存储目录。';
    accountList.append(empty);
  }
  updateAccountSelection();
}

async function loadAccounts() {
  ({ accounts, persistent } = await request('./api/admin/accounts'));
  if (!accounts.length) accountSearch.value = '';
  renderAccounts();
  updateAccountControls();
}

async function refreshSessions() {
  try {
    const { sessions } = await request('./api/admin/sessions');
    byId('sessions').replaceChildren(...sessions.map(session => {
      const row = document.createElement('tr');
      for (const value of [session.name, session.kind, new Date(session.signedInAt).toLocaleString()]) {
        row.insertCell().textContent = value;
      }
      return row;
    }));
    byId('session-table').hidden = sessions.length === 0;
    setStatus('session-status', sessions.length ? `${sessions.length} 个账号在线` : '当前没有在线会话。');
  } catch (error) {
    byId('sessions').replaceChildren();
    byId('session-table').hidden = true;
    setStatus('session-status', error.message, 'error');
  } finally {
    if (token) setTimeout(refreshSessions, 3000);
  }
}

const documentSelect = byId('document');
const bulletin = byId('bulletin');
const save = byId('save');
let loadSequence = 0;
async function loadDocument() {
  const serial = ++loadSequence;
  const key = documentSelect.value;
  save.disabled = true;
  bulletin.readOnly = true;
  bulletin.value = '';
  setStatus('save-status', '正在读取栏目…');
  try {
    const { text } = await request(`./api/documents/${key}`);
    if (serial !== loadSequence) return;
    bulletin.value = text;
    bulletin.readOnly = false;
    save.disabled = false;
    setStatus('save-status');
  } catch (error) {
    if (serial === loadSequence) setStatus('save-status', error.message, 'error');
  }
}

documentSelect.addEventListener('change', loadDocument);
save.addEventListener('click', async () => {
  save.disabled = true;
  documentSelect.disabled = true;
  setStatus('save-status', '正在保存栏目…');
  try {
    await request(`./api/documents/${documentSelect.value}`, 'PUT', { text: bulletin.value });
    setStatus('save-status', '栏目已保存', 'success');
  } catch (error) {
    setStatus('save-status', error.message, 'error');
  } finally {
    documentSelect.disabled = false;
    save.disabled = false;
  }
});

byId('login').addEventListener('submit', async event => {
  event.preventDefault();
  const button = event.submitter;
  button.disabled = true;
  token = byId('admin').value;
  setStatus('auth-status', '正在验证密钥…');
  try {
    await loadAccounts();
    saveToken(token);
    byId('login').hidden = true;
    byId('logout').hidden = false;
    byId('manage').hidden = false;
    setStatus('auth-status');
    byId('title').focus();
    loadDocument();
    loadSoftware();
    refreshSessions();
  } catch (error) {
    token = '';
    setStatus('auth-status', error.message, 'error');
    byId('admin').focus();
  } finally {
    button.disabled = false;
    byId('admin').value = '';
  }
});
byId('logout').addEventListener('click', () => { saveToken(''); location.reload(); });

/* ---- 刷新/重开页面时凭据还在 sessionStorage：静默验证并直接进入管理 ----
   验证失败（密钥已改、过期语义）则清掉凭据回到登录表单。 */
if (token) {
  (async () => {
    try {
      await request('./api/admin/sessions');
      byId('login').hidden = true;
      byId('logout').hidden = false;
      byId('manage').hidden = false;
      await loadAccounts();
      loadDocument();
      loadSoftware();
      refreshSessions();
    } catch {
      saveToken('');
      setStatus('auth-status', '上一次的管理登录已失效，请重新输入密钥。', 'error');
    }
  })();
}
byId('add').addEventListener('click', event => edit(null, event.currentTarget));
accountSearch.addEventListener('input', renderAccounts);
byId('cancel').addEventListener('click', () => {
  const trigger = editorTrigger;
  closeEditor();
  setStatus('account-status');
  (trigger?.isConnected ? trigger : accountSearch).focus();
});
byId('refresh').addEventListener('click', async () => {
  accountsBusy = true;
  closeEditor();
  updateAccountControls();
  setStatus('account-status', '正在刷新账号…');
  try {
    await loadAccounts();
    setStatus('account-status');
  } catch (error) {
    setStatus('account-status', error.message, 'error');
  } finally {
    accountsBusy = false;
    updateAccountControls();
  }
});

async function mutate(method, body) {
  if (accountsBusy || selected?.online) return;
  const path = './api/admin/accounts' + (selected ? `/${encodeURIComponent(selected.name)}` : '');
  const success = method === 'DELETE' ? '账号已删除' : '账号已保存';
  accountsBusy = true;
  updateAccountControls();
  setStatus('account-status', method === 'DELETE' ? '正在删除账号…' : '正在保存账号…');
  try {
    await request(path, method, body);
  } catch (error) {
    setStatus('account-status', error.message, 'error');
    accountsBusy = false;
    updateAccountControls();
    return;
  }
  closeEditor();
  try {
    await loadAccounts();
    setStatus('account-status', success, 'success');
  } catch (error) {
    setStatus('account-status', `${success}。刷新列表失败：${error.message}`, 'error');
  } finally {
    accountsBusy = false;
    updateAccountControls();
    (byId('account-filter').hidden ? byId('refresh') : accountSearch).focus();
  }
}
accountForm.addEventListener('submit', event => {
  event.preventDefault();
  const password = byId('password').value;
  mutate(selected ? 'PATCH' : 'POST', { name: byId('name').value, ...(password && { password }) });
});
byId('delete').addEventListener('click', () => {
  if (selected && window.confirm(`确定删除注册账号 ${selected.name}？`)) mutate('DELETE');
});

const softwarePath = './api/admin/software';
const softwarePanel = byId('tab-software');
const softwareForm = byId('software-editor');
const softwareList = byId('software-list');
const softwareTitle = byId('software-title');
const softwareFile = byId('software-file');
let softwareItems = [];
let editingId = null;

for (const [key, values] of Object.entries({
  category: ['系统', '办公', '学习', '工具', '游戏', '其他'],
  machine: ['裕兴通用', '裕兴F型', '裕兴D型', '裕兴C型', '裕兴98型'],
})) {
  for (const value of values) {
    byId(`software-${key}`).add(new Option(value, value));
    byId(`software-filter-${key}`).add(new Option(value, value));
  }
}

// Browser decoders alias GB2312 to GBK. Include only assigned GB2312 cells.
function gb2312Characters() {
  const bytes = [];
  const symbols = [
    [0xa1, 0xfe], [0xb1, 0xe2, 0xe5, 0xee, 0xf1, 0xfc], [0xa1, 0xfe],
    [0xa1, 0xf3], [0xa1, 0xf6], [0xa1, 0xb8, 0xc1, 0xd8],
    [0xa1, 0xc1, 0xd1, 0xf1], [0xa1, 0xba, 0xc5, 0xe9], [0xa4, 0xef],
  ];
  symbols.forEach((ranges, row) => {
    for (let i = 0; i < ranges.length; i += 2) {
      for (let col = ranges[i]; col <= ranges[i + 1]; col++) bytes.push(0xa1 + row, col);
    }
  });
  for (let row = 0xb0; row <= 0xf7; row++) {
    for (let col = 0xa1; col <= (row === 0xd7 ? 0xf9 : 0xfe); col++) bytes.push(row, col);
  }
  const text = new TextDecoder('gbk').decode(new Uint8Array(bytes));
  return new Set(text.replace('·', '・').replace('—', '―'));
}
const gbCharacters = gb2312Characters();
function checkSoftwareTitle() {
  let bytes = 0;
  for (const char of softwareTitle.value.trim()) {
    if (char.codePointAt(0) < 128) bytes++;
    else if (gbCharacters.has(char)) bytes += 2;
    else {
      setStatus('software-bytes', '标题含有 GB2312 不支持的字符。', 'error');
      return false;
    }
  }
  setStatus('software-bytes', `GB2312 · ${bytes} / 20 字节`, bytes > 20 ? 'error' : '');
  return bytes > 0 && bytes <= 20;
}
softwareTitle.addEventListener('input', checkSoftwareTitle);

function showSoftwareEditor(item) {
  softwareForm.reset();
  editingId = item?.id ?? null;
  byId('software-mode').textContent = item ? `编辑软件 · ${item.filename}` : '上传软件';
  byId('software-image').hidden = !!item;
  softwareFile.required = !item;
  if (item) {
    for (const key of ['title', 'category', 'machine', 'description']) byId(`software-${key}`).value = item[key];
    byId('software-published').checked = item.published;
  }
  checkSoftwareTitle();
  setStatus('software-status');
  softwareForm.hidden = false;
  byId('software-add').disabled = true;
  softwareList.inert = true;
  (item ? softwareTitle : softwareFile).focus();
}
function closeSoftwareEditor() {
  softwareForm.reset();
  softwareForm.hidden = true;
  editingId = null;
  softwareList.inert = false;
  byId('software-add').disabled = false;
  setStatus('software-status');
}
function renderSoftware() {
  const query = byId('software-search').value.trim().toLowerCase();
  const category = byId('software-filter-category').value;
  const machine = byId('software-filter-machine').value;
  const state = byId('software-filter-state').value;
  const visible = softwareItems.filter(item => (!category || item.category === category) &&
    (!machine || item.machine === machine) && (!state || String(item.published) === state) &&
    [item.title, item.filename, item.description].some(value => value?.toLowerCase().includes(query)));
  setStatus('software-count', visible.length ? `${visible.length} / ${softwareItems.length} 款软件` :
    softwareItems.length ? '没有匹配的软件。' : '尚未上传软件。');
  softwareList.replaceChildren(...visible.map(item => {
    const row = document.createElement('div');
    row.className = item.published ? 'software-row live' : 'software-row';
    const info = document.createElement('div');
    const title = document.createElement('strong');
    title.textContent = item.title;
    const details = document.createElement('p');
    details.className = 'help';
    details.textContent = `${item.published ? '已发布' : '未发布'} · ${item.category} · ${item.machine} · ${item.filename}`;
    info.append(title, details);
    const editButton = document.createElement('button');
    editButton.textContent = '编辑';
    editButton.addEventListener('click', () => showSoftwareEditor(item));
    const toggle = document.createElement('button');
    toggle.textContent = item.published ? '取消发布' : '发布';
    toggle.addEventListener('click', () => saveSoftware(item.id, { published: !item.published }));
    const actions = document.createElement('div');
    actions.className = 'actions';
    actions.append(editButton, toggle);
    row.append(info, actions);
    return row;
  }));
}
async function loadSoftware(success = '') {
  softwarePanel.inert = true;
  setStatus('software-status', '正在读取软件列表…');
  try {
    const { items } = await request(softwarePath);
    softwareItems = items.filter(item => Number.isSafeInteger(item.id) && item.id > 0);
    renderSoftware();
    setStatus('software-status', success, 'success');
  } catch (error) {
    softwareList.replaceChildren();
    softwareItems = [];
    setStatus('software-count');
    setStatus('software-status', `${success}列表读取失败：${error.message}`, 'error');
  } finally {
    softwarePanel.inert = false;
  }
}
async function saveSoftware(id, body) {
  softwarePanel.inert = true;
  setStatus('software-status', id ? '正在保存…' : '正在上传镜像…');
  try {
    await request(id ? `${softwarePath}/${id}` : softwarePath, id ? 'PATCH' : 'POST', body);
  } catch (error) {
    softwarePanel.inert = false;
    setStatus('software-status', error.message, 'error');
    return;
  }
  closeSoftwareEditor();
  await loadSoftware(id ? '软件已保存。' : '软件已上传。');
}
byId('software-refresh').addEventListener('click', () => loadSoftware());
byId('software-add').addEventListener('click', () => showSoftwareEditor(null));
byId('software-cancel').addEventListener('click', closeSoftwareEditor);
softwarePanel.querySelector('.software-filters').addEventListener('input', renderSoftware);
softwareForm.addEventListener('submit', event => {
  event.preventDefault();
  if (!checkSoftwareTitle()) {
    setStatus('software-status', '请输入 1–20 字节的 GB2312 标题。', 'error');
    softwareTitle.focus();
    return;
  }
  const metadata = {
    title: softwareTitle.value.trim(), category: byId('software-category').value,
    machine: byId('software-machine').value, description: byId('software-description').value,
    published: byId('software-published').checked,
  };
  if (editingId) return saveSoftware(editingId, metadata);
  const file = softwareFile.files[0];
  if (!file || !/\.(img|ima)$/i.test(file.name) || file.size !== 1474560) {
    setStatus('software-status', '请选择大小为 1,474,560 字节的 .img 或 .ima 镜像。', 'error');
    return;
  }
  const body = new FormData();
  body.append('file', file);
  for (const [key, value] of Object.entries(metadata)) body.append(key, String(value));
  saveSoftware(null, body);
});

/* ---- 版面切换（v3.4：会话移至侧栏，主区三个版面 tab 切换） ---- */
const tabButtons = Array.from(document.querySelectorAll('.tab'));
const tabSections = {
  'tab-accounts': byId('tab-accounts'),
  'tab-documents': byId('tab-documents'),
  'tab-software': byId('tab-software'),
};
tabButtons.forEach(button => button.addEventListener('click', () => {
  for (const btn of tabButtons) btn.setAttribute('aria-selected', String(btn === button));
  for (const [key, el] of Object.entries(tabSections)) el.hidden = key !== button.dataset.tab;
}));
