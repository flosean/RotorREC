import { Client, CMD, decodeSettings, decodeControl, enterPassthrough, loadPackage, sleep } from './protocol.mjs';
import { SerialTransport } from './serial.mjs';
import { HttpTransport } from './http.mjs';

const $ = id => document.getElementById(id);
const ACTION2 = 2, NANO = 4;
const phases = ['Starting', 'Idle', 'Searching for camera', 'Awaiting confirmation', 'Connecting to Action 2', 'Confirm pairing on camera', 'Waiting for camera status', 'Connected', 'Reconnecting', 'Camera not found', 'Unsupported camera services', 'Pairing rejected', 'Status subscription failed', 'Link Pause'];
let transport = null, client = null, current = null, pkg = null, busy = false, flashing = false, cancelRequested = false, poll = null;
let lastPort = null, automaticDirect = false;
const wifiPage = location.hostname === '192.168.4.1' || new URLSearchParams(location.search).get('transport') === 'wifi';
const supported = wifiPage || (window.isSecureContext && 'serial' in navigator);

function log(message) {
  const line = `[${new Date().toLocaleTimeString('en-GB')}] ${message}`;
  $('log').textContent = ($('log').textContent + line + '\n').split('\n').slice(-160).join('\n');
  $('log').scrollTop = $('log').scrollHeight;
}
function result(message, type = '') { $('result').textContent = message; $('result').className = type; log(message); }
function renderControls() {
  const unavailable = busy || !client;
  const readOnly = unavailable || !!current?.storage_error;
  $('connect').disabled = !supported || busy || !!client;
  $('disconnect').disabled = busy || !transport;
  $('uart').disabled = $('direct').disabled = wifiPage || busy || !!transport;
  $('refresh').disabled = unavailable;
  $('camera-controls').disabled = readOnly;
  const selected = Number($('camera').value);
  $('nano-option').disabled = current?.nano_capable !== 1;
  $('nano-update').hidden = !current || !$('nano-option').disabled;
  $('nano-hint').hidden = !current || selected !== NANO;
  $('save-camera').disabled = !selected || (selected === NANO && $('nano-option').disabled);
  $('settings-controls').disabled = readOnly || current?.settings_raw === undefined;
  $('record-controls').disabled = readOnly || current?.control_raw === undefined;
  const action2 = current?.camera === ACTION2 && selected === ACTION2;
  $('action2-option').hidden = !action2;
  $('action2-auto-video').disabled = !action2 || current.action2_controls !== 1;
  $('action2-update').hidden = !action2 || current.action2_controls === 1;
  $('action2-tokens').hidden = current?.action2_controls !== 1;
  $('hilight-user').disabled = current?.gopro_controls !== 1;
  $('gopro-auto-wake').disabled = $('hilight-user').disabled || current?.camera === NANO;
  $('layout-controls').disabled = readOnly || current?.osd_layout_version !== 1;
  $('export-diagnostics').disabled = busy || !current;
  $('wifi-controls').disabled = unavailable || !current?.wifi_capable;
  $('wifi-enter').disabled = unavailable || !$('wifi-credentials').textContent || !!current?.wifi_active;
  $('wifi-exit').hidden = !current?.wifi_active;
  $('reset-controls').disabled = unavailable || current?.reset_capable !== 1;
  $('reset-device').disabled = unavailable || !$('reset-confirm').checked;
  $('pair').disabled = unavailable || !!current?.wifi_active || !!current?.reset_pending || selected !== current?.camera;
  $('pair-hint').textContent = current?.wifi_active ? 'Save the camera selection and select Exit Wi-Fi. Hold BOOT for about 2 seconds and release to pair.' :
    current && selected !== current.camera ? 'Save the camera selection and restart before pairing the new camera.' : '';
  $('package').disabled = busy;
  $('flash').disabled = unavailable || !pkg;
  $('cancel').disabled = !flashing || cancelRequested;
  $('connection-badge').textContent = busy ? 'Busy' : client ? 'Connected' : 'Disconnected';
  $('connection-badge').classList.toggle('connected', !!client);
}
function showInfo(value, populate) {
  current = value;
  $('board').textContent = value.board.replace('rotorrec_', '').toUpperCase(); $('version').textContent = value.version;
  const nano = value.camera === NANO, action2 = value.camera === ACTION2;
  const telemetry = value.telemetry;
  $('phase').textContent = nano && value.phase === 4 ? 'Connecting to Osmo Nano' : phases[value.phase] ?? 'Unknown state';
  $('battery').textContent = value.battery_valid ? `${value.battery}%` : 'Unknown';
  $('device-status').textContent = value.command_pending ? 'Waiting for the camera command to finish' : value.saving ? 'Camera busy or saving' : !value.recording_valid ? 'Recording status unconfirmed' : value.recording ? 'Recording' : 'Camera idle';
  const recordResults = ['', 'Starting recording. Waiting for camera confirmation.', 'Waiting for the camera to confirm that recording has stopped.', 'Recording failed to start. Check the camera.', 'Recording has not stopped. Keep the camera powered on.', 'Recording status unknown. Check the camera.', 'Recording stopped unexpectedly. Check the camera.'];
  if (recordResults[value.record_result]) $('device-status').textContent = recordResults[value.record_result];
  else if (value.stop_delay_remaining) $('device-status').textContent = `RotorREC will request a stop in ${value.stop_delay_remaining} s. Wait for camera confirmation.`;
  else if (telemetry?.starting) $('device-status').textContent = recordResults[1];
  const pairing = [3, 5].includes(value.phase) && value.camera !== 3;
  $('pair-code').hidden = !pairing; $('pair-code').textContent = pairing ? `Pairing code ${String(value.pairing_code ?? 0).padStart(4, '0')} · Confirm on the camera screen.` : '';
  const messages = [];
  if (value.pending_verify) messages.push('The new firmware is completing its first boot checks.');
  if (value.storage_error) messages.push('A storage error prevents saving the camera selection and settings. Repair storage or update the firmware.');
  if (value.reset_pending) messages.push('Reset incomplete. Restart the module. If the problem persists, check storage and consider a factory reset.');
  if (value.stop_storage_error) messages.push('Could not save the pending stop request. It may be lost on restart. Check recording on the camera.');
  if (value.saved_settings_raw !== undefined && value.saved_settings_raw !== value.settings_raw) messages.push('Restart to apply the saved settings.');
  if (value.settings_raw === undefined) messages.push('Update the firmware to access basic settings.');
  if (value.control_raw === undefined) messages.push('Update the firmware to configure ARM, button modes and the stop delay.');
  else if (value.saved_control_raw !== value.control_raw) messages.push('Restart to apply the saved recording settings.');
  $('pending').textContent = messages.join(' ');
  $('preflight-status').textContent = value.wifi_active ? 'Wi-Fi maintenance disables camera and flight controller controls. Select Exit Wi-Fi when finished, then check recording and the OSD on the hardware.' :
    `Camera ${value.phase === 7 ? 'connected' : 'not ready'}. Recording status ${value.recording_valid && !telemetry?.starting ? 'confirmed' : 'unconfirmed'}. After maintenance, check radio control and the OSD on the hardware. This page cannot verify them.`;
  const duration = seconds => seconds == null ? 'unknown' : `${Math.floor(seconds / 60)}:${String(seconds % 60).padStart(2, '0')}`;
  const storage = nano ? 'Internal free space' : action2 ? 'Free space' : 'SD free space';
  $('camera-telemetry').textContent = telemetry ?
    `Recording ${telemetry.record_time_estimated ? 'about ' : ''}${duration(telemetry.record_time)} · Time left ${duration(telemetry.remain_time)} · ${storage} ${telemetry.remain_capacity == null ? 'unknown' : telemetry.remain_capacity + ' MB'} · ${telemetry.parameters || 'Unknown format'}` :
    'This firmware provides no detailed telemetry. Unsupported or stale readings appear as unknown.';
  if (telemetry) {
    const details = [telemetry.mode, telemetry.eis,
      telemetry.total_capacity != null && `Total capacity ${telemetry.total_capacity} MB`,
      telemetry.battery_mv != null && `Battery voltage ${telemetry.battery_mv} mV`,
      telemetry.battery_temp_c10 != null && `Battery temperature ${(telemetry.battery_temp_c10 / 10).toFixed(1)} °C`,
      telemetry.battery_ma != null && `Battery current (experimental) ${telemetry.battery_ma} mA`,
      telemetry.preset != null && 'Preset ' + telemetry.preset,
      telemetry.hilights != null && 'HiLight ' + telemetry.hilights].filter(Boolean);
    if (details.length) $('camera-telemetry').textContent += ' · ' + details.join(' · ');
  }
  const warnings = [[1, 'No SD card'], [2, 'SD card full'], [4, 'SD card format error'], [8, 'SD card writes too slow'], [16, 'Switch to video mode'], [32, 'Camera too hot'], [64, 'Camera too cold'], [128, 'Low recording time remaining'], [256, 'Low camera battery'], [512, 'Wake the camera'], [1024, 'Pre-recording only. Recording has not started'], [2048, 'Internal storage full'], [4096, 'Storage full']];
  $('camera-warnings').textContent = warnings.filter(([bit]) => telemetry?.warnings & bit).map(([, text]) => text).join(' · ');
  // A restart after saving one section must not discard drafts in the others.
  if (populate === 'all' || populate === 'layout')
    (value.saved_osd_layout ?? ['', '', '', '']).forEach((row, i) => { $(`layout-${i}`).value = row; });
  if (populate === 'all' || populate === 'camera') $('camera').value = value.camera;
  if (populate === 'all' || populate === 'settings') {
    if (value.settings_raw !== undefined) {
      const settings = decodeSettings(value.saved_settings_raw ?? value.settings_raw);
      $('action2-auto-video').checked = settings.action2_auto_video;
      $('gopro-auto-wake').checked = settings.gopro_auto_wake;
      $('hilight-user').value = settings.hilight_user;
      $('user').value = settings.user_mode_id; $('osd').value = settings.osd_lines;
      $('led').value = settings.led_percent; $('low-battery').value = settings.low_battery_percent; $('link-pause').checked = settings.link_paused;
    }
    if (value.control_raw !== undefined) {
      const control = decodeControl(value.saved_control_raw ?? value.control_raw);
      $('record-mode').value = control.record_mode; $('stop-delay').value = control.stop_delay_seconds;
      $('auto-record').checked = control.auto_record; $('auto-stop').checked = control.auto_stop;
      $('low-remaining').value = control.low_remaining_seconds; $('heads-up').checked = control.heads_up_warnings;
    }
  }
  renderControls();
}
async function closeConnection(sendExit = true) {
  if (client && sendExit && !client.uncertain) { try { await client.request(CMD.EXIT, undefined, 300, 1); } catch {} }
  client = null; current = null;
  $('reset-confirm').checked = false;
  for (const id of ['board', 'version', 'phase', 'battery']) $(id).textContent = '—';
  for (const id of ['preflight-status', 'camera-telemetry', 'camera-warnings', 'pending', 'pair-code', 'wifi-credentials']) $(id).textContent = '';
  $('pair-code').hidden = true;
  $('device-status').textContent = wifiPage ? 'Disconnected. The module may still be in Wi-Fi mode. Reconnect and select Exit Wi-Fi or power cycle the module.' : 'Disconnected. Power cycle the flight controller to restore normal control.';
  if (transport) { const closing = transport; transport = null; await closing.close(); }
}
async function run(action, disconnectOnError = true) {
  if (busy) return; busy = true; clearTimeout(poll); renderControls();
  try { await action(); }
  catch (error) {
    result(error.message || String(error), 'error');
    // A local ZIP error cannot invalidate the current device session.
    // Confirmed ABORT / rejected commands still have a synchronized session.
    // closeConnection skips EXIT automatically when the outcome is uncertain.
    if (disconnectOnError) await closeConnection();
  } finally {
    busy = false; flashing = false; renderControls();
    if (client) poll = setTimeout(() => run(async () => showInfo(await client.info())), 8000);
  }
}
$('connect').addEventListener('click', () => run(async () => {
  $('wifi-credentials').textContent = '';
  if (wifiPage) { transport = new HttpTransport(); await transport.open(); }
  else {
    const port = await navigator.serial.requestPort(); // Must remain in this user gesture.
    if (automaticDirect && lastPort && port !== lastPort) { $('direct').checked = false; automaticDirect = false; }
    transport = new SerialTransport(port); await transport.open();
    if (!$('direct').checked) await enterPassthrough(transport, $('uart').value, log);
    $('direct').checked = true; automaticDirect = true; lastPort = port;
  }
  client = new Client(transport); showInfo(await client.info(true), 'all');
  result(wifiPage ? 'Connected to the local Wi-Fi page. Camera and flight controller controls are disabled. Exit Wi-Fi when finished.' : 'Connected to RotorREC. Radio recording controls and the OSD are paused. Power cycle the flight controller when finished.', 'success');
}));
$('uart').addEventListener('input', () => { $('direct').checked = false; automaticDirect = false; });
$('direct').addEventListener('change', () => { automaticDirect = false; });
$('disconnect').addEventListener('click', () => run(async () => {
  await closeConnection();
  result(wifiPage ? 'Disconnected from this page. The module is still in Wi-Fi mode. Hold BOOT for 1.2 seconds and release to exit.' : 'Disconnected. Power cycle the flight controller to exit passthrough.');
}));
$('refresh').addEventListener('click', () => run(async () => { showInfo(await client.info(), 'all'); result('Device status and settings refreshed.', 'success'); }));
$('camera').addEventListener('change', renderControls);
$('save-camera').addEventListener('click', () => run(async () => {
  const camera = Number($('camera').value); await client.request(CMD.CAMERA, Uint8Array.of(camera));
  showInfo(await client.reboot({ camera }), 'camera'); result('Camera selection saved and verified after restart.', 'success');
}));
$('save-settings').addEventListener('click', () => {
  // Disabled fieldsets skip native validation, so check before run() locks them.
  for (const field of $('settings-controls').elements) if (!field.reportValidity()) return;
  const changes = { user_mode_id: Number($('user').value), osd_lines: Number($('osd').value),
    led_percent: $('led').valueAsNumber, low_battery_percent: $('low-battery').valueAsNumber, link_paused: $('link-pause').checked };
  if (current.control_raw !== undefined) {
    Object.assign(changes, { record_mode: Number($('record-mode').value), stop_delay_seconds: $('stop-delay').valueAsNumber,
      auto_record: $('auto-record').checked, auto_stop: $('auto-stop').checked,
      low_remaining_seconds: $('low-remaining').valueAsNumber, heads_up_warnings: $('heads-up').checked });
  }
  if (!$('action2-auto-video').disabled) changes.action2_auto_video = $('action2-auto-video').checked;
  if (current.gopro_controls === 1) {
    if (current.camera !== NANO) changes.gopro_auto_wake = $('gopro-auto-wake').checked;
    changes.hilight_user = Number($('hilight-user').value);
    if (changes.hilight_user + 39 === changes.user_mode_id)
      return result('Use different USER modes for HiLight and the recording switch.', 'error');
  }
  return run(async () => {
    showInfo(await client.setSettings(changes), 'settings');
    result('Settings saved and verified after restart.', 'success');
  });
});
$('pair').addEventListener('click', () => run(async () => {
  if (current?.wifi_active) throw new Error('Save the camera selection and select Exit Wi-Fi. Hold BOOT for about 2 seconds and release to pair.');
  await client.request(CMD.PAIR); result('Pairing for up to 120 seconds. Watch for a prompt on the camera.');
  const deadline = performance.now() + 120000;
  while (performance.now() < deadline) {
    await sleep(1000); const value = await client.info(); showInfo(value);
    if (value.phase === 7 && !value.command_pending) { result('Camera paired and connected.', 'success'); return; }
  }
  throw new Error('Pairing unconfirmed. Check the camera screen and refresh the device status.');
}));
$('save-layout').addEventListener('click', () => run(async () => {
  showInfo(await client.setLayout(Array.from({length: 4}, (_, i) => $(`layout-${i}`).value)), 'layout');
  result('OSD layout saved and verified after restart.', 'success');
}));
$('reset-layout').addEventListener('click', () => { for (let i = 0; i < 4; i++) $(`layout-${i}`).value = ''; });
$('reset-confirm').addEventListener('change', renderControls);
$('reset-scope').addEventListener('change', () => { $('reset-confirm').checked = false; renderControls(); });
$('reset-device').addEventListener('click', () => run(async () => {
  if (!$('reset-confirm').checked) throw new Error('Confirm the reset scope first.');
  const scope = Number($('reset-scope').value);
  $('reset-confirm').checked = false;
  const value = await client.resetDevice(scope);
  if (value) {
    if (scope === 2) $('wifi-credentials').textContent = '';
    showInfo(value, 'all');
    result(scope === 1 ? 'Pairings cleared and restart verified. Settings retained. Turn off Link Pause and pair again when you need the camera.' : 'Factory reset and restart verified. Set up the camera and recording controls again.', 'success');
  } else {
    await closeConnection(false);
    result('Factory reset request saved and restart requested. Wi-Fi cannot verify completion. Reconnect via USB and refresh the status.');
  }
}));
$('wifi-info').addEventListener('click', () => run(async () => {
  const {ssid, password, url} = JSON.parse(new TextDecoder().decode(await client.request(CMD.WIFI_INFO)));
  $('wifi-credentials').textContent = `Hotspot  ${ssid}\nPassword ${password}\nURL      ${url}\nSave these details before entering Wi-Fi mode.`;
}));
$('wifi-enter').addEventListener('click', () => run(async () => {
  const credentials = $('wifi-credentials').textContent;
  if (!credentials) throw new Error('Read and save the Wi-Fi details first.');
  try { await client.request(CMD.WIFI_ENTER, undefined, 1000, 1); }
  finally { await closeConnection(false); }
  $('wifi-credentials').textContent = credentials;
  result('Wi-Fi mode requested. Connect your phone to the hotspot above and open the URL. If the hotspot does not appear, check the module status again. The flight controller is still in passthrough. Power cycle it when finished.');
}));
$('wifi-exit').addEventListener('click', () => run(async () => {
  await client.request(CMD.RUN); await closeConnection(false);
  result('The module accepted the request to exit Wi-Fi and will restart. If you used USB passthrough, power cycle the flight controller. Once the hotspot disappears, check that the camera and OSD work again.');
}));
$('package').addEventListener('change', () => run(async () => {
  pkg = null; $('package-info').textContent = 'Checking update package…';
  const file = $('package').files[0]; if (!file) { $('package-info').textContent = 'No update package selected.'; return; }
  try {
    if (file.size > 0x410000) throw new Error('The update package exceeds the size limit.');
    pkg = await loadPackage(new Uint8Array(await file.arrayBuffer()));
  }
  catch (error) { $('package-info').textContent = 'Package verification failed. Select a valid RotorREC update ZIP.'; throw error; }
  const m = pkg.metadata; $('package-info').textContent = `${m.board} · v${m.version} · ${(m.size / 1024).toFixed(1)} KiB · SHA-256 verified`;
  result('Package contents, manifest and hash verified. The module will also be checked for board compatibility and space before the update.', 'success');
}, false));
$('flash').addEventListener('click', () => run(async () => {
  flashing = true; cancelRequested = false; $('progress').value = 0; renderControls();
  const started = performance.now(); result('Starting update. Keep power connected, this tab in the foreground and your computer awake.');
  const value = await client.update(pkg, progress => {
    $('progress').value = progress.sent * 100 / progress.total;
    if (progress.phase === 'verify') {
      flashing = false; renderControls(); $('progress-text').textContent = 'Transfer complete · Verifying firmware, restart and fingerprint…';
    } else {
      const rate = progress.sent / ((performance.now() - started) / 1000);
      $('progress-text').textContent = `${Math.floor(progress.sent * 100 / progress.total)}% · ${(progress.sent / 1024).toFixed(0)} / ${(progress.total / 1024).toFixed(0)} KiB · ${(rate / 1024).toFixed(1)} KiB/s`;
    }
  }, () => cancelRequested);
  showInfo(value, 'all'); $('progress-text').textContent = 'Update complete · Version and ELF fingerprint verified';
  result(wifiPage ? 'Firmware and ELF fingerprint verified after restart. Exit Wi-Fi when you finish setup.' : 'New firmware started. Version and ELF fingerprint verified. Power cycle the flight controller.', 'success');
}));
$('cancel').addEventListener('click', () => { cancelRequested = true; renderControls(); $('progress-text').textContent = 'Canceling after the current packet…'; });
$('clear-log').addEventListener('click', () => { $('log').textContent = ''; });
$('export-diagnostics').addEventListener('click', () => {
  const file = new Blob([JSON.stringify({ captured_at: new Date().toISOString(), device: current,
    log: $('log').textContent, hardware_verified: false }, null, 2)], {type: 'application/json'});
  const link = document.createElement('a'); link.href = URL.createObjectURL(file); link.download = 'rotorrec-diagnostics.json';
  link.click(); setTimeout(() => URL.revokeObjectURL(link.href), 1000);
});
window.addEventListener('beforeunload', event => { if (busy || client) { event.preventDefault(); event.returnValue = ''; } });
if ('serial' in navigator) navigator.serial.addEventListener('disconnect', event => {
  if (transport && (event.target === transport.port || event.port === transport.port)) {
    result('USB disconnected. The last operation may be unconfirmed. Reconnect and refresh the device status.', 'error');
    if (!busy) run(() => closeConnection(false));
  }
});
document.addEventListener('visibilitychange', () => { if (document.hidden && busy) log('This tab is in the background. Return to it to avoid communication delays.'); });
$('support').textContent = wifiPage ? 'Local Wi-Fi page · No internet access required. Keep this tab in the foreground during updates.' :
  supported ? 'Web Serial ready · Connect via the flight controller’s USB port. All processing stays local.' : 'Use desktop Chrome or Edge with Web Serial and open this page at http://localhost or over HTTPS.';
if (wifiPage) {
  $('connect').textContent = 'Connect over Wi-Fi';
  $('connection-title').textContent = 'Connect to RotorREC';
  $('connection-description').textContent = 'Change settings and update firmware over the module’s Wi-Fi.';
  $('transport-label').textContent = 'Local Wi-Fi';
  $('uart').closest('label').hidden = true; $('direct').closest('label').hidden = true;
  $('connection-hint').textContent = 'Stay connected to the module’s Wi-Fi. This page works without USB or internet access.';
  document.querySelector('.sidebar-foot').textContent = 'LOCAL / WI-FI · ESP32-C3 · ESP32-C6';
  $('maintenance-notice').textContent = 'Use Wi-Fi only on the ground. Camera and flight controller controls are disabled. Select Exit Wi-Fi when finished. If you entered via USB passthrough, power cycle the flight controller afterward. If you used BOOT, exiting Wi-Fi restores normal operation.';
  document.querySelector('a[href="bf-setup.html"]').hidden = true;
  $('help-link').href = '#first-use';
}
renderControls();
