// MSP_RC contains four primary controls followed by AUX1–14, in microseconds.
export function auxValues(payload) {
  if (payload.length < 10 || payload.length > 36 || payload.length % 2)
    throw new Error('No valid AUX channels. Check the receiver and radio link.');
  const data = new DataView(payload.buffer, payload.byteOffset, payload.byteLength);
  const values = Array.from({length: payload.length / 2 - 4}, (_, i) => data.getUint16(8 + i * 2, true));
  if (values.some(v => v < 750 || v > 2250)) throw new Error('Invalid AUX reading. Check the receiver and try again.');
  return values;
}

// A missed gesture leaves the flight controller connection and OSD draft valid.
export class AuxRetry extends Error {}

// Require stable OFF → ON → OFF. Ignore stick motion and small changes in trim.
// Reject a second moving channel even if it moves after the first one returns.
export class AuxDetector {
  samples = [];
  phase = 'baseline';
  push(values, activeUsers) {
    const reference = this.off?.values ?? this.samples[0] ?? values;
    if (reference.length !== values.length) throw new Error('Receiver channel count changed. Try again.');
    if (this.off) {
      for (const [i, value] of values.entries()) {
        if (Math.abs(value - reference[i]) < 150) continue;
        if (this.index != null && this.index !== i)
          throw new AuxRetry('Multiple AUX channels moved. Check radio mixes and move only one switch.');
        this.index = i;
      }
    }
    this.samples.push(values);
    if (this.samples.length > 3) this.samples.shift();
    if (this.samples.length < 3) return;
    const stable = i => {
      const window = this.samples.map(s => s[i]);
      return Math.max(...window) - Math.min(...window) <= 40;
    };
    if (!this.off) {
      if (!values.every((_, i) => stable(i))) return;
      this.off = {values, activeUsers};
      this.phase = 'on';
      return;
    }
    const i = this.index;
    if (i == null || !stable(i)) return;
    const off = reference[i], position = values[i];
    if (this.phase === 'on' && Math.abs(position - off) >= 250) {
      this.on = {position, activeUsers};
      this.phase = 'return';
    } else if (this.phase === 'return') {
      if (Math.abs(position - off) <= 60) {
        return {aux: i + 1, off, on: this.on.position, before: this.off.activeUsers,
          during: this.on.activeUsers, after: activeUsers};
      }
      if (Math.abs(position - this.on.position) >= 150)
        throw new AuxRetry('More than two positions held. Try again using just the OFF and recording positions.');
    }
  }
}

export function modeRanges(raw, extra) {
  if (raw.length % 4 || (extra && (!raw.length || extra[0] !== raw.length / 4 || extra.length !== 1 + extra[0] * 3)))
    throw new Error('Incomplete Betaflight Modes data.');
  const result = [];
  for (let i = 0, j = 1; i < raw.length; i += 4, j += 3) {
    const [id, channel, start, end] = raw.subarray(i, i + 4);
    const linked = extra?.[j + 2] || 0;
    if (extra && (extra[j] !== id || extra[j + 1] > 1 || start > end || end > 48 || (start < end && channel >= 14)))
      throw new Error('Invalid Betaflight mode range. Check Modes and retry.');
    if (start < end || linked) {
      const mode = {id, aux: channel + 1, low: 900 + start * 25, high: 900 + end * 25};
      if (extra) Object.assign(mode, {linked, and: !!extra[j + 1]});
      result.push(mode);
    }
  }
  return result;
}

const users = [40, 41, 42, 43];
export function modeName(id) {
  return users.includes(id) ? 'USER' + (id - 39) : ({
    0: 'ARM', 1: 'ANGLE', 2: 'HORIZON', 13: 'BEEPER', 27: 'FAILSAFE', 28: 'AIR MODE',
    35: 'FLIP OVER AFTER CRASH', 36: 'PREARM', 39: 'VTX PIT MODE', 46: 'GPS RESCUE'
  })[id] ?? 'Mode ID ' + id;
}

export function recommendAux(result, ids, modes) {
  const {aux, off, on, before, during, after} = result;
  const assigned = modes.filter(m => !m.linked && m.aux === aux);
  const labels = assigned.map(m => modeName(m.id) + ' ' + m.low + '–' + m.high);
  const review = reason => ({kind: 'review', labels, reason});
  const toggled = users.filter(id => before.includes(id) !== during.includes(id) || before.includes(id) !== after.includes(id));
  if (assigned.length) {
    const m = assigned[0], id = m.id;
    if (assigned.length !== 1 || !users.includes(id))
      return review('This channel is already assigned. Choose a separate recording switch.');
    if (!ids.includes(id) || m.and || modes.some(other => other !== m && (other.id === id || other.linked === id)))
      return review('Check the linked, shared or unavailable USER mode in Betaflight before using it.');
    const inRange = v => (m.low === 900 || v >= m.low) && (m.high === 2100 || v < m.high);
    if (inRange(off) || !inRange(on) || before.includes(id) || !during.includes(id) || after.includes(id) || toggled.length !== 1)
      return review('The USER mode did not follow OFF → ON → OFF as expected. Check the range and switch direction.');
    return {kind: 'verified', labels, user: modeName(id), low: m.low, high: m.high};
  }
  if (toggled.length) return review('Another USER mode changed during detection. Check the radio and Modes.');
  const free = users.find(id => ids.includes(id) && !before.includes(id) && !modes.some(m => m.id === id || m.linked === id));
  if (!free) return review('No unused USER mode is visible. Check Modes and PINIO assignments in Betaflight.');
  // Prefer familiar switch bands. Use 25 µs steps for custom radio endpoints.
  for (const [low, high] of [[900, 1300], [1300, 1700], [1700, 2100]]) {
    if ((low === 900 || on >= low + 75) && (high === 2100 || on <= high - 75) &&
        ((low !== 900 && off < low - 75) || (high !== 2100 && off > high + 75)))
      return {kind: 'suggested', labels, user: modeName(free), low, high};
  }
  const center = Math.round(on / 25) * 25;
  const low = Math.max(900, center - 175), high = Math.min(2100, center + 175);
  if (low >= high || (low === 900 || off >= low - 40) && (high === 2100 || off <= high + 40))
    return review('The two positions are too close to the range limits. Check the channel endpoints.');
  return {kind: 'suggested', labels, user: modeName(free), low, high};
}
