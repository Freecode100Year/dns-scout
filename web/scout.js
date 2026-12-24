// Measures DNS servers from a browser. A page can't send plain DNS packets,
// so each server is asked over HTTPS at its own IP address (RFC 8484).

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
    ({ip, family, provider: p, operator: p.operator || p.id, cors: p.cors, us: p.us, times: [], failed: 0})));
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

export async function optimize(providers, {onProgress = () => {}, askFn = ask, rounds = 7} = {}) {
  const all = candidates(providers);
  const alive = [];
  let done = 0, total = all.length * (rounds + 1);
  const step = () => onProgress(Math.min(1, ++done / total));

  // The first query also opens the connection, so its time
  // isn't counted and it may take longer.
  await pool(all, 20, async server => {
    if (await askFn(server, DOMAINS[0], 6000) !== null) alive.push(server);
    step();
  });
  total = all.length + alive.length * rounds;

  // Mobile networks speed up and slow down from one second to the next. Every
  // server is asked once a round, in a new order, so that hits them all alike.
  for (let i = 0; i < rounds; i++) {
    await pool(shuffled(alive), 6, async server => {
      const ms = await askFn(server, DOMAINS[i % DOMAINS.length]);
      if (ms === null) server.failed++; else server.times.push(ms);
      step();
    });
  }
  alive.forEach(settle);

  const v4 = rank(alive.filter(s => s.family === 4)), v6 = rank(alive.filter(s => s.family === 6));
  onProgress(1);
  return {v4, v6, tested: all.length, answered: alive.length, best4: pick(v4), best6: pick(v6)};
}
