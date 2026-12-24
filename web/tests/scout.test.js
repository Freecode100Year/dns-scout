import test from 'node:test';
import assert from 'node:assert/strict';
import {existsSync, readFileSync, readdirSync} from 'node:fs';
import {isIP} from 'node:net';
import {dnsQuery, answered, quartile, optimize, pick, rank, locate} from '../scout.js';
import {TEXT} from '../i18n.js';

const read = name => readFileSync(new URL(`../${name}`, import.meta.url), 'utf8');
const providers = JSON.parse(read('servers.json'));

test('queries are RFC 8484 wire format', () => {
  assert.equal(dnsQuery('example.com'), 'AAABAAABAAAAAAAAB2V4YW1wbGUDY29tAAABAAE');
});

test('only a successful reply with records counts', () => {
  const reply = (flags, code, count) => new Uint8Array([0, 0, flags, code, 0, 1, 0, count, 0, 0, 0, 0, 0]).buffer;
  assert.ok(answered(reply(0x81, 0x80, 1)));
  assert.ok(!answered(reply(0x01, 0x00, 1)));
  assert.ok(!answered(reply(0x81, 0x83, 1)));
  assert.ok(!answered(reply(0x81, 0x80, 0)));
});

test('lower quartile', () => { assert.equal(quartile([900, 1, 5, 9, 800]), 5); assert.equal(quartile([1, 2, 3]), 1.5); assert.equal(quartile([4]), 4); });

test('the alternate is run by someone else when possible', () => {
  const a = {operator: 'a'}, a2 = {operator: 'a'}, b = {operator: 'b'};
  assert.deepEqual(pick([a, a2, b]), [a, b]);
  assert.deepEqual(pick([a, a2]), [a, a2]);
  assert.deepEqual(pick([]), []);
});

test('unreliable servers are dropped', () => {
  assert.deepEqual(rank([{ms: 1, mean: 1, times: [1, 1, 1, 1, 1], failed: 2}]), []);
});

test('picks the fastest of each family and ignores the first, connecting query', async () => {
  const speed = {'9.9.9.9': 5, '8.8.8.8': 8, '2620:fe::fe': 6, '2606:4700:4700::1111': 7};
  const seen = new Set();
  const r = await optimize(providers, {country: 'US', askFn: async s => {
    if (!seen.has(s.ip)) { seen.add(s.ip); return 900; }
    return speed[s.ip] ?? 50;
  }});
  assert.deepEqual(r.best4.map(s => s.ip), ['9.9.9.9', '8.8.8.8']);
  assert.deepEqual(r.best6.map(s => s.ip), ['2620:fe::fe', '2606:4700:4700::1111']);
  assert.equal(r.best4[0].ms, 5);
});

test('a network without IPv6 still gets IPv4 results', async () => {
  const r = await optimize(providers, {askFn: async s => s.family === 6 ? null : 10});
  assert.equal(r.best4.length, 2);
  assert.deepEqual([r.best6, r.v6], [[], []]);
});

test('server data is complete and each provider has its profile', () => {
  const ips = providers.flatMap(p => [...p.v4, ...p.v6]);
  assert.equal(new Set(ips).size, ips.length);
  assert.ok(providers.filter(p => p.country === 'US').flatMap(p => p.v6).length >= 10);
  for (const p of providers) {
    assert.ok(p.v4.every(ip => isIP(ip) === 4) && p.v6.every(ip => isIP(ip) === 6), p.id);
    assert.ok(existsSync(new URL(`../profiles/${p.id}.mobileconfig`, import.meta.url)), p.id);
    const profile = read(`profiles/${p.id}.mobileconfig`);
    for (const value of [p.doh, ...p.v4, ...p.v6]) assert.ok(profile.includes(`<string>${value}</string>`), value);
  }
});

test('every language has every text', () => {
  const keys = Object.keys(TEXT.en).sort();
  for (const [code, text] of Object.entries(TEXT)) assert.deepEqual(Object.keys(text).sort(), keys, code);
});

const local = [{ip: '192.0.2.1', name: 'A', kind: 'refused'}, {ip: '192.0.2.2', name: 'A', kind: 'cert'},
               {ip: '192.0.2.3', name: 'B', kind: 'refused'}, {ip: '2001:db8::1', name: 'A', kind: 'refused'}];

test("the visitor's own country comes before faster servers elsewhere", async () => {
  const r = await optimize(providers, {country: 'BR', local, askFn: async () => 20,
                                       probeFn: async s => ({'192.0.2.1': 30, '192.0.2.2': 31, '192.0.2.3': 40})[s.ip] ?? 50});
  assert.deepEqual(r.best4.map(s => s.ip), ['192.0.2.1', '192.0.2.3']);
  assert.ok(r.best6.some(s => s.ip === '2001:db8::1') && r.best6.length === 2);
  assert.equal(r.tested, 43);
  assert.ok(r.encrypted.provider.doh);
  const us = await optimize(providers, {country: 'US', askFn: async s => s.country === 'US' ? 30 : 10});
  assert.equal(us.encrypted.country, 'US');
});

test('instant failures are not mistaken for fast servers', async () => {
  const noV6 = await optimize(providers, {country: 'BR', local, askFn: async s => s.family === 6 ? null : 20, probeFn: async s => s.family === 6 ? 1 : 30});
  assert.deepEqual(noV6.v6, []);
  const unreachable = await optimize(providers, {country: 'BR', local, askFn: async () => 40, probeFn: async () => 2});
  assert.ok(unreachable.v4.every(s => s.country !== 'BR'));
});

test('the country lookup falls back and rejects nonsense', async () => {
  const reply = body => ({ok: true, text: async () => body, json: async () => JSON.parse(body)});
  assert.deepEqual(await locate(async () => reply('ip=192.0.2.9\nloc=MX\n')), {country: 'MX', ip: '192.0.2.9'});
  assert.deepEqual(await locate(async url => url.includes('trace') ? reply('loc=XX\n') : reply('{"ip":"192.0.2.9","country":"ES"}')), {country: 'ES', ip: '192.0.2.9'});
  assert.equal(await locate(async () => { throw new Error('offline'); }), null);
});

test('country lists are well formed and leave out the known servers', () => {
  const known = new Set(providers.flatMap(p => [...p.v4, ...p.v6]));
  const files = readdirSync(new URL('../countries', import.meta.url));
  assert.ok(files.length > 50);
  for (const file of files) {
    assert.match(file, /^[A-Z]{2}\.json$/);
    for (const s of JSON.parse(read(`countries/${file}`))) assert.ok(isIP(s.ip) && !known.has(s.ip) && ['refused', 'cert'].includes(s.kind), `${file} ${s.ip}`);
  }
});

test('many near servers do not crowd out the well-known ones or encrypted DNS', async () => {
  const crowd = Array.from({length: 40}, (_, i) => ({ip: `198.51.100.${i}`, name: 'Crowd', kind: 'refused'}));
  const r = await optimize(providers, {country: 'US', local: crowd, askFn: async () => 20, probeFn: async () => 10});
  assert.ok(r.v4.some(s => s.ip === '8.8.8.8'));
  assert.equal(new Set(r.best4.map(s => s.operator)).size, 2);
  assert.equal(r.encrypted.country, 'US');
});
