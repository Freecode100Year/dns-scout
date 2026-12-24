import test from 'node:test';
import assert from 'node:assert/strict';
import {existsSync, readFileSync} from 'node:fs';
import {isIP} from 'node:net';
import {dnsQuery, answered, quartile, optimize, pick, rank} from '../scout.js';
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
  const r = await optimize(providers, {askFn: async s => {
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
  assert.ok(providers.filter(p => p.us).flatMap(p => p.v6).length >= 10);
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
