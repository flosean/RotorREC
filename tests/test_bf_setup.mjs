import test from 'node:test';
import assert from 'node:assert/strict';
import {osdReply} from './bf-osd-fixture.mjs';
import {AuxDetector, auxValues, modeRanges, recommendAux} from '../tools/web-configurator/aux-detection.mjs';
import {FlightSetup, MSP, MspParser, mspFrame, parseOsd, packPosition, unpackPosition} from '../tools/web-configurator/bf-setup.mjs';

function osd(positions = [0, 0, 0, 0]) {
  const bytes = new Uint8Array(191), view = new DataView(bytes.buffer);
  bytes[0] = 1; bytes[7] = 85; bytes[189] = 3; bytes[190] = 1;
  positions.forEach((raw, i) => view.setUint16(10 + (81 + i) * 2, raw, true)); return bytes;
}
class Flight extends FlightSetup {
  constructor(minor = 49) {
    super({});
    this.minor = minor;
    this.profile = 1;
    this.positions = [0xc800, 4096, 0, 0];
    this.armed = false; this.failsafe = false; this.calls = [];
  }
  async request(command, payload) {
    this.calls.push({command, payload});
    if (command === MSP.API) return Uint8Array.of(0, 1, this.minor);
    if (command === MSP.VARIANT) return new TextEncoder().encode('BTFL');
    if (command === MSP.BOXIDS) return Uint8Array.of(0, 27, 40);
    if (command === MSP.STATUS) { const b = new Uint8Array(22); b[16] = 5; b[17] = this.rxFailsafe ? 4 : 0; b[6] = Number(this.armed) | (Number(this.failsafe) << 1); return b; }
    if (command === MSP.OSD) return osdReply(this.positions, this.minor, this.profile, this.itemCount);
    if (command === MSP.CANVAS) return Uint8Array.of(53, 20);
    if (command === MSP.MODES) return Uint8Array.of(40, 1, 32, 48);
    if (command === MSP.SET_OSD) { assert.equal(payload[3], 1); this.positions[payload[0] - 81] = payload[1] | (payload[2] << 8); return new Uint8Array(); }
    if (command === MSP.SAVE) { this.saved = [...this.positions]; return new Uint8Array(); }
    throw Error('Unexpected command');
  }
}
test('MSPv2 framing accepts fragments and rejects CRC, errors and forbidden commands', () => {
  const packet = mspFrame(MSP.API, Uint8Array.of(0, 1, 47), '>'), parser = new MspParser();
  assert.deepEqual([...packet], [36,88,62,0,1,0,3,0,0,1,47,0x49]);
  const replies = []; for (const byte of packet) replies.push(...parser.feed(Uint8Array.of(byte)));
  assert.equal(replies.length, 1); assert.equal(replies[0].payload[2], 47);
  const bad = packet.slice(); bad[9] ^= 1; assert.equal(parser.feed(bad).length, 0);
  assert.equal(parser.feed(packet).length, 1);
  assert.equal(parser.feed(mspFrame(MSP.API, new Uint8Array(), '!'))[0].error, true);
  for (const command of [99, 200, 214, 68]) assert.throws(() => mspFrame(command));
});
test('OSD schema, HD coordinates, type bits and unrelated profile visibility are preserved', () => {
  const parsed = parseOsd(osd()); assert.equal(parsed.profile, 1); assert.equal(parsed.positions.length, 4);
  const packed = packPosition(0xf800, {x: 37, y: 19, enabled: false}, 1, {cols: 53, rows: 20});
  assert.deepEqual(unpackPosition(packed, 1), {x: 37, y: 19, enabled: false});
  assert.equal(packed & 0xf800, 0xf000);
  assert.throws(() => packPosition(0, {x: 38, y: 0, enabled: true}, 1, {cols: 53, rows: 20}));
  for (let length = 0; length < 191; length++) assert.throws(() => parseOsd(osd().subarray(0, length)));
});
for (const [minor, count, profile] of [[47, 86, 1], [48, 98, 2], [49, 88, 1], [49, 99, 3]]) {
  test(`API 1.${minor}, ${count} items: read, place messages, save once and verify profile ${profile}`, async () => {
    const fc = new Flight(minor);
    fc.itemCount = count; fc.profile = profile;
    const before = await fc.read();
    assert.equal(before.api, '1.' + minor);
    assert.equal(before.profile, profile);
    assert.equal(before.allPositions.length, count);
    assert.deepEqual(before.positions, fc.positions);
    assert.deepEqual(before.modes, [{id: 40, aux: 2, low: 1700, high: 2100}]);
    assert.ok(!fc.calls.some(c => [MSP.SET_OSD, MSP.SAVE].includes(c.command)));
    const rows = Array.from({length: 4}, (_, y) => ({x: 37, y, enabled: true}));
    const saved = await fc.apply(before, rows);
    assert.deepEqual(saved.positions, fc.saved);
    assert.equal(saved.allPositions[80], 0x1234);
    assert.equal(saved.allPositions.at(-1), 0xabcd);
    const expected = [0xc800, 4096, 0, 0].map((old, i) => old | (1 << (10 + profile)) | 0x405 | (i << 5));
    assert.deepEqual(saved.positions, expected);
    assert.deepEqual(fc.calls.filter(c => c.command === MSP.SET_OSD).map(c => [...c.payload]),
      expected.map((raw, i) => [81 + i, raw & 255, raw >> 8, 1]));
    assert.equal(fc.calls.filter(c => c.command === MSP.SAVE).length, 1);
    assert.ok(fc.calls.slice(fc.calls.findIndex(c => c.command === MSP.SAVE) + 1).some(c => c.command === MSP.OSD));
    for (let i = 0; i < fc.calls.length; i++) if ([MSP.SET_OSD, MSP.SAVE].includes(fc.calls[i].command))
      assert.equal(fc.calls[i - 1].command, MSP.STATUS);
  });
}
test('reject unknown API versions, non-Betaflight and legacy VTX layout without writing', async () => {
  for (const value of [46, 50, 'variant', 'vtx']) {
    const fc = new Flight(typeof value === 'number' ? value : 49), request = fc.request.bind(fc);
    fc.request = async (command, payload) => {
      const result = await request(command, payload);
      if (value === 'variant' && command === MSP.VARIANT) return new TextEncoder().encode('INAV');
      if (value === 'vtx' && command === MSP.OSD) result[7] = 80;
      return result;
    };
    await assert.rejects(fc.read(), value === 'vtx' ? /Custom Message/ : /supports only/);
    assert.ok(!fc.calls.some(c => [MSP.SET_OSD, MSP.SAVE].includes(c.command)));
  }
});
test('API change between preview and apply requires a new read before writing', async () => {
  const fc = new Flight(48), before = await fc.read();
  fc.minor = 49;
  await assert.rejects(fc.apply(before, Array.from({length: 4}, (_, y) => ({x: 1, y, enabled: true}))), /configuration changed/);
  assert.ok(!fc.calls.some(c => [MSP.SET_OSD, MSP.SAVE].includes(c.command)));
});
test('unchanged rows skip both OSD writes and EEPROM save', async () => {
  const fc = new Flight(), before = await fc.read();
  const rows = before.positions.map(raw => unpackPosition(raw, before.profile));
  assert.deepEqual(await fc.apply(before, rows), before);
  assert.ok(!fc.calls.some(c => [MSP.SET_OSD, MSP.SAVE].includes(c.command)));
});
test('armed, failsafe, stale proposals and overlapping rows do not write', async () => {
  const rows = Array.from({length: 4}, (_, y) => ({x: 1, y, enabled: true}));
  for (const mode of ['armed', 'failsafe', 'rxFailsafe', 'stale', 'overlap']) {
    const fc = new Flight(), before = await fc.read(); fc.calls = [];
    if (mode === 'armed') fc.armed = true;
    if (mode === 'failsafe') fc.failsafe = true;
    if (mode === 'rxFailsafe') fc.rxFailsafe = true;
    if (mode === 'stale') fc.positions[0]++;
    await assert.rejects(fc.apply(before, mode === 'overlap' ? [rows[0], rows[0], ...rows.slice(2)] : rows));
    assert.ok(!fc.calls.some(c => [MSP.SET_OSD, MSP.SAVE].includes(c.command)));
  }
});
test('transport exceptions stop later commands until a fresh connection', async () => {
  for (const stage of ['write', 'read']) {
    let writes = 0;
    const fc = new FlightSetup({write: async () => { writes++; if (stage === 'write') throw Error('USB removed'); }, read: async () => { throw Error('USB removed'); }});
    await assert.rejects(fc.request(MSP.STATUS), /USB removed/);
    await assert.rejects(fc.request(MSP.SAVE), /unknown outcome/);
    assert.equal(writes, 1);
  }
});

