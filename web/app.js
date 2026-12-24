import {locate, optimize} from './scout.js';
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

let language = preferred(), place, result = null, running = false, progress = 0, failure = false;
const t = (key, ...args) => TEXT[language][key].replace(/\{(\d)\}/g, (_, i) => args[i]);
const countryName = code => {
  try { return new Intl.DisplayNames([language], {type: 'region'}).of(code); } catch { return code; }
};
const ms = server => `${Math.max(1, Math.round(server.ms))} ms`;

const apple = /iPhone|iPad|iPod/.test(navigator.userAgent) || (/Macintosh/.test(navigator.userAgent) && navigator.maxTouchPoints > 1);
const android = /Android/.test(navigator.userAgent);

let toastTimer;
async function copy(text) {
  let message = t('copied', text);
  try {
    await navigator.clipboard.writeText(text);
  } catch {
    // Browsers built into other apps often lack the clipboard API.
    const box = make('textarea', 'offscreen', '');
    box.value = text;
    box.readOnly = true;
    document.body.append(box);
    box.select();
    if (!document.execCommand('copy')) message = t('copyFailed');
    box.remove();
  }
  $('toast').textContent = message;
  $('toast').classList.add('show');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => $('toast').classList.remove('show'), 2000);
}

function copyButton(ip) {
  const button = make('button', 'copy', t('copy'));
  button.type = 'button';
  button.setAttribute('aria-label', `${t('copy')} ${ip}`);
  button.onclick = () => copy(ip);
  return button;
}

function card(label, server, empty) {
  const box = make('div', server ? 'card' : 'card empty');
  const middle = make('span', 'middle');
  middle.append(make('span', 'ip', server ? server.ip : empty), make('span', 'name', server ? server.provider.name : ''));
  box.append(make('span', 'label', label), middle, make('span', 'ms', server ? ms(server) : ''));
  if (server) box.append(copyButton(server.ip));
  return box;
}

function table(servers) {
  return servers.map(s => {
    const row = make('li', '');
    const middle = make('span', 'middle');
    middle.append(make('span', 'ip', s.ip), make('span', 'name', s.provider.name + (s.country !== place?.country ? ` · ${t('elsewhere')}` : '')));
    row.append(middle, make('span', 'ms', ms(s)), copyButton(s.ip));
    return row;
  });
}

function render() {
  document.documentElement.lang = language;
  document.title = t('title');
  for (const node of document.querySelectorAll('[data-t]')) node.textContent = t(node.dataset.t);
  $('place').textContent = place ? countryName(place.country) : t('title');
  $('ip').textContent = place === undefined ? t('locating') : place === null ? t('unknown') : place.ip ? t('subtitle', place.ip) : '';
  for (const button of $('languages').children) button.setAttribute('aria-pressed', button.dataset.code === language);

  const b4 = result?.best4 || [], b6 = result?.best6 || [];
  const none4 = result ? t('noReply') : '…', none6 = result ? t(result.v6.length ? 'noReply' : 'noV6') : '…';
  $('cards').replaceChildren(card(t('v41'), b4[0], none4), card(t('v42'), b4[1], none4),
                             card(t('v61'), b6[0], none6), card(t('v62'), b6[1], none6));

  const empty = failure || (result && !result.answered);
  $('status').textContent = running ? t('testing', Math.floor(progress * 100)) : empty ? t('none') : t('done');
  $('counts').textContent = result && !running ? t('counts', result.tested, result.answered) : '';
  const outside = place && result && [...b4, ...b6].some(s => s.country !== place.country);
  $('sparse').hidden = !outside;
  $('sparse').textContent = outside ? t('sparse', countryName(place.country)) : '';
  $('bar').style.transform = `scaleX(${running ? progress : 1})`;
  $('again').disabled = running;
  $('again').textContent = t('again');

  $('results').hidden = !b4.length && !b6.length;
  $('use').hidden = !result?.encrypted;
  if (!result?.encrypted) return;
  const p = result.encrypted.provider;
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
  place = undefined;
  render();
  // Phones slow a page down in the background, which would spoil the times.
  let interrupted = document.hidden;
  const watch = () => { interrupted ||= document.hidden; };
  document.addEventListener('visibilitychange', watch);
  try {
    const [response, found] = await Promise.all([fetch('servers.json'), locate()]);
    if (!response.ok) throw new Error(response.status);
    // ?country=DE tests another country's list.
    const asked = new URLSearchParams(location.search).get('country')?.toUpperCase();
    place = /^[A-Z]{2}$/.test(asked) ? {country: asked, ip: found?.ip} : found;
    render();
    const list = place && await fetch(`countries/${place.country}.json`);
    // Countries without a list have no file.
    const local = list?.ok ? await list.json() : [];
    result = await optimize(await response.json(), {country: place?.country, local, onProgress: value => {
      progress = value;
      $('status').textContent = t('testing', Math.floor(value * 100));
      $('bar').style.transform = `scaleX(${value})`;
    }});
  } catch (error) {
    console.error(error);
    failure = true;
    place ??= null;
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
