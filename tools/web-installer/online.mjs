import { attachFirmwarePanel } from '../web-configurator/app.mjs';
import { updateProblem } from '../web-configurator/protocol.mjs';
import { boards, compareVersion, getUpdate, latestRelease } from './release.mjs';

const $ = id => document.getElementById(id);
const section = $('firmware-section');
let device, locked, writing, checkedDevice, ready;
let generation = 0;

function controls() {
  $('automatic-update').hidden = !ready || writing;
  $('automatic-update').disabled = locked || !ready || !!updateProblem(ready, device);
  $('check-again').disabled = locked || !device;
  $('check-again').hidden = writing;
  $('cancel').hidden = $('progress-text').hidden = $('progress').hidden = !writing;
  $('release-panel').hidden = !device;
  $('available').hidden = !ready || writing;
}

function show(message, pkg = null) {
  ready = pkg;
  $('release-status').textContent = message;
  if (ready) {
    $('available').textContent = 'Update available · v' + ready.metadata.version + ' →';
    $('automatic-update').textContent = 'Update to v' + ready.metadata.version;
  }
  controls();
}

async function check() {
  // Polls replace the status object. Ignore delayed responses from an old session.
  const ticket = ++generation;
  const board = boards.find(b => b.id === device?.board);
  if (!device) return show('');
  if (!board) return show('No automatic download for this board. Use a matching local ZIP.');
  if (device.protocol !== 1 || device.layout !== 1 || device.capacity !== board.capacity)
    return show('Unrecognized partition layout or update protocol. Check the board before using USB recovery.');
  show('Checking the latest release…');
  try {
    const release = await latestRelease();
    if (ticket !== generation) return;
    const version = release.version;
    const difference = compareVersion(device.version, version);
    const description = board.name + ' · v' + device.version;
    if (difference === null) return show(description + ' · Custom version. Use a local ZIP.');
    if (difference > 0) return show(description + ' is newer than the published release.');
    if (difference === 0) {
      const same = device.elf_sha256 === release.boards[board.id]?.elf_sha256;
      return show(description + (same ? ' · Up to date' : ' · Latest version number. Build identity differs or is unavailable. Use a local ZIP to reinstall.'));
    }
    show(description + ' · Verifying v' + version + '…');
    const pkg = await getUpdate(release, board);
    if (ticket !== generation) return;
    const reason = updateProblem(pkg, device);
    if (reason) return show(reason);
    show(description + ' → v' + version + ' · SHA-256 verified', pkg);
  } catch (error) {
    if (ticket === generation) show('Could not verify the latest release. Check your connection and try again, or use a local ZIP.');
  }
}

const update = attachFirmwarePanel((status, blocked, updating) => {
  device = status;
  locked = blocked;
  writing = updating;
  const key = status && [status.board, status.version, status.elf_sha256, status.capacity, status.layout, status.protocol].join(':');
  if (key !== checkedDevice) {
    checkedDevice = key;
    check();
  } else controls();
});

if (update) {
  $('install-link').hidden = false;
  $('check-again').onclick = () => {
    $('local-package').open = false;
    check();
  };
  $('automatic-update').onclick = () => {
    if (locked || !ready || !device || updateProblem(ready, device)) return;
    const board = boards.find(b => b.id === device.board);
    if (confirm('Update ' + board.name + ' from v' + device.version + ' to v' + ready.metadata.version +
        '? The module will restart and reload all settings. Unsaved edits will be lost. Keep power connected.')) {
      update(ready, device);
    }
  };
  // A local file remains a deliberate alternative, especially for recovery.
  $('package').addEventListener('change', () => {
    generation++;
    show('Using a local package. Check again to switch back to the latest release.');
  });
}