test('unknown protocol and unterminated mode maps are rejected before writes', async () => {
  const fc = new Flight(), original = fc.request.bind(fc);
  fc.request = async (command, payload) => command === MSP.API ? Uint8Array.of(1, 1, 47) : original(command, payload);
  await assert.rejects(fc.read(), /supports only/);
  const ids = Uint8Array.from({length: 128}, (_, i) => i);
  fc.request = async (command, payload) => command === MSP.BOXIDS ? ids.slice(payload[0] * 32, (payload[0] + 1) * 32) : original(command, payload);
  assert.deepEqual(await fc.groundState(), {armed: false, failsafe: false});
  const valid = fc.request;
  fc.request = async (command, payload) => command === MSP.BOXIDS && payload[0] === 4 ? Uint8Array.of(129) : valid(command, payload);
  await assert.rejects(fc.groundState(), /Invalid flight controller mode map/);
  assert.ok(!fc.calls.some(c => [MSP.SET_OSD, MSP.SAVE].includes(c.command)));
});
test('an ARM change during application prevents remaining writes and EEPROM save', async () => {
  const fc = new Flight(), before = await fc.read(), request = fc.request.bind(fc);
  fc.request = async (command, payload) => { const result = await request(command, payload); if (command === MSP.SET_OSD) fc.armed = true; return result; };
  await assert.rejects(fc.apply(before, Array.from({length: 4}, (_, y) => ({x: 1, y, enabled: true}))), /power-cycle/);
  assert.equal(fc.uncertain, true);
  assert.equal(fc.calls.filter(c => c.command === MSP.SET_OSD).length, 1);
  assert.equal(fc.saved, undefined);
});
test('API 1.49 rejects a position mismatch before and after EEPROM save', async () => {
  for (const afterSave of [false, true]) {
    const fc = new Flight(49), before = await fc.read(), request = fc.request.bind(fc);
    fc.request = async (command, payload) => {
      const result = await request(command, payload);
      if (command === MSP.OSD && (afterSave ? fc.saved : fc.positions[0] !== before.positions[0]))
        result[10 + 81 * 2] ^= 1;
      return result;
    };
    const rows = Array.from({length: 4}, (_, y) => ({x: 1, y, enabled: true}));
    await assert.rejects(fc.apply(before, rows), afterSave ? /saved OSD positions/ : /Save was skipped/);
    assert.equal(fc.calls.filter(c => c.command === MSP.SAVE).length, afterSave ? 1 : 0);
    assert.equal(fc.uncertain, true);
  }
});
test('lost SAVE reply warns that persistence is unconfirmed and stops verification', async () => {
  const fc = new Flight(), before = await fc.read(), request = fc.request.bind(fc);
  fc.request = async (command, payload) => {
    const result = await request(command, payload);
    if (command === MSP.SAVE) throw Error('USB removed');
    return result;
  };
  await assert.rejects(fc.apply(before, Array.from({length: 4}, (_, y) => ({x: 1, y, enabled: true}))), /USB removed.*power-cycle/s);
  assert.equal(fc.uncertain, true);
  assert.equal(fc.calls.at(-1).command, MSP.SAVE);
});

