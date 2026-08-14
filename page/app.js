'use strict';

/* ============================================================
   SChat 前端逻辑
   所有用户内容一律用 textContent / DOM API 渲染, 禁止 innerHTML 注入
   ============================================================ */

const $ = (s) => document.querySelector(s);

const state = {
  token: localStorage.getItem('schat_token') || null,
  nick: localStorage.getItem('schat_nick') || null,
  admin: false,
  ws: null,
  online: [],
  server: { name: '', port: 0 },
  images: [],            // 待发送的图片块 [{id,name}]
  sending: new Map(),    // mid -> {el, timer, done}
  activeUpload: null,    // 当前展示的上传任务 {xhr,name,file,total}
  wsRetry: 0,
  annEditId: null,
  connected: false,
  booting: true,
};

const IMG_EXTS = ['png', 'jpg', 'jpeg', 'webp', 'gif', 'ico'];
const FILE_EXTS = [
  'zip', '7z', 'rar', 'tar', 'gz', 'exe', 'msi', 'apk',
  'doc', 'docx', 'xls', 'xlsx', 'ppt', 'pptx', 'pdf', 'txt', 'md', 'csv', 'json', 'xml', 'epub', 'rtf', 'odt', 'ods', 'odp',
  'mp4', 'avi', 'mkv', 'mov', 'wmv', 'flv', 'webm', 'm4v', 'ts', '3gp',
  'mp3', 'wav', 'flac', 'm4a', 'aac', 'ogg', 'opus', 'wma',
];
const MAX_IMG = 10 * 1024 * 1024;
const MAX_FILE = 512 * 1024 * 1024;

/* ---------------- 工具 ---------------- */

