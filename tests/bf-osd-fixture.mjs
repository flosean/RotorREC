// Synthetic USB MSP_OSD_CONFIG replies based on BF osd/osd.h and msp/msp.c.
// 1.48 and 1.49 can append optional items after the Custom Messages.
export function osdReply(positions, minor, profile = 1, count = {47: 86, 48: 98, 49: 99}[minor]) {
  const stats = 10 + 2 * count;
  const timers = stats + 1 + 31;
  const profiles = timers + 1 + 2 * 2 + 7; // two timers, legacy and current warning fields
  const bytes = new Uint8Array(profiles + 2 + 7); // overlay, frame size and two alarms follow
  const view = new DataView(bytes.buffer);
  bytes[0] = 1;
  bytes[7] = count;
  view.setUint16(10 + 80 * 2, 0x1234, true);
  positions.forEach((raw, i) => view.setUint16(10 + (81 + i) * 2, raw, true));
  view.setUint16(10 + (count - 1) * 2, 0xabcd, true);
  bytes[stats] = 31;
  bytes[timers] = 2;
  bytes[profiles] = 3;
  bytes[profiles + 1] = profile;
  return bytes;
}