function receiver(...channels) {
  return Uint8Array.from([1500, 1250, 1900, 1000, ...channels].flatMap(v => [v & 255, v >> 8]));
}
test('MSP_RC parses little-endian AUX1–14 after the sticks and rejects incomplete or impossible frames', () => {
  assert.equal(MSP.RC, 105);
  assert.equal(MSP.MODES_EXTRA, 238);
  const v = [988, 1500, 2012, ...Array(11).fill(1200)];
  assert.deepEqual(auxValues(Uint8Array.of(42, ...receiver(...v)).subarray(1)), v);
  for (const invalid of [receiver(), receiver(1000).slice(0, 9), receiver(1000, 2000).slice(0, 11),
    receiver(0), receiver(65535), receiver(...v, 1000)]) assert.throws(() => auxValues(invalid), /AUX/);
  for (const command of [35, 200, 214, 239]) assert.throws(() => mspFrame(command));
});

test('AUX needs stable OFF, recording position and return, ignoring noise and isolated spikes', () => {
  for (const [off, on] of [[988, 2012], [2012, 988], [1000, 1500], [1500, 2000]]) {
    const d = new AuxDetector();
    for (const v of [off + 8, off - 10, off]) assert.equal(d.push([1200, v], []), undefined);
    for (const v of [on, off, off, off, on, on - 10]) assert.equal(d.push([1205, v], []), undefined);
    assert.equal(d.phase, 'on');
    d.push([1193, on], [41]);
    assert.equal(d.phase, 'return');
    d.push([1200, off + 3], []);
    assert.equal(d.push([1201, off], []), undefined);
    assert.deepEqual(d.push([1195, off - 3], []), {aux: 2, off, on, before: [], during: [41], after: []});
  }
});
test('mixed channels, a third stable position and changing channel counts cannot produce a match', () => {
  for (const bad of [[1800, 2000], [2000], [1500, 1000]]) {
    const d = new AuxDetector();
    for (const v of [1000, 1000, 1000, 2000, 2000, 2000]) d.push([v, 1000], []);
    assert.throws(() => { for (let i = 0; i < 3; i++) d.push(bad, []); }, /Multiple|count|two positions/);
  }
});
const offOn = {aux: 2, off: 1000, on: 2000, before: [], during: [], after: []};
const available = [0, 27, 40, 41, 42, 43];
test('suggest a visible unused USER, avoiding linked modes, hidden USER IDs and occupied channels', () => {
  const modes = modeRanges(Uint8Array.of(40,0,10,33, 41,0,0,0), Uint8Array.of(2,40,0,0,41,0,42));
  for (const [off, on, low, high] of [[1000,2000,1700,2100], [2000,1000,900,1300], [2000,1500,1300,1700]]) {
    assert.deepEqual(recommendAux({...offOn, off, on}, available, modes),
      {kind:'suggested', labels:[], user:'USER4', low, high});
  }
  assert.equal(recommendAux(offOn, [0,27], []).kind, 'review');
  assert.equal(recommendAux(offOn, [0,27,41], modes).kind, 'review');
  for (const id of [0, 27, 36, 46, 55]) {
    const r = recommendAux(offOn, available, [{id, aux:2, low:900, high:1200}]);
    assert.equal(r.kind, 'review');
    assert.equal(r.user, undefined);
  }
  for (const extra of [[], [0], [1,0,0,0], [1,40,2,0]])
    assert.throws(() => modeRanges(Uint8Array.of(40,0,0,48), Uint8Array.from(extra)));
  assert.throws(() => modeRanges(Uint8Array.of(40,0,0,49), Uint8Array.of(1,40,0,0)));
});
test('only a single matching range with actual USER activation in the expected direction is verified', () => {
  const m = {id:40, aux:2, low:1700, high:2100}, sample = {...offOn, during:[40]};
  assert.equal(recommendAux(sample, available, [m]).kind, 'verified');
  for (const other of [offOn, {...sample, after:[40]}, {...sample, during:[40,41]}, {...sample, on:1500}])
    assert.equal(recommendAux(other, available, [m]).kind, 'review');
  for (const modes of [[m, m], [m, {...m, id:27}], [{...m,and:true}], [m,{id:1,linked:40}]])
    assert.equal(recommendAux(sample, available, modes).kind, 'review');
  assert.equal(recommendAux(sample, available, []).kind, 'review');
});
test('suggested ranges stay on Betaflight steps and separate measured endpoints', () => {
  for (let off=750; off<=2250; off+=10) for (let on=750; on<=2250; on+=10) {
    if (Math.abs(on-off) < 250) continue;
    const r = recommendAux({...offOn, off, on}, available, []);
    if (r.kind === 'review') continue;
    const active = v => (r.low === 900 || v >= r.low) && (r.high === 2100 || v < r.high);
    assert.ok(r.low >= 900 && r.high <= 2100 && r.low < r.high && !(r.low%25) && !(r.high%25));
    assert.ok(active(on) && !active(off));
  }
});

test('AUX detection stops on ARM, failsafe, RX loss, malformed RC, cancel or timeout without writes', async () => {
  for (const fault of ['armed', 'failsafe', 'rxFailsafe', 'short', 'cancel', 'timeout']) {
    const fc = new Flight(), controller = new AbortController(), request = fc.request.bind(fc);
    fc.request = async (command, payload) => {
      if (command !== MSP.RC) return request(command, payload);
      fc.calls.push({command});
      fc[fault] = true;
      if (fault === 'cancel') controller.abort();
      return fault === 'short' ? receiver() : receiver(1000);
    };
    const task = fc.detectAux(controller.signal, () => {}, fault === 'timeout' ? 0 : 1000);
    if (fault === 'cancel') assert.equal(await task, null);
    else await assert.rejects(task, /armed or in failsafe|No valid AUX|timed out/);
    assert.ok(fc.calls.every(c => [1,2,101,105,119].includes(c.command)));
  }
});
