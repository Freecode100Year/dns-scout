// Measures DNS servers from a browser. A page can't send plain DNS packets, so
// servers that offer DNS over HTTPS at their own IP address are asked that way
// (RFC 8484). The rest, already known to resolve honestly, are timed by how
// soon they turn away an HTTPS connection; see bin/update-countries.

export const DOMAINS = ['www.google.com', 'www.apple.com', 'www.wikipedia.org', 'www.amazon.com', 'github.com'];

export function dnsQuery(name) {
  const bytes = [0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0];
  for (const label of name.split('.')) bytes.push(label.length, ...[...label].map(c => c.charCodeAt(0)));
  bytes.push(0, 0, 1, 0, 1);
  return btoa(String.fromCharCode(...bytes)).replaceAll('+', '-').replaceAll('/', '_').replace(/=+$/, '');
}

// A reply (not a query) with no error and at least one record.
export function answered(buffer) {
  const b = new Uint8Array(buffer);
  return b.length > 12 && (b[2] & 0x80) !== 0 && (b[3] & 0x0f) === 0 && ((b[6] << 8) | b[7]) > 0;
}

// The time a quarter of the replies beat. Waiting behind other traffic only
// ever adds time, so on a busy network this says more about the server than
// the median does.
export function quartile(values) {
  const s = [...values].sort((a, b) => a - b), at = (s.length - 1) / 4, i = Math.floor(at);
  return s[i] + (at - i) * ((s[i + 1] ?? s[i]) - s[i]);
}

export function candidates(providers) {
  return providers.flatMap(p => [...p.v4.map(ip => [ip, 4]), ...p.v6.map(ip => [ip, 6])].map(([ip, family]) =>
    ({ip, family, provider: p, operator: p.operator || p.id, cors: p.cors, country: p.country, times: [], failed: 0})));
}

// Milliseconds until the server's reply began, or null if it didn't give one.
export async function ask(server, domain, timeout = 4000) {
  const host = server.family === 6 ? `[${server.ip}]` : server.ip;
  const abort = new AbortController();
  const timer = setTimeout(() => abort.abort(), timeout);
  try {
    const start = performance.now();
    // Servers without CORS headers can still be timed, but not read. Quad9 is
    // one of them: it sends the header only with a connection's first reply.
    const response = await fetch(`https://${host}/dns-query?dns=${dnsQuery(domain)}`, {
      mode: server.cors ? 'cors' : 'no-cors', cache: 'no-store', credentials: 'omit',
      referrerPolicy: 'no-referrer', headers: {accept: 'application/dns-message'}, signal: abort.signal,
    });
    const ms = performance.now() - start;
    if (server.cors && !(response.ok && answered(await response.arrayBuffer()))) return null;
    return ms;
  } catch {
    return null;
  } finally {
    clearTimeout(timer);
  }
}

// Milliseconds for one round trip to a server that turns HTTPS away.
export async function probe(server, timeout = 1500) {
  const host = server.family === 6 ? `[${server.ip}]` : server.ip;
  const abort = new AbortController();
  const timer = setTimeout(() => abort.abort(), timeout);
  const start = performance.now();
  try {
    await fetch(`https://${host}/`, {mode: 'no-cors', cache: 'no-store', credentials: 'omit',
                                     referrerPolicy: 'no-referrer', signal: abort.signal});
  } catch { /* being turned away is the point */ }
  clearTimeout(timer);
  if (abort.signal.aborted) return null;
  return (performance.now() - start) / (server.kind === 'cert' ? 2 : 1);
}

async function pool(items, size, work) {
  const queue = [...items];
  await Promise.all(Array.from({length: size}, async () => {
    while (queue.length) await work(queue.shift());
  }));
}

const faster = (a, b) => a.ms - b.ms || a.mean - b.mean;

function settle(server) {
  server.ms = server.times.length ? quartile(server.times) : null;
  server.mean = server.times.reduce((a, b) => a + b, 0) / (server.times.length || 1);
}

// Losing more than one query in seven isn't good enough to live with.
export function rank(servers) {
  return servers.filter(s => s.ms !== null && s.times.length / (s.times.length + s.failed) >= 0.8).sort(faster);
}

// The fastest, and the fastest run by somebody else, so that one operator's
// outage doesn't take both down.
export function pick(ranked) {
  const first = ranked[0];
  return first ? [first, ranked.find(s => s.operator !== first.operator) || ranked[1]].filter(Boolean) : [];
}

function shuffled(items) {
  const a = [...items];
  for (let i = a.length - 1; i > 0; i--) {
    const j = Math.floor(Math.random() * (i + 1));
    [a[i], a[j]] = [a[j], a[i]];
  }
  return a;
}

