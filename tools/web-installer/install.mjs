import { ESPLoader, Transport, ESPRESSIF_VID, USB_JTAG_SERIAL_PID } from './esptool.js';
import { latestRelease } from './release.mjs';
import { detectBoard, prepareInstall, writeInstall } from './flash.mjs';

const $ = id => document.getElementById(id);
let session, writing = false;
const supported = isSecureContext && !!navigator.serial;

function status(text, type = '') {
  $('status').textContent = text;
  $('status').className = type;
}
async function close(active, reset) {
  if (session !== active) return;
  session = null;
  $('detected').hidden = true;
  $('confirm').checked = false;
  $('install').disabled = true;
  if (reset) await active.loader.after('hard_reset').catch(() => {});
  if (active.port.readable || active.port.writable) await active.transport.disconnect().catch(() => {});
  $('detect-row').hidden = false;
  $('detect').disabled = false;
}

if (supported) {
  $('detect').disabled = false;
  status('Connect the ESP32 with a USB data cable, then select its USB Serial/JTAG port.');
  navigator.serial.addEventListener('disconnect', event => {
    if (!session || (session.port !== event.target && session.port !== event.port)) return;
    session.lost = true;
    if (!writing) {
      close(session, false);
      status('USB disconnected. Reconnect and detect the board again.', 'error');
    }
  });
}
$('detect').onclick = async () => {
  if (session) return;
  $('detect').disabled = true;
  $('finish').hidden = $('progress').hidden = true;
  status('Select the ESP32 USB Serial/JTAG port.');
  let active;
  try {
    const port = await navigator.serial.requestPort({ filters: [
      { usbVendorId: ESPRESSIF_VID, usbProductId: USB_JTAG_SERIAL_PID },
    ] });
    const transport = new Transport(port);
    const loader = new ESPLoader({ transport, baudrate: 115200, romBaudrate: 115200,
      terminal: { clean() {}, writeLine() {}, write() {} } });
    active = session = { port, transport, loader };
    status('Reading chip and flash capacity…');
    const board = await detectBoard(loader);
    if (session !== active) return;
    active.board = board;
    status('Checking the latest stable release…');
    const release = await latestRelease();
    const files = await prepareInstall(board, release);
    if (session !== active) return;
    Object.assign(active, { files, release });
    $('chip').textContent = board.chip;
    $('size').textContent = board.size;
    $('model').textContent = board.name;
    $('target').textContent = 'v' + release.version;
    $('install').textContent = 'Install v' + release.version;
    $('install').disabled = true;
    $('confirm').checked = false;
    $('confirm').disabled = $('cancel-install').disabled = false;
    $('detect-row').hidden = true;
    $('detected').hidden = false;
    status('Download verified. No firmware has been written.');
  } catch (error) {
    if (active && active !== session) return;
    if (active) await close(active, !!active.board);
    $('detect').disabled = false;
    status(error.name === 'NotFoundError' ? 'No port selected. Choose the ESP32 port when ready.' :
      error.message + ' Check the cable and internet connection, then retry.', 'error');
  }
};
$('confirm').onchange = () => { $('install').disabled = !$('confirm').checked || writing; };
$('cancel-install').onclick = async () => {
  if (!session || writing) return;
  await close(session, true);
  status('Installation canceled. No firmware was written.');
};
$('install').onclick = async () => {
  if (!session?.files || writing || !$('confirm').checked) return;
  const active = session;
  writing = true;
  $('install').disabled = $('cancel-install').disabled = $('confirm').disabled = true;
  $('progress').hidden = false;
  $('progress').value = 0;
  status('Writing and verifying firmware… Keep the cable connected and this tab open.');
  try {
    await writeInstall(active.loader, active.board, active.files, value => { $('progress').value = value; });
    if (active.lost) throw new Error('USB disconnected.');
    await close(active, true);
    $('finish').hidden = false;
    status('Flash verified. Restart with BOOT released and check the board starts normally. Use the flight controller USB port for setup.', 'success');
  } catch (error) {
    await close(active, false);
    status('Installation not confirmed. ' + error.message + ' Enter download mode and reinstall before use.', 'error');
  } finally { writing = false; }
};
window.addEventListener('beforeunload', event => {
  if (writing) { event.preventDefault(); event.returnValue = ''; }
});
