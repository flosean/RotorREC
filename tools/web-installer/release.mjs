// Shared by the hosted configurator and the direct ESP32 installer.
// A release never controls the destination addresses or download host.
import { loadPackage, updateProblem } from '../web-configurator/protocol.mjs';
import { sha256 } from '../web-configurator/sha256.mjs';

export const boards = [
  { id: 'rotorrec_esp32c3', key: 'c3', chip: 'ESP32-C3', chipId: 5, size: '4MB', capacity: 0x1f0000, name: 'Waveshare ESP32-C3-Zero' },
  { id: 'rotorrec_esp32c6', key: 'c6', chip: 'ESP32-C6', chipId: 13, size: '8MB', capacity: 0x3f0000, name: 'Waveshare ESP32-C6-LCD-1.47' },
];

const stable = /^(0|[1-9]\d{0,5})\.(0|[1-9]\d{0,5})\.(0|[1-9]\d{0,5})$/;
export function compareVersion(installed, latest) {
  if (!stable.test(installed) || !stable.test(latest)) return null;
  const a = installed.split('.').map(Number), b = latest.split('.').map(Number);
  return Math.sign(a[0] - b[0] || a[1] - b[1] || a[2] - b[2]);
}

async function get(path, limit) {
  const response = await fetch(new URL('../firmware/' + path, import.meta.url), {
    cache: 'no-store', credentials: 'omit', redirect: 'error', signal: AbortSignal.timeout(30000),
  });
  if (!response.ok || Number(response.headers.get('content-length')) > limit)
    throw new Error('Firmware unavailable. Check your connection and retry.');
  const data = new Uint8Array(await response.arrayBuffer());
  if (!data.length || data.length > limit) throw new Error('Invalid download size.');
  return data;
}

export async function latestRelease() {
  const json = JSON.parse(new TextDecoder().decode(await get('latest.json', 16384)));
  if (json.schema !== 1 || !stable.test(json.version) || !json.boards)
    throw new Error('Invalid firmware catalog.');
  return json;
}

export async function verifiedFile(release, board, name, max) {
  const entry = release.boards[board.id]?.[name];
  if (!entry || !Number.isInteger(entry.size) || entry.size <= 0 || entry.size > max ||
      !/^[a-f0-9]{64}$/.test(entry.sha256)) throw new Error('Missing or invalid release data.');
  const data = await get(release.version + '/' + board.key + '/' + name, entry.size);
  const digest = Array.from(await sha256(data), b => b.toString(16).padStart(2, '0')).join('');
  if (entry.size !== data.length || digest !== entry.sha256) throw new Error('Download verification failed. Retry.');
  return data;
}

export async function getUpdate(release, board) {
  const pkg = await loadPackage(await verifiedFile(release, board, 'update.zip', 0x410000));
  const problem = updateProblem(pkg, { board: board.id, layout: 1, protocol: 1, capacity: board.capacity });
  if (problem || pkg.metadata.version !== release.version) throw new Error(problem || 'Unexpected firmware version.');
  return pkg;
}