// The country's own servers come first and well-known ones from elsewhere only
// fill the gaps, whatever their speed. The pair itself is ordered by speed.
export function choose(ranked, country) {
  const own = ranked.filter(s => s.country === country), rest = ranked.filter(s => s.country !== country);
  const best = own.length > 1 ? pick(own) : [...own, ...pick(rest)].slice(0, 2);
  return {list: [...own, ...rest], best: best.sort(faster)};
}

export async function optimize(providers, {country = '', local = [], onProgress = () => {}, askFn = ask, probeFn = probe,
                                           rounds = 7, finalists = 6, patience = 10000} = {}) {
  const known = candidates(providers);
  const plain = local.map(({ip, name, kind}) => ({ip, kind, country, family: ip.includes(':') ? 6 : 4, provider: {name},
                                                  operator: name, times: [], failed: 0}));
  const tested = known.length + plain.length;
  const alive = [];
  const part = (from, to, count) => { let done = 0; return () => onProgress(from + (to - from) * Math.min(1, ++done / count)); };

  // The first query also opens the connection, so its time
  // isn't counted and it may take longer.
  let step = part(0, 0.2, known.length * 2);
  await pool(known, 20, async server => {
    if (await askFn(server, DOMAINS[0], 6000) !== null) alive.push(server);
    step();
  });
  const floor = {4: Infinity, 6: Infinity};
  const reached = [];
  await pool(alive, 6, async server => {
    const ms = await askFn(server, DOMAINS[1]);
    if (ms !== null) floor[server.family] = Math.min(floor[server.family], ms / 4);
    reached.push({server, ms: ms ?? Infinity});
    step();
  });

  // A connection also fails at once when the network has no IPv6 or can't reach
  // the server. That looks fast, so a family needs a server that truly answered,
  // and anything far quicker than the quickest of those isn't believed.
  const real = (server, ms) => ms !== null && ms >= floor[server.family];
  const deadline = performance.now() + patience;
  step = part(0.2, 0.5, plain.length || 1);
  await pool(shuffled(plain.filter(s => floor[s.family] < Infinity)), 32, async server => {
    if (performance.now() < deadline) {
      const ms = await probeFn(server);
      if (real(server, ms)) reached.push({server, ms});
    }
    step();
  });
  reached.sort((a, b) => a.ms - b.ms);
  // This country's servers that offer DNS over HTTPS all go on, joined by the
  // nearest few of its others and of those elsewhere.
  const own = s => s.country === country;
  const near = (family, test, count) =>
    reached.filter(r => r.server.family === family && test(r.server)).slice(0, count).map(r => r.server);
  const final = [4, 6].flatMap(f => [...near(f, s => own(s) && !s.kind), ...near(f, s => own(s) && s.kind, finalists),
                                     ...near(f, s => !own(s), finalists / 2)]);

  // Mobile networks speed up and slow down from one second to the next. Every
  // server is asked once a round, in a new order, so that hits them all alike.
  step = part(0.5, 1, final.length * rounds);
  for (let i = 0; i < rounds; i++) {
    await pool(shuffled(final), 8, async server => {
      let ms = server.kind ? await probeFn(server) : await askFn(server, DOMAINS[i % DOMAINS.length]);
      if (server.kind && !real(server, ms)) ms = null;
      if (ms === null) server.failed++; else server.times.push(ms);
      step();
    });
  }
  final.forEach(settle);

  const v4 = choose(rank(final.filter(s => s.family === 4)), country);
  const v6 = choose(rank(final.filter(s => s.family === 6)), country);
  onProgress(1);
  return {v4: v4.list, v6: v6.list, best4: v4.best, best6: v6.best, tested, answered: reached.length,
          encrypted: choose(rank(final.filter(s => !s.kind)), country).list[0] || null};
}

// Where this connection's IP address is registered: {country, ip}.
export async function locate(fetchFn = fetch) {
  const get = async url => {
    const response = await fetchFn(url, {cache: 'no-store', credentials: 'omit', referrerPolicy: 'no-referrer', signal: AbortSignal.timeout(6000)});
    if (!response.ok) throw new Error(`${url}: ${response.status}`);
    return response;
  };
  const valid = (country, ip) => {
    if (!/^[A-Z]{2}$/.test(country) || country === 'XX') throw new Error('unknown country');
    return {country, ip};
  };
  const trace = async () => {
    const text = await (await get('https://1.1.1.1/cdn-cgi/trace')).text();
    return valid(/^loc=(.*)$/m.exec(text)?.[1], /^ip=(.*)$/m.exec(text)?.[1]);
  };
  const json = async (url, key) => { const j = await (await get(url)).json(); return valid(j[key], j.ip); };
  for (const attempt of [trace, () => json('https://api.country.is/', 'country'), () => json('https://ipwho.is/', 'country_code')]) {
    try { return await attempt(); } catch { /* ask the next one */ }
  }
  return null;
}
