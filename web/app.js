import {optimize} from './scout.js';
import {LANGUAGES, TEXT} from './i18n.js';

const $ = id => document.getElementById(id);
const make = (tag, className, text) => Object.assign(document.createElement(tag), {className, textContent: text ?? ''});
const stored = () => { try { return localStorage.getItem('language'); } catch { return null; } };

function preferred() {
  if (TEXT[stored()]) return stored();
  for (const l of navigator.languages || [])
    for (const code of Object.keys(TEXT)) if (l.slice(0, 2) === code.slice(0, 2)) return code;
  return 'en';
}

let language = preferred(), result = null, running = false, progress = 0, failure = false;
const t = (key, ...args) => TEXT[language][key].replace(/\{(\d)\}/g, (_, i) => args[i]);
const ms = server => `${Math.max(1, Math.round(server.ms))} ms`;

const apple = /iPhone|iPad|iPod/.test(navigator.userAgent) || (/Macintosh/.test(navigator.userAgent) && navigator.maxTouchPoints > 1);
const android = /Android/.test(navigator.userAgent);

let toastTimer;
async function copy(text) {
  let message = t('copied', text);
  try { await navigator.clipboard.writeText(text); } catch { message = t('copyFailed'); }
  $('toast').textContent = message;
  $('toast').classList.add('show');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => $('toast').classList.remove('show'), 2000);
}

function card(label, server, empty) {
  const box = make('button', 'card');
  box.type = 'button';
  box.append(make('span', 'label', label));
  const middle = make('span', 'middle');
  middle.append(make('span', 'ip', server ? server.ip : empty), make('span', 'name', server ? server.provider.name : ''));
  box.append(middle, make('span', 'ms', server ? ms(server) : ''));
  box.disabled = !server;
  if (server) box.onclick = () => copy(server.ip);
  return box;
}

function table(servers) {
  return servers.map(s => {
    const row = make('li', '');
    const ip = make('button', 'ip', s.ip);
    ip.type = 'button';
    ip.onclick = () => copy(s.ip);
    row.append(ip, make('span', 'ms', ms(s)), make('span', 'name', s.provider.name + (s.us ? ` · ${t('us')}` : '')));
    return row;
  });
}

function render() {
  document.documentElement.lang = language;
  document.title = t('title');
  for (const node of document.querySelectorAll('[data-t]')) node.textContent = t(node.dataset.t);
  for (const button of $('languages').children) button.setAttribute('aria-pressed', button.dataset.code === language);

  const b4 = result?.best4 || [], b6 = result?.best6 || [];
  const none4 = result ? t('noReply') : '…', none6 = result ? t(result.v6.length ? 'noReply' : 'noV6') : '…';
  $('cards').replaceChildren(card(t('v41'), b4[0], none4), card(t('v42'), b4[1], none4),
                             card(t('v61'), b6[0], none6), card(t('v62'), b6[1], none6));

  const empty = failure || (result && !result.answered);
  $('status').textContent = running ? t('testing', Math.floor(progress * 100)) : empty ? t('none') : t('done');
  $('counts').textContent = result && !running ? t('counts', result.tested, result.answered) : '';
  $('bar').style.transform = `scaleX(${running ? progress : 1})`;
  $('again').disabled = running;
  $('again').textContent = t('again');

  const best = b4[0] || b6[0];
  $('use').hidden = $('results').hidden = !best;
  if (!best) return;
  const p = best.provider;
  $('useNote').textContent = t('useNote', p.name);
  $('profile').href = `profiles/${p.id}.mobileconfig`;
  $('profile').textContent = t('iosButton', p.name);
  $('hostname').textContent = t('androidButton', p.dot);
  $('hostname').onclick = () => copy(p.dot);
  $('ios').hidden = android;
  $('android').hidden = apple;
  $('list4').replaceChildren(...table(result.v4));
  $('list6').replaceChildren(...table(result.v6));
}

async function run() {
  if (running) return;
  running = true;
  failure = false;
  progress = 0;
  result = null;
  render();
  // Phones slow a page down in the background, which would spoil the times.
  let interrupted = document.hidden;
  const watch = () => { interrupted ||= document.hidden; };
  document.addEventListener('visibilitychange', watch);
  try {
    const response = await fetch('servers.json');
    if (!response.ok) throw new Error(response.status);
    result = await optimize(await response.json(), {onProgress: value => {
      progress = value;
      $('status').textContent = t('testing', Math.floor(value * 100));
      $('bar').style.transform = `scaleX(${value})`;
    }});
  } catch (error) {
    console.error(error);
    failure = true;
  }
  document.removeEventListener('visibilitychange', watch);
  running = false;
  if (interrupted) {
    if (!document.hidden) return run();
    document.addEventListener('visibilitychange', run, {once: true});
  }
  render();
}

for (const [code, name] of Object.entries(LANGUAGES)) {
  const button = make('button', '', name);
  button.type = 'button';
  button.dataset.code = code;
  button.onclick = () => {
    language = code;
    try { localStorage.setItem('language', code); } catch { /* private browsing */ }
    render();
  };
  $('languages').append(button);
}
$('again').onclick = run;
run();