function escapeHtml(s) {
  return String(s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
}

function randHex(n) {
  const b = new Uint8Array(n);
  crypto.getRandomValues(b);
  return Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');
}

function extOf(name) {
  const p = String(name).lastIndexOf('.');
  return p < 0 ? '' : name.slice(p + 1).toLowerCase();
}

function fmtSize(n) {
  if (n < 1024) return n + ' B';
  if (n < 1048576) return (n / 1024).toFixed(1) + ' KB';
  if (n < 1073741824) return (n / 1048576).toFixed(1) + ' MB';
  return (n / 1073741824).toFixed(2) + ' GB';
}

function fmtTime(ts) {
  const d = new Date(ts * 1000);
  const now = new Date();
  const pad = (x) => String(x).padStart(2, '0');
  const hm = pad(d.getHours()) + ':' + pad(d.getMinutes());
  if (d.toDateString() === now.toDateString()) return hm;
  return d.getFullYear() + '-' + pad(d.getMonth() + 1) + '-' + pad(d.getDate()) + ' ' + hm;
}

function avatarColor(name) {
  let h = 0;
  for (let i = 0; i < name.length; i++) h = (h * 31 + name.charCodeAt(i)) >>> 0;
  return 'hsl(' + (h % 360) + ' 45% 50%)';
}

function toast(msg, type) {
  const el = document.createElement('div');
  el.className = 'toast pointer-events-auto flex items-center gap-2 rounded-lg border border-line/60 bg-panel px-3.5 py-2 text-sm shadow-[inset_0_1px_0_rgba(255,255,255,0.04)]';
  const ic = document.createElement('i');
  ic.dataset.lucide = type === 'error' ? 'alert-triangle' : type === 'ok' ? 'check-circle-2' : 'info';
  ic.className = 'h-4 w-4 ' + (type === 'error' ? 'text-danger' : type === 'ok' ? 'text-ok' : 'text-accent');
  el.appendChild(ic);
  const span = document.createElement('span');
  span.textContent = msg;
  el.appendChild(span);
  $('#toast-wrap').appendChild(el);
  lucide.createIcons();
  setTimeout(() => {
    el.style.transition = 'all 0.25s ease-out';
    el.style.opacity = '0';
    el.style.transform = 'translateY(-6px)';
    setTimeout(() => el.remove(), 260);
  }, 3200);
}

async function api(path, opts) {
  const headers = Object.assign({ 'X-Auth-Token': state.token }, (opts || {}).headers || {});
  if (opts && opts.body && !(opts.body instanceof FormData)) headers['Content-Type'] = 'application/json';
  const resp = await fetch(path, Object.assign({}, opts, { headers }));
  let j = null;
  try { j = await resp.json(); } catch (e) { /* not json */ }
  if (!resp.ok || !j || j.ok === false) {
    const err = new Error((j && j.err) || ('HTTP ' + resp.status));
    err.status = resp.status;
    err.body = j;
    throw err;
  }
  return j;
}

/* ---------------- 登录 ---------------- */

function showLogin() {
  $('#chat-view').classList.add('hidden');
  $('#login-view').classList.remove('hidden');
  $('#login-view').classList.add('flex');
  $('#nick-input').value = state.nick || '';
  $('#pass-input').value = '';
  $('#login-err').classList.add('hidden');
  onNickInput();
  lucide.createIcons();
}

function showChat() {
  $('#login-view').classList.add('hidden');
  $('#login-view').classList.remove('flex');
  $('#chat-view').classList.remove('hidden');
  $('#chat-view').classList.add('flex');
  $('#title-text').textContent = 'SChat - ' + state.nick + (state.admin ? ' (管理员)' : '');
  $('#msg-input').focus();
  lucide.createIcons();
}

function onNickInput() {
  const v = $('#nick-input').value.trim().toLowerCase();
  $('#pass-wrap').classList.toggle('hidden', v !== 'admin');
}

async function doLogin() {
  const nick = $('#nick-input').value.trim();
  if (!nick) { showLoginErr('请输入昵称'); return; }
  const body = { nick };
  if (nick.toLowerCase() === 'admin') {
    const pass = $('#pass-input').value;
    if (!pass) { showLoginErr('请输入服主密码'); return; }
    body.pass = pass;
  }
  const btn = $('#login-btn');
  btn.disabled = true;
  try {
    const j = await api('/api/login', { method: 'POST', body: JSON.stringify(body) });
    state.token = j.token;
    state.nick = j.nick;
    state.admin = !!j.admin;
    state.server = j.server || { name: '', port: 0 };
    state.online = j.online || [];
    localStorage.setItem('schat_token', state.token);
    localStorage.setItem('schat_nick', state.nick);
    showChat();
    if (j.recent && j.recent.length) { state.images = []; j.recent.forEach((m) => renderMessage(m, true, true)); }
    scrollToBottom();
    connectWs();
  } catch (e) {
    showLoginErr(e.message);
  } finally {
    btn.disabled = false;
  }
}

function showLoginErr(msg) {
  const el = $('#login-err');
  el.textContent = msg;
  el.classList.remove('hidden');
}

async function resumeSession() {
  if (!state.token) return false;
  try {
    const j = await api('/api/login', { method: 'POST', body: JSON.stringify({ token: state.token }) });
    state.token = j.token;
    state.nick = j.nick;
    state.admin = !!j.admin;
    state.server = j.server || { name: '', port: 0 };
    localStorage.setItem('schat_token', state.token);
    localStorage.setItem('schat_nick', state.nick);
    return true;
  } catch (e) {
    localStorage.removeItem('schat_token');
    localStorage.removeItem('schat_nick');
    state.token = null;
    return false;
  }
}

async function logout() {
  try { await api('/api/logout', { method: 'POST', body: '{}' }); } catch (e) { /* ignore */ }
  if (state.ws) { try { state.ws.close(); } catch (e) {} }
  localStorage.removeItem('schat_token');
  localStorage.removeItem('schat_nick');
  state.token = null;
  state.online = [];
  $('#msg-list').innerHTML = '';
  state.images = [];
  showLogin();
}

/* ---------------- WebSocket ---------------- */

function connectWs() {
  if (state.ws) { try { state.ws.onclose = null; state.ws.close(); } catch (e) {} }
  const proto = location.protocol === 'https:' ? 'wss' : 'ws';
  let ws;
  try {
    ws = new WebSocket(proto + '://' + location.host + '/ws?token=' + encodeURIComponent(state.token));
  } catch (e) {
    scheduleReconnect();
    return;
  }
  state.ws = ws;

  ws.onopen = () => {
    state.wsRetry = 0;
    state.connected = true;
  };

  ws.onmessage = (ev) => {
    if (state.ws !== ws) return; // stale connection
    let j;
    try { j = JSON.parse(ev.data); } catch (e) { return; }
    if (!j || !j.op) return;
    switch (j.op) {
      case 'snap':
        state.server = j.server || state.server;
        $('#info-server-name').textContent = state.server.name || 'SChat';
        $('#info-server-port').textContent = String(state.server.port || '');
        $('#info-server-url').textContent = location.host;
        state.online = j.online || [];
        renderInfoUsers();
        break;
      case 'users':
        state.online = j.online || [];
        renderInfoUsers();
        break;
      case 'msg':
      case 'file':
        renderMessage(j, true, false);
        notifyIncoming();
        break;
      case 'sys':
        renderSystem(j.text || '');
        break;
      case 'ack':
        markSent(j.mid);
        break;
      case 'anns':
        if (!$('#ann-modal').classList.contains('hidden')) loadAnnouncements();
        else checkAnnouncements();
        break;
      case 'ping':
        sendWs({ op: 'ping' });
        break;
      case 'pong':
        break;
      case 'kick':
        toast('你已被登出', 'error');
        logout();
        break;
      case 'err':
        toast(j.msg || '错误', 'error');
        markFailed();
        break;
    }
  };

  ws.onclose = () => {
    if (state.ws !== ws) return; // replaced by a newer connection
    state.connected = false;
    state.online = [];
    renderInfoUsers();
    if (state.token) scheduleReconnect();
  };

  ws.onerror = () => {};
}

function scheduleReconnect() {
  if (state.wsRetry >= 5) {
    toast('连接已断开, 请重新登录', 'error');
    logout();
    return;
  }
  state.wsRetry++;
  setTimeout(() => {
    if (state.token) {
      resumeSession().then((ok) => {
        if (ok) { state.wsRetry = 0; connectWs(); }
        else { toast('会话已失效, 请重新登录', 'error'); logout(); }
      }).catch(() => scheduleReconnect());
    }
  }, 2000 * state.wsRetry);
}

function sendWs(obj) {
  if (!state.ws || state.ws.readyState !== 1) return false;
  try { state.ws.send(JSON.stringify(obj)); return true; } catch (e) { return false; }
}

/* ---------------- 系统提示 / 消息通知 ---------------- */

// 居中淡灰色背景的系统提示
function renderSystem(text) {
  const row = document.createElement('div');
  row.className = 'flex justify-center py-1';
  const pill = document.createElement('span');
  pill.className = 'rounded-full bg-line/35 px-3.5 py-1 text-[11px] text-muted';
  pill.textContent = text;
  row.appendChild(pill);
  appendMsgEl(row, true);
}

const BASE_TITLE = 'SChat';
let unreadCount = 0;

function notifyIncoming() {
  if (!document.hasFocus()) {
    unreadCount++;
    document.title = '(' + unreadCount + '条新消息) | ' + BASE_TITLE;
    playNotifySound();
  }
}

function restoreTitle() {
  if (unreadCount) {
    unreadCount = 0;
    document.title = BASE_TITLE;
  }
}

// 浏览器限制: 音频只能在用户点击后才能播放, 这里借用户必然会点的按钮解锁
let notifAudio = null;

function ensureNotifyAudio() {
  if (notifAudio) {
    try {
      const p = notifAudio.play();
      if (p && p.then) p.then(() => { notifAudio.pause(); notifAudio.currentTime = 0; }).catch(() => {});
    } catch (e) {}
    return;
  }
  try {
    notifAudio = new Audio('sound.mp3');
    notifAudio.volume = 0.8;
    notifAudio.preload = 'auto';
    const p = notifAudio.play();
    if (p && p.then) p.then(() => { notifAudio.pause(); notifAudio.currentTime = 0; }).catch(() => {});
  } catch (e) {
    notifAudio = null;
  }
}

function playNotifySound() {
  if (!notifAudio) return;
  try {
    notifAudio.currentTime = 0;
    const p = notifAudio.play();
    if (p && p.catch) p.catch(() => {});
  } catch (e) {}
}

/* ---------------- 消息渲染 ---------------- */

const fileIcons = {
  zip: 'file-archive', '7z': 'file-archive', rar: 'file-archive', tar: 'file-archive', gz: 'file-archive',
  exe: 'file-code', msi: 'file-code', apk: 'file-code',
  doc: 'file-text', docx: 'file-text', txt: 'file-text', md: 'file-text', pdf: 'file-text', rtf: 'file-text', epub: 'file-text', odt: 'file-text',
  xls: 'file-spreadsheet', xlsx: 'file-spreadsheet', csv: 'file-spreadsheet', ods: 'file-spreadsheet',
  ppt: 'presentation', pptx: 'presentation', odp: 'presentation',
  json: 'file-code', xml: 'file-code',
  mp4: 'file-video', avi: 'file-video', mkv: 'file-video', mov: 'file-video', wmv: 'file-video', flv: 'file-video', webm: 'file-video', m4v: 'file-video', ts: 'file-video', '3gp': 'file-video',
  mp3: 'file-audio', wav: 'file-audio', flac: 'file-audio', m4a: 'file-audio', aac: 'file-audio', ogg: 'file-audio', opus: 'file-audio', wma: 'file-audio',
};

const VIDEO_EXTS = ['mp4', 'webm', 'm4v', 'mov', 'wmv', 'flv', 'avi', 'mkv', 'ts', '3gp'];
const AUDIO_EXTS = ['mp3', 'wav', 'flac', 'm4a', 'aac', 'ogg', 'opus', 'wma'];

// 链接高亮: 仅识别 http/https 完整 URL, 用 DOM API 安全构建
function renderTextWithLinks(container, text) {
  const urlRe = /https?:\/\/[^\s<>"'`]+/g;
  let last = 0;
  let m;
  while ((m = urlRe.exec(text)) !== null) {
    if (m.index > last) container.appendChild(document.createTextNode(text.slice(last, m.index)));
    const a = document.createElement('a');
    a.href = m[0];
    a.target = '_blank';
    a.rel = 'noopener noreferrer';
    a.className = 'break-all text-accent underline decoration-accent/40 underline-offset-2 transition-colors hover:decoration-accent';
    a.textContent = m[0];
    container.appendChild(a);
    last = m.index + m[0].length;
  }
  if (last < text.length) container.appendChild(document.createTextNode(text.slice(last)));
}

// 页内图片预览
function previewImage(src) {
  const overlay = document.createElement('div');
  overlay.className = 'fixed inset-0 z-[70] flex cursor-zoom-out items-center justify-center bg-black/85 p-6 backdrop-blur-sm';
  const img = document.createElement('img');
  img.className = 'max-h-full max-w-full rounded-lg object-contain shadow-2xl';
  img.src = src;
  img.alt = '预览';
  const closeBtn = document.createElement('button');
  closeBtn.type = 'button';
  closeBtn.className = 'absolute right-4 top-4 inline-flex h-9 w-9 items-center justify-center rounded-lg bg-white/10 text-white transition-colors hover:bg-white/20';
  const xic = document.createElement('i');
  xic.dataset.lucide = 'x';
  xic.className = 'h-5 w-5';
  closeBtn.appendChild(xic);
  closeBtn.addEventListener('click', (e) => { e.stopPropagation(); overlay.remove(); });
  overlay.appendChild(img);
  overlay.appendChild(closeBtn);
  overlay.addEventListener('click', () => overlay.remove());
  document.body.appendChild(overlay);
  lucide.createIcons();
}

function renderBlocks(container, blocks, mine) {
  for (const b of blocks) {
    if (!b || typeof b !== 'object') continue;
    if (b.t === 'text') {
      const p = document.createElement('div');
      p.className = 'msg-text text-sm leading-relaxed';
      renderTextWithLinks(p, b.d || '');
      container.appendChild(p);
    } else if (b.t === 'img') {
      const img = document.createElement('img');
      img.className = 'mt-1.5 block max-h-80 w-auto max-w-full cursor-zoom-in rounded-lg border border-line/40 object-contain transition-opacity duration-200 hover:opacity-90';
      const src = '/f/' + encodeURIComponent(b.id);
      img.src = src;
      img.loading = 'lazy';
      img.alt = '图片';
      img.addEventListener('click', () => previewImage(src));
      img.addEventListener('load', scrollToBottom);
      container.appendChild(img);
    } else if (b.t === 'file') {
      container.appendChild(fileCard(b.id, b.name, b.size, mine));
    }
  }
}

function fileCard(fid, name, size, mine) {
  const ext = extOf(name);
  const src = '/f/' + encodeURIComponent(fid);
  const wrap = document.createElement('div');
  wrap.className = 'mt-1.5';

  if (VIDEO_EXTS.includes(ext)) {
    const video = document.createElement('video');
    video.className = 'max-h-72 w-full max-w-sm rounded-lg border border-line/40 bg-black/90';
    video.src = src;
    video.controls = true;
    video.preload = 'metadata';
    video.playsInline = true;
    wrap.appendChild(video);
    wrap.appendChild(fileMetaRow(fid, name, size, mine));
    return wrap;
  }
  if (AUDIO_EXTS.includes(ext)) {
    const audio = document.createElement('audio');
    audio.className = 'w-full max-w-sm';
    audio.src = src;
    audio.controls = true;
    audio.preload = 'metadata';
    wrap.appendChild(audio);
    wrap.appendChild(fileMetaRow(fid, name, size, mine));
    return wrap;
  }

  const icon = fileIcons[ext] || 'file';
  const card = document.createElement('div');
  card.className = 'flex max-w-[280px] items-center gap-3 rounded-lg border px-3 py-2.5 transition-all duration-200 ' +
    (mine
      ? 'border-white/20 bg-white/10 hover:border-white/30'
      : 'border-line/50 bg-canvas/70 hover:border-line');
  const icWrap = document.createElement('div');
  icWrap.className = 'inline-flex h-9 w-9 shrink-0 items-center justify-center rounded-md ' + (mine ? 'bg-white/15 text-white' : 'bg-accent/10 text-accent');
  const ic = document.createElement('i');
  ic.dataset.lucide = icon;
  ic.className = 'h-4 w-4';
  icWrap.appendChild(ic);
  card.appendChild(icWrap);
  const mid = document.createElement('div');
  mid.className = 'min-w-0 flex-1';
  const nm = document.createElement('div');
  nm.className = 'truncate text-xs font-medium ' + (mine ? 'text-white' : '');
  nm.textContent = name || '文件';
  const sz = document.createElement('div');
  sz.className = 'text-[11px] ' + (mine ? 'text-white/70' : 'text-muted');
  sz.textContent = fmtSize(size || 0);
  mid.appendChild(nm);
  mid.appendChild(sz);
  card.appendChild(mid);
  const dl = document.createElement('a');
  dl.href = src + '?d=1';
  dl.download = name || '';
  dl.className = 'inline-flex h-8 w-8 shrink-0 items-center justify-center rounded-md transition-colors ' + (mine ? 'text-white/80 hover:bg-white/10 hover:text-white' : 'text-muted hover:bg-canvas hover:text-accent');
  const dlIc = document.createElement('i');
  dlIc.dataset.lucide = 'download';
  dlIc.className = 'h-4 w-4';
  dl.appendChild(dlIc);
  card.appendChild(dl);
  lucide.createIcons({}, card);
  wrap.appendChild(card);
  return wrap;
}

function fileMetaRow(fid, name, size, mine) {
  const row = document.createElement('div');
  row.className = 'mt-1 flex max-w-sm items-center gap-2';
  const nm = document.createElement('span');
  nm.className = 'min-w-0 flex-1 truncate text-[11px] ' + (mine ? 'text-white/70' : 'text-muted');
  nm.textContent = (name || '文件') + ' · ' + fmtSize(size || 0);
  row.appendChild(nm);
  const dl = document.createElement('a');
  dl.href = '/f/' + encodeURIComponent(fid) + '?d=1';
  dl.download = name || '';
  dl.className = 'inline-flex items-center gap-1 rounded-md px-1.5 py-0.5 text-[11px] transition-colors ' + (mine ? 'text-white hover:bg-white/10' : 'text-accent hover:bg-accent/10');
  const dlIc = document.createElement('i');
  dlIc.dataset.lucide = 'download';
  dlIc.className = 'h-3 w-3';
  dl.appendChild(dlIc);
  dl.appendChild(document.createTextNode('下载'));
  row.appendChild(dl);
  lucide.createIcons({}, row);
  return row;
}

function msgBubble(meta) {
  const row = document.createElement('div');
  const mine = meta.from === state.nick;
  row.className = 'flex gap-2.5 ' + (mine ? 'justify-end' : 'justify-start');

  if (!mine) {
    const avatar = document.createElement('div');
    avatar.className = 'mt-0.5 inline-flex h-8 w-8 shrink-0 items-center justify-center rounded-lg text-xs font-semibold text-white';
    avatar.style.backgroundColor = avatarColor(meta.from);
    avatar.textContent = (meta.from || '?').slice(0, 1).toUpperCase();
    row.appendChild(avatar);
  }

  // @提及: 被 @ 到的人看到红框/红字/淡红背景
  const mentions = (meta.blocks || []).reduce((acc, b) => {
    if (b && b.t === 'text' && Array.isArray(b.m)) acc.push(...b.m);
    return acc;
  }, []);
  const mentioned = mentions.some((n) => String(n).toLowerCase() === String(state.nick).toLowerCase());

  const body = document.createElement('div');
  body.className = 'flex max-w-[75%] flex-col ' + (mine ? 'items-end' : 'items-start');

  const head = document.createElement('div');
  head.className = 'mb-0.5 flex items-baseline gap-2 px-0.5';
  const nm = document.createElement('span');
  nm.className = 'text-[11px] font-medium ' + (mine ? 'text-accent' : 'text-muted');
  nm.textContent = mine ? '我 (' + state.nick + ')' : meta.from;
  const tm = document.createElement('span');
  tm.className = 'text-[10px] text-muted/70';
  tm.textContent = fmtTime(meta.ts);
  head.appendChild(nm);
  head.appendChild(tm);
  body.appendChild(head);

  const bubble = document.createElement('div');
  bubble.className = 'rounded-lg px-3 py-2 ' + (mine
    ? 'rounded-tr-sm bg-accent text-accentfg'
    : 'rounded-tl-sm border border-line/50 bg-panel panel-inset text-ink');
  if (mentioned) {
    bubble.className += ' !border-2 !border-danger/70 !bg-danger/10 !text-danger';
  }
  if (meta.statusEl) bubble.appendChild(meta.statusEl);
  renderBlocks(bubble, meta.blocks, mine);
  body.appendChild(bubble);

  row.appendChild(body);
  return { row, body };
}

function scrollToBottom() {
  const sc = $('#msg-scroll');
  requestAnimationFrame(() => { sc.scrollTop = sc.scrollHeight; });
  setTimeout(() => { sc.scrollTop = sc.scrollHeight; }, 60);
}

function appendMsgEl(el, animate) {
  const list = $('#msg-list');
  list.appendChild(el);
  scrollToBottom();
  if (animate && window.gsap) {
    gsap.fromTo(el, { opacity: 0, y: 10 }, { opacity: 1, y: 0, duration: 0.25, ease: 'power2.out' });
  }
}

// showSelf: 历史消息(true, 显示自己的) / 实时广播(false, 自己的消息已乐观渲染, 跳过防止重复)
function renderMessage(m, animate, showSelf) {
  if (!showSelf && m.from === state.nick) return;
  if (m.mid && state.sending.has(m.mid)) return; // 乐观渲染中, 跳过
  let blocks = m.blocks;
  if (typeof m.content === 'string') {
    try { blocks = JSON.parse(m.content); } catch (e) { blocks = null; }
  }
  if (!blocks || !Array.isArray(blocks)) return;
  const { row } = msgBubble({ from: m.from, ts: m.ts, blocks });
  appendMsgEl(row, animate);
}

/* ---------------- 发送消息 ---------------- */

function statusEl(kind) {
  const el = document.createElement('span');
  el.className = 'msg-status';
  const ic = document.createElement('i');
  ic.className = 'inline-block h-3 w-3 align-[-2px] ' + (kind === 'sending' ? 'animate-spin' : '');
  if (kind === 'sending') ic.dataset.lucide = 'loader-2';
  else ic.dataset.lucide = 'alert-triangle';
  el.appendChild(ic);
  lucide.createIcons({}, el);
  return el;
}

// 解析 @提及: 仅匹配在线成员昵称
function parseMentions(text) {
  const found = [];
  const re = /@([^\s@]+)/g;
  let m;
  while ((m = re.exec(text)) !== null) {
    const name = m[1];
    const hit = state.online.find((n) => String(n).toLowerCase() === String(name).toLowerCase());
    if (hit && !found.includes(hit)) found.push(hit);
    if (found.length >= 20) break;
  }
  return found;
}

function sendMessage() {
  const text = $('#msg-input').value.replace(/\s+$/, '').replace(/^\s+/, '');
  const imgs = state.images.slice();
  if (!text && !imgs.length) return;

  const blocks = [];
  if (text) {
    const tb = { t: 'text', d: text };
    const mentions = parseMentions(text);
    if (mentions.length) tb.m = mentions;
    blocks.push(tb);
  }
  imgs.forEach((im) => blocks.push({ t: 'img', id: im.id }));

  const mid = randHex(16);
  const { row, body } = msgBubble({ from: state.nick, ts: Math.floor(Date.now() / 1000), blocks: blocks.concat([]), statusEl: statusEl('sending') });
  appendMsgEl(row, true);
  state.sending.set(mid, { row });

  const timer = setTimeout(() => {
    const st = state.sending.get(mid);
    if (st && !st.done) {
      st.done = true;
      state.sending.delete(mid);
      const ic = st.row.querySelector('i');
      if (ic) { ic.dataset.lucide = 'alert-triangle'; ic.classList.remove('animate-spin'); lucide.createIcons({}, st.row); }
      toast('发送失败, 请重试', 'error');
    }
  }, 10000);
  const st = state.sending.get(mid);
  if (st) st.timer = timer;

  if (!sendWs({ op: 'msg', mid, blocks })) {
    clearTimeout(timer);
    state.sending.delete(mid);
    toast('连接已断开', 'error');
  }

  $('#msg-input').value = '';
  autosize();
  clearImageChips();
}

function markSent(mid) {
  const st = state.sending.get(mid);
  if (!st) return;
  clearTimeout(st.timer);
  st.done = true;
  state.sending.delete(mid);
  const el = st.row.querySelector('.msg-status');
  if (el) el.remove();
}

function markFailed() {
  // 服务器 err: 标记所有未完成消息为失败
  for (const [mid, st] of state.sending) {
    clearTimeout(st.timer);
    st.done = true;
    state.sending.delete(mid);
    const ic = st.row.querySelector('i');
    if (ic) { ic.dataset.lucide = 'alert-triangle'; ic.classList.remove('animate-spin'); lucide.createIcons({}, st.row); }
  }
}

/* ---------------- 图片(图文混合) ---------------- */

function addImageChip(im) {
  state.images.push(im);
  const wrap = $('#img-chips');
  wrap.classList.remove('hidden');
  const chip = document.createElement('div');
  chip.className = 'group relative inline-flex items-center gap-2 rounded-lg border border-line/50 bg-canvas px-2 py-1.5 pr-7';
  const ic = document.createElement('i');
  ic.dataset.lucide = 'image';
  ic.className = 'h-3.5 w-3.5 text-accent';
  chip.appendChild(ic);
  const nm = document.createElement('span');
  nm.className = 'max-w-[160px] truncate text-xs';
  nm.textContent = im.name;
  chip.appendChild(nm);
  const x = document.createElement('button');
  x.type = 'button';
  x.className = 'absolute right-1 top-1/2 -translate-y-1/2 rounded p-0.5 text-muted transition-colors hover:text-danger';
  const xic = document.createElement('i');
  xic.dataset.lucide = 'x';
  xic.className = 'h-3 w-3';
  x.appendChild(xic);
  x.addEventListener('click', () => {
    state.images = state.images.filter((i) => i.id !== im.id);
    chip.remove();
    if (!state.images.length) wrap.classList.add('hidden');
    lucide.createIcons();
  });
  chip.appendChild(x);
  wrap.appendChild(chip);
  lucide.createIcons();
}

function clearImageChips() {
  state.images = [];
  const wrap = $('#img-chips');
  wrap.innerHTML = '';
  wrap.classList.add('hidden');
}

async function handleInlineImages(files) {
  for (const f of files) {
    const ext = extOf(f.name);
    if (!IMG_EXTS.includes(ext)) { toast('不支持的图片格式: ' + (ext || f.type), 'error'); continue; }
    if (f.size > MAX_IMG) { toast('图片超过 10MB: ' + f.name, 'error'); continue; }
    try {
      const j = await upload('image', f);
      addImageChip({ id: j.id, name: j.orig });
    } catch (e) {
      toast('图片上传失败: ' + e.message, 'error');
    }
  }
}

async function handleBigFile(file) {
  const ext = extOf(file.name);
  if (!FILE_EXTS.includes(ext)) { toast('不支持的文件类型: .' + (ext || '?'), 'error'); return; }
  if (file.size > MAX_FILE) { toast('文件超过 512MB: ' + file.name, 'error'); return; }
  try {
    const j = await upload('file', file);
    const mid = randHex(16);
    const blocks = [{ t: 'file', id: j.id, name: j.orig, size: j.size }];
    const { row, body } = msgBubble({ from: state.nick, ts: Math.floor(Date.now() / 1000), blocks: blocks.concat([]), statusEl: statusEl('sending') });
    appendMsgEl(row, true);
    state.sending.set(mid, { row });
    const timer = setTimeout(() => {
      const st = state.sending.get(mid);
      if (st && !st.done) {
        st.done = true;
        state.sending.delete(mid);
        toast('文件消息发送失败', 'error');
      }
    }, 10000);
    const st = state.sending.get(mid);
    if (st) st.timer = timer;
    if (!sendWs({ op: 'file', mid, blocks })) {
      clearTimeout(timer);
      state.sending.delete(mid);
      toast('连接已断开', 'error');
    }
  } catch (e) {
    toast('文件上传失败: ' + e.message, 'error');
  }
}

function upload(kind, file) {
  return new Promise((resolve, reject) => {
    const xhr = new XMLHttpRequest();
    xhr.open('POST', '/api/upload/' + kind);
    xhr.setRequestHeader('X-Auth-Token', state.token);
    xhr.setRequestHeader('X-Upload-Name', encodeURIComponent(file.name));
    let cancelled = false;

    if (kind === 'file') {
      const strip = showUploadStrip(file, xhr);
      xhr.upload.onprogress = (e) => {
        if (e.lengthComputable) strip.update(e.loaded, e.total);
      };
      xhr.onload = () => {
        strip.hide();
        try {
          const j = JSON.parse(xhr.responseText);
          if (j.ok) resolve(j);
          else reject(new Error(j.err || '上传失败'));
        } catch (e) { reject(new Error('服务器响应异常')); }
      };
      xhr.onerror = () => { strip.hide(); reject(new Error('网络错误')); };
      xhr.onabort = () => { strip.hide(); reject(new Error('已取消')); };
    } else {
      xhr.onload = () => {
        try {
          const j = JSON.parse(xhr.responseText);
          if (j.ok) resolve(j);
          else reject(new Error(j.err || '上传失败'));
        } catch (e) { reject(new Error('服务器响应异常')); }
      };
      xhr.onerror = () => reject(new Error('网络错误'));
      xhr.onabort = () => reject(new Error('已取消'));
    }
    $('#upload-cancel').onclick = () => {
      cancelled = true;
      xhr.abort();
      toast('已取消上传', 'error');
    };
    xhr.send(file);
  });
}

function showUploadStrip(file, xhr) {
  const strip = $('#upload-strip');
  $('#upload-name').textContent = file.name;
  $('#upload-bar').style.width = '0%';
  $('#upload-ratio').textContent = '0 MB / ' + fmtSize(file.size) + ' | 0%';
  strip.classList.remove('hidden');
  lucide.createIcons();
  return {
    update: (loaded, total) => {
      const pct = total > 0 ? Math.min(100, Math.round((loaded / total) * 100)) : 0;
      $('#upload-bar').style.width = pct + '%';
      $('#upload-ratio').textContent = fmtSize(loaded) + ' / ' + fmtSize(total) + ' | ' + pct + '%';
    },
    hide: () => strip.classList.add('hidden'),
  };
}

/* ---------------- 输入区 ---------------- */

function autosize() {
  const ta = $('#msg-input');
  ta.style.height = 'auto';
  ta.style.height = Math.min(ta.scrollHeight, 160) + 'px';
}

/* ---------------- 群聊信息 ---------------- */

function renderInfoUsers() {
  const wrap = $('#info-users');
  wrap.innerHTML = '';
  $('#info-online-count').textContent = String(state.online.length);
  state.online.forEach((name) => {
    const row = document.createElement('div');
    row.className = 'flex items-center gap-2 rounded-md px-1.5 py-1 text-xs';
    const dot = document.createElement('span');
    dot.className = 'dot-live h-2 w-2 shrink-0 rounded-full bg-ok';
    const nm = document.createElement('span');
    nm.className = 'truncate font-medium';
    nm.textContent = name;
    const tag = document.createElement('span');
    if (name.toLowerCase() === 'admin') {
      tag.className = 'ml-auto flex shrink-0 items-center gap-0.5 rounded bg-accent/10 px-1 py-0.5 text-[10px] text-accent';
      const ic = document.createElement('i');
      ic.dataset.lucide = 'crown';
      ic.className = 'h-2.5 w-2.5';
      tag.appendChild(ic);
      tag.appendChild(document.createTextNode('服主'));
    }
    row.appendChild(dot);
    row.appendChild(nm);
    if (tag.hasChildNodes()) row.appendChild(tag);
    wrap.appendChild(row);
  });
  lucide.createIcons();
}

function toggleInfoPanel(force) {
  const p = $('#info-panel');
  const willShow = force !== undefined ? force : p.classList.contains('hidden') || p.classList.contains('opacity-0');
  if (willShow) {
    p.classList.remove('hidden', 'pointer-events-none', 'opacity-0');
    renderInfoUsers();
    if (window.gsap) {
      gsap.fromTo(p, { opacity: 0, y: -6, scale: 0.98 }, { opacity: 1, y: 0, scale: 1, duration: 0.2, ease: 'power2.out' });
    }
    p.classList.remove('pointer-events-none');
  } else {
    p.classList.add('pointer-events-none');
    if (window.gsap) {
      gsap.to(p, { opacity: 0, y: -4, scale: 0.98, duration: 0.15, ease: 'power2.in', onComplete: () => p.classList.add('hidden') });
    } else {
      p.classList.add('hidden');
    }
  }
}

/* ---------------- 公告 ---------------- */

let lastAnnId = parseInt(localStorage.getItem('schat_last_ann') || '0', 10) || 0;

function showAnnDot() {
  $('#ann-dot').classList.remove('hidden');
}

function hideAnnDot() {
  $('#ann-dot').classList.add('hidden');
}

// 检查是否有新公告 -> 显示红点
async function checkAnnouncements() {
  try {
    const j = await api('/api/announcements');
    const list = j.list || [];
    let maxId = 0;
    for (const a of list) if (a.id > maxId) maxId = a.id;
    if (maxId > lastAnnId) showAnnDot();
  } catch (e) { /* ignore */ }
}

let annLoadSeq = 0;

async function loadAnnouncements() {
  const seq = ++annLoadSeq;
  const list = $('#ann-list');
  list.innerHTML = '';
  let items = [];
  try {
    const j = await api('/api/announcements');
    items = j.list || [];
  } catch (e) {
    toast('公告加载失败', 'error');
    return;
  }
  if (seq !== annLoadSeq) return; // 已有更新的加载请求, 丢弃本次结果防止重复渲染
  let maxId = 0;
  for (const a of items) if (a.id > maxId) maxId = a.id;
  if (maxId > lastAnnId) {
    lastAnnId = maxId;
    localStorage.setItem('schat_last_ann', String(maxId));
  }
  hideAnnDot();
  if (!items.length) {
    const empty = document.createElement('div');
    empty.className = 'py-10 text-center text-sm text-muted';
    empty.textContent = '还没有公告, 点击右上角发布第一条吧';
    list.appendChild(empty);
    return;
  }
  items.forEach((a) => {
    const card = document.createElement('div');
    card.className = 'rounded-lg border border-line/50 bg-canvas/60 p-3.5 panel-inset';
    const head = document.createElement('div');
    head.className = 'mb-1.5 flex items-center gap-2';
    const title = document.createElement('span');
    title.className = 'min-w-0 flex-1 truncate text-sm font-semibold';
    title.textContent = a.title;
    head.appendChild(title);
    const author = document.createElement('span');
    author.className = 'shrink-0 text-[11px] text-muted';
    author.textContent = (a.admin ? '⭐ ' : '') + a.author + ' · ' + fmtTime(a.ts);
    head.appendChild(author);
    card.appendChild(head);
    const content = document.createElement('div');
    content.className = 'msg-text text-xs leading-relaxed text-ink/85';
    content.textContent = a.content;
    card.appendChild(content);
    if (a.mine || a.admin) {
      const ops = document.createElement('div');
      ops.className = 'mt-2 flex gap-1.5 border-t border-line/40 pt-2';
      if (a.mine) {
        const edit = document.createElement('button');
        edit.type = 'button';
        edit.className = 'inline-flex items-center gap-1 rounded-md px-2 py-1 text-[11px] text-accent transition-colors hover:bg-accent/10';
        const eic = document.createElement('i');
        eic.dataset.lucide = 'pencil';
        eic.className = 'h-3 w-3';
        edit.appendChild(eic);
        edit.appendChild(document.createTextNode('编辑'));
        edit.addEventListener('click', () => openAnnEditor(a.id, a.title, a.content));
        ops.appendChild(edit);
      }
      if (a.mine || a.admin) {
        const del = document.createElement('button');
        del.type = 'button';
        del.className = 'inline-flex items-center gap-1 rounded-md px-2 py-1 text-[11px] text-danger transition-colors hover:bg-danger/10';
        const dic = document.createElement('i');
        dic.dataset.lucide = 'trash-2';
        dic.className = 'h-3 w-3';
        del.appendChild(dic);
        del.appendChild(document.createTextNode('删除'));
        del.addEventListener('click', async () => {
          if (!confirm('确定删除公告「' + a.title + '」?')) return;
          try {
            await api('/api/announcements/' + a.id, { method: 'DELETE' });
            toast('已删除', 'ok');
            loadAnnouncements();
          } catch (e) { toast('删除失败: ' + e.message, 'error'); }
        });
        ops.appendChild(del);
      }
      card.appendChild(ops);
    }
    list.appendChild(card);
  });
  lucide.createIcons();
}

function openAnnModal() {
  $('#ann-modal').classList.remove('hidden');
  $('#ann-modal').classList.add('flex');
  loadAnnouncements();
  if (window.gsap) {
    gsap.fromTo('#ann-modal .glass-border', { opacity: 0, scale: 0.96 }, { opacity: 1, scale: 1, duration: 0.2, ease: 'power2.out' });
  }
}

function closeAnnModal() {
  $('#ann-modal').classList.add('hidden');
  $('#ann-modal').classList.remove('flex');
}

function openAnnEditor(id, title, content) {
  state.annEditId = id || null;
  $('#ann-edit-title').textContent = id ? '编辑公告' : '发布公告';
  $('#ann-edit-title-input').value = title || '';
  $('#ann-edit-content-input').value = content || '';
  $('#ann-edit-modal').classList.remove('hidden');
  $('#ann-edit-modal').classList.add('flex');
  $('#ann-edit-title-input').focus();
}

function closeAnnEditor() {
  $('#ann-edit-modal').classList.add('hidden');
  $('#ann-edit-modal').classList.remove('flex');
}

let annSaving = false;

async function saveAnnouncement() {
  if (annSaving) return; // 防止重复提交
  annSaving = true;
  const title = $('#ann-edit-title-input').value.trim();
  const content = $('#ann-edit-content-input').value.trim();
  if (!title || !content) { annSaving = false; toast('标题和内容不能为空', 'error'); return; }
  try {
    if (state.annEditId) {
      await api('/api/announcements/' + state.annEditId, { method: 'PUT', body: JSON.stringify({ title, content }) });
      toast('已更新', 'ok');
    } else {
      await api('/api/announcements', { method: 'POST', body: JSON.stringify({ title, content }) });
      toast('已发布', 'ok');
    }
    closeAnnEditor();
    loadAnnouncements();
  } catch (e) {
    toast('保存失败: ' + e.message, 'error');
  } finally {
    annSaving = false;
  }
}

/* ---------------- 主题 ---------------- */

function applyTheme() {
  const dark = localStorage.getItem('schat_dark') === '1';
  document.documentElement.classList.toggle('dark', dark);
  const btn = $('#theme-btn');
  btn.innerHTML = '';
  const ic = document.createElement('i');
  ic.dataset.lucide = dark ? 'sun' : 'moon';
  ic.className = 'h-4 w-4';
  btn.appendChild(ic);
  lucide.createIcons();
}

function toggleTheme() {
  localStorage.setItem('schat_dark', document.documentElement.classList.contains('dark') ? '0' : '1');
  applyTheme();
}

/* ---------------- 事件绑定 ---------------- */

function bindEvents() {
  $('#login-btn').addEventListener('click', doLogin);
  $('#nick-input').addEventListener('input', onNickInput);
  $('#nick-input').addEventListener('keydown', (e) => { if (e.key === 'Enter') doLogin(); });
  $('#pass-input').addEventListener('keydown', (e) => { if (e.key === 'Enter') doLogin(); });

  // 浏览器音频解锁: 借用户必点的按钮/任意点击, 只解锁一次
  doLogin = (function (orig) {
    return function () { ensureNotifyAudio(); return orig.apply(this, arguments); };
  })(doLogin);
  document.addEventListener('click', ensureNotifyAudio, { once: true });

  // 回到页面时恢复标题
  window.addEventListener('focus', restoreTitle);
  document.addEventListener('visibilitychange', () => { if (!document.hidden) restoreTitle(); });

  $('#send-btn').addEventListener('click', sendMessage);
  $('#msg-input').addEventListener('input', autosize);
  $('#msg-input').addEventListener('keydown', (e) => {
    if (e.key === 'Enter' && !e.shiftKey && !e.isComposing) {
      e.preventDefault();
      sendMessage();
    }
  });
  $('#msg-input').addEventListener('paste', (e) => {
    const files = Array.from(e.clipboardData.files || []).filter((f) => f.type.startsWith('image/'));
    if (files.length) { e.preventDefault(); handleInlineImages(files); }
  });

  $('#img-btn').addEventListener('click', () => $('#img-input').click());
  $('#img-input').addEventListener('change', () => {
    handleInlineImages(Array.from($('#img-input').files));
    $('#img-input').value = '';
  });
  $('#file-btn').addEventListener('click', () => $('#file-input').click());
  $('#file-input').addEventListener('change', () => {
    Array.from($('#file-input').files).forEach(handleBigFile);
    $('#file-input').value = '';
  });

  const dropZone = $('#chat-view');
  let dragDepth = 0;
  dropZone.addEventListener('dragenter', (e) => { e.preventDefault(); dragDepth++; });
  dropZone.addEventListener('dragover', (e) => e.preventDefault());
  dropZone.addEventListener('dragleave', () => { dragDepth = Math.max(0, dragDepth - 1); });
  dropZone.addEventListener('drop', (e) => {
    e.preventDefault();
    dragDepth = 0;
    const files = Array.from(e.dataTransfer.files || []);
    const imgs = files.filter((f) => IMG_EXTS.includes(extOf(f.name)));
    const bigs = files.filter((f) => FILE_EXTS.includes(extOf(f.name)) && !IMG_EXTS.includes(extOf(f.name)));
    if (imgs.length) handleInlineImages(imgs);
    bigs.forEach(handleBigFile);
    if (files.length && !imgs.length && !bigs.length) toast('不支持的文件类型', 'error');
  });

  $('#ann-btn').addEventListener('click', openAnnModal);
  $('#ann-close-btn').addEventListener('click', closeAnnModal);
  $('#ann-backdrop').addEventListener('click', closeAnnModal);
  $('#ann-new-btn').addEventListener('click', () => openAnnEditor(null, '', ''));
  $('#ann-edit-cancel').addEventListener('click', closeAnnEditor);
  $('#ann-edit-backdrop').addEventListener('click', closeAnnEditor);
  $('#ann-edit-save').addEventListener('click', saveAnnouncement);

  $('#info-btn').addEventListener('click', (e) => { e.stopPropagation(); toggleInfoPanel(); });
  $('#copy-url-btn').addEventListener('click', () => {
    const url = location.origin;
    navigator.clipboard.writeText(url).then(() => toast('地址已复制: ' + url, 'ok')).catch(() => toast('复制失败', 'error'));
  });
  document.addEventListener('click', (e) => {
    const p = $('#info-panel');
    if (!p.classList.contains('hidden') && !p.contains(e.target) && !$('#info-btn').contains(e.target)) toggleInfoPanel(false);
  });

  $('#theme-btn').addEventListener('click', toggleTheme);
  $('#logout-btn').addEventListener('click', () => {
    if (confirm('确定退出登录?')) logout();
  });

  window.addEventListener('beforeunload', () => {
    if (state.ws) { try { state.ws.close(1000); } catch (e) {} }
  });
}

/* ---------------- 启动 ---------------- */

async function boot() {
  bindEvents();
  applyTheme();
  $('#login-server-info').textContent = '服务器: ' + location.hostname + ' · 端口: ' + location.port;
  try {
    const j = await api('/api/state');
    if (j && j.ok && j.me) {
      state.server = j.server || { name: '', port: 0 };
      state.online = j.online || [];
    }
  } catch (e) { /* 未登录 */ }
  $('#info-server-name').textContent = state.server.name || 'SChat';
  $('#info-server-port').textContent = String(state.server.port || '');
  $('#info-server-url').textContent = location.host;

  const resumed = await resumeSession();
  if (resumed) {
    showChat();
    connectWs();
    checkAnnouncements();
    try {
      const j = await api('/api/state');
      if (j && j.ok) {
        state.online = j.online || [];
        renderInfoUsers();
        if (j.recent && j.recent.length) j.recent.forEach((m) => renderMessage(m, true, true));
        scrollToBottom();
      }
    } catch (e) { /* ignore */ }
  } else {
    showLogin();
  }
}

// 页面从后台恢复时刷新在线列表, 避免节能挂起后列表与实际不符
document.addEventListener('visibilitychange', () => {
  if (document.visibilityState === 'visible' && state.token) {
    api('/api/state').then((j) => {
      if (j && j.ok) {
        state.online = j.online || [];
        renderInfoUsers();
        if (!$('#ann-modal').classList.contains('hidden')) loadAnnouncements();
        else checkAnnouncements();
      }
    }).catch(() => {});
  }
});

boot();
