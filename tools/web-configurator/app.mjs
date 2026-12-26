import { Client, CMD, decodeSettings, decodeControl, enterPassthrough, loadPackage, sleep, updateProblem } from './protocol.mjs';
import { modes, pairingBlock, sampleLayout, settingsPolicy, osdFields, supportsField, controlHistory } from './setup.mjs';
import { SerialTransport } from './serial.mjs';
import { HttpTransport } from './http.mjs';

const $ = id => document.getElementById(id);
const ACTION2 = 2, NANO = 4;
const profileWarning = 'Could not save this camera. Check storage and pair again. After restart, verify which camera reconnects.';
const links = [...document.querySelectorAll('nav a')];
const phases = ['Starting', 'Idle', 'Searching for camera', 'Awaiting confirmation', 'Connecting to Action 2', 'Confirm pairing on camera', 'Waiting for camera status', 'Connected', 'Reconnecting', 'Camera not found', 'Unsupported camera services', 'Pairing rejected', 'Status subscription failed', 'Link Pause'];
let transport = null, client = null, current = null, pkg = null, busy = false, flashing = false, cancelRequested = false, poll = null;
let lastActivity = Date.now(), updating = false;
let firmwarePanel;
const wifiPage = location.hostname === '192.168.4.1' || new URLSearchParams(location.search).get('transport') === 'wifi';
const supported = wifiPage || (window.isSecureContext && 'serial' in navigator);

// Keep the controls mounted so navigation never discards an unsaved draft.
function showPage() {
  const target = $(location.hash.slice(1));
  const section = target?.closest('main > section');
  const page = links.find(a => a.hash === '#' + section?.id) ?? links[0];
  for (const link of links) {
    $(link.hash.slice(1)).hidden = link !== page;
    if (link === page) link.setAttribute('aria-current', 'page');
    else link.removeAttribute('aria-current');
  }
  if (target instanceof HTMLDetailsElement) target.open = true;
  if (!busy && $('result').classList.contains('success')) $('result').hidden = true;
  renderControls();
  if (target instanceof HTMLDetailsElement && target.offsetParent) target.scrollIntoView({block: 'start'});
  else window.scrollTo(0, 0);
}
window.addEventListener('hashchange', showPage);
document.querySelector('.skip').addEventListener('click', event => {
  event.preventDefault();
  $('main').focus();
});

function log(message) {
  const line = `[${new Date().toLocaleTimeString('en-GB')}] ${message}`;
  $('log').textContent = ($('log').textContent + line + '\n').split('\n').slice(-160).join('\n');
  $('log').scrollTop = $('log').scrollHeight;
}
function result(message, type = '') {
  $('result').hidden = false;
  $('result').textContent = message;
  $('result').className = type;
  log(message);
}

const presets = new Map([
  ['Default', ''], ['Status', '{state}'], ['Battery', '{battery}'], ['Elapsed', '{elapsed}'],
  ['Time left', '{remaining}'], ['Battery + time', '{battery} {remaining}'],
  ['Video format', '{format}'], ['Free space', '{space}'], ['Camera mode', '{mode}'], ['Custom', null],
]);
const layoutInputs = Array.from({ length: 4 }, (_, i) => $('layout-' + i));
layoutInputs.forEach((input, i) => {
  const preset = $('preset-' + i);
  const replace = document.createElement('optgroup'), insert = document.createElement('optgroup');
  replace.label = 'Replace line'; insert.label = 'Insert at cursor';
  for (const name of presets.keys()) replace.append(new Option(name));
  for (const [name, label] of Object.entries(osdFields)) insert.append(new Option(label, '{' + name + '}'));
  preset.append(replace, insert);
  preset.onchange = () => {
    if (preset.value.startsWith('{')) {
      const next = input.value.slice(0, input.selectionStart) + preset.value + input.value.slice(input.selectionEnd);
      if (next.length <= input.maxLength) input.setRangeText(preset.value, input.selectionStart, input.selectionEnd, 'end');
      input.focus();
      renderLayout();
      if (next.length > input.maxLength) $('clip-hint').textContent = 'Line ' + (i + 1) + ' is full. Shorten it before inserting this field.';
      return;
    }
    const value = presets.get(preset.value);
    if (value === null) { input.focus(); input.select(); return; }
    input.value = value;
    renderLayout();
  };
  input.oninput = renderLayout;
});
$('scenario').onchange = renderLayout;
for (const button of $('line-buttons').children) button.onclick = () => {
  $('osd').value = button.dataset.count;
  renderLayout();
};

function renderLayout() {
  const count = Number($('osd').value);
  for (const button of $('line-buttons').children)
    button.setAttribute('aria-pressed', String(button.dataset.count === $('osd').value));
  const camera = Number($('camera').value), extended = current?.action2_controls === 1;
  const preview = sampleLayout(layoutInputs.map(field => field.value), count, camera, extended, $('scenario').value);
  const notes = [];
  preview.forEach(({error, overflow, protectedLine, unsupported}, i) => {
    const field = layoutInputs[i];
    field.parentElement.hidden = i >= count && !error;
    field.setCustomValidity(error || '');
    const preset = $('preset-' + i);
    for (const option of preset.options) {
      const token = presets.get(option.value) ?? option.value;
      if (/^\{[a-z_]+\}$/.test(token)) option.disabled = !supportsField(token.slice(1, -1), camera, extended);
    }
    preset.value = [...presets].find(([, value]) => value === field.value)?.[0] ?? 'Custom';
    if (error) notes.push('Line ' + (i + 1) + ' · ' + error);
    else if (i < count) {
      if (protectedLine) notes.push('Line 1 is reserved for this alert.');
      if (overflow) notes.push('Line ' + (i + 1) + ' exceeds 16 characters. Hidden “' + overflow + '”');
      if (unsupported.length) notes.push('Line ' + (i + 1) + ' · Unavailable on this camera ' + unsupported.join(' '));
    }
  });
  $('osd-preview').textContent = preview.slice(0, count).map(row => row.text ?? 'Invalid field').join('\n');
  $('clip-hint').textContent = notes.join('\n');
  const active = current?.settings_raw === undefined ? null : decodeSettings(current.settings_raw).osd_lines;
  $('layout-state').textContent = active ? 'On module · ' + active + ' lines / Preview · ' + count +
    ' lines. Save to apply the line count and templates together.' : '';
  $('lines-hint').textContent = current?.osd_layout_version === 1 ? '' : 'Position Custom Messages 1–' + count + ' in Betaflight.';
}

function policy() {
  return settingsPolicy(current, Number($('camera').value), Number($('record-mode').value), $('auto-stop').checked);
}
function showField(id, visible) {
  $(id).closest('label').hidden = !visible;
  $(id).disabled = !visible;
}
const boards = {
  rotorrec_esp32c3: ['ESP32-C3-Zero', 0, 1],
  rotorrec_esp32c6: ['ESP32-C6-LCD-1.47', 18, 19],
  rotorrec_c3_mini_r1: ['C3 Mini R1', 21, 20],
  rotorrec_c3_mini_r4: ['C3 Mini R4', 21, 20],
};
const cameraNames = ['', 'DJI R SDK', 'DJI Action 2', 'GoPro', 'DJI Osmo Nano'];
const cameraNotes = ['', 'Action 4, Action 5 Pro, Action 6 and Osmo 360.', 'Wake Action 2 manually.',
  'Open GoPro over Bluetooth LE.', 'Experimental · Wake Osmo Nano manually.'];

function setCameraPanel(open) {
  $('camera-panel').hidden = !open;
  $('camera-toggle').setAttribute('aria-expanded', String(open));
}
$('camera-toggle').onclick = () => {
  setCameraPanel($('camera-panel').hidden);
  renderControls();
};
$('theme').onclick = () => {
  const dark = getComputedStyle(document.documentElement).colorScheme !== 'dark';
  document.documentElement.dataset.theme = dark ? 'dark' : 'light';
  $('theme').setAttribute('aria-pressed', String(dark));
};
$('theme').setAttribute('aria-pressed', String(matchMedia('(prefers-color-scheme: dark)').matches));

function wiringPreview() {
  const [name, tx, rx] = boards[current.board];
  const reversed = $('uart-direction').value === '2';
  $('pin-board').textContent = name;
  $('pin-tx').textContent = 'TX · GPIO' + (reversed ? rx : tx);
  $('pin-rx').textContent = 'RX · GPIO' + (reversed ? tx : rx);
}

function metric(id, number, unit) {
  $(id).classList.toggle('unknown', number == null);
  const label = document.createElement('span');
  label.textContent = ' ' + unit;
  if (number == null) $(id).textContent = 'Unknown';
  else $(id).replaceChildren(String(number), label);
}

function overview(value) {
  const wifi = !!value.wifi_active, t = value.telemetry;
  const settings = value.settings_raw !== undefined ? decodeSettings(value.settings_raw) : null;
  const mode = value.control_raw === undefined ? 0 : decodeControl(value.control_raw).record_mode;
  const user = settings ? 'USER' + (settings.user_mode_id - 39) : 'Unknown';
  $('trigger').textContent = [user, 'ARM', user, 'ARM + ' + user, 'Monitor only'][mode];
  $('trigger-info').textContent = ['Recording switch', 'Automatic', 'Button', 'Combi', 'Radio control off'][mode];
  $('line-count').textContent = settings ? settings.osd_lines + ' lines' : 'Unknown';
  $('board').textContent = boards[value.board][0];
  $('port-name').textContent = wifi ? 'UART paused' :
    ($('direct').checked || !$('uart').value ? 'Passthrough' : 'UART ' + $('uart').value) + ' · 115200 baud';
  $('camera-name').textContent = wifi ? 'Wi-Fi setup' : cameraNames[value.camera] || 'Camera';
  $('camera-protocol').textContent = wifi ? 'Camera and FC paused' : value.camera === 3 ? 'Open GoPro · Bluetooth LE' : 'Bluetooth LE';
  $('live').classList.toggle('maintenance', wifi);
  $('telemetry').hidden = $('readings').hidden = $('pair').hidden = wifi;
  const normal = value.phase === 7 && value.recording_valid && !value.command_pending && !value.saving &&
    !value.record_result && !value.stop_delay_remaining && !t?.starting;
  const ready = normal && !value.recording && !t?.warnings && !t?.storage_block;
  $('phase').className = wifi || ready ? 'ready' : (value.recording || t?.storage_block ? 'attention' : '');
  if (wifi) $('phase').textContent = 'Module connected';
  else if (normal) $('phase').textContent = value.recording ? 'Recording' : t?.storage_block ? 'Storage blocked' : 'Connected';
  $('device-status').hidden = wifi || !!normal;
  $('camera-warnings').hidden = wifi;
  metric('battery', value.battery_valid ? value.battery : null, '%');
  const mb = t?.remain_capacity, seconds = t?.remain_time;
  if (mb >= 1000) metric('free-space', (mb / 1000).toFixed(1), 'GB');
  else metric('free-space', mb, 'MB');
  if (seconds >= 3600) {
    metric('time-left', Math.floor(seconds / 3600), 'h');
    const unit = document.createElement('span');
    unit.textContent = ' min';
    $('time-left').append(' ' + Math.floor(seconds / 60) % 60, unit);
  } else if (seconds >= 60) metric('time-left', Math.floor(seconds / 60), 'min');
  else metric('time-left', seconds, 's');
  wiringPreview();
}

const directions = ['Auto', 'Standard', 'Reversed'];
function renderControls() {
  const unavailable = busy || !client;
  const readOnly = !current || (busy && busy !== 'poll') || !!current?.storage_error || !!current?.reset_pending;
  $('connect').disabled = !supported || busy || !!client;
  $('disconnect').disabled = busy || !transport;
  $('uart').disabled = $('direct').disabled = wifiPage || busy || !!transport;
  $('refresh').disabled = unavailable;
  document.body.classList.toggle('online', !!current);
  $('live').hidden = !current;
  $('camera-section').hidden = $('connection').hidden || !current;
  $('connect').setAttribute('aria-busy', String(busy === true && !current));
  $('camera-controls').disabled = readOnly;
  const selected = Number($('camera').value);
  const options = policy();
  const extended = current?.control_raw !== undefined;
  $('nano-option').disabled = current?.nano_capable !== 1;
  $('nano-update').hidden = !current || !$('nano-option').disabled;
  $('nano-hint').hidden = !current || selected !== NANO;
  const locked = !!busy || !!current?.camera_busy;
  const diag = current?.diagnostics;
  const hasDirection = [diag?.uart_direction, diag?.saved_uart_direction].every(n => [0, 1, 2].includes(n));
  $('uart-options').hidden = !hasDirection;
  $('uart-direction').disabled = readOnly || !hasDirection || !!current?.camera_busy;
  $('save-uart').disabled = readOnly || locked || !hasDirection ||
    Number($('uart-direction').value) === diag?.saved_uart_direction;
  const wake = current?.camera === 1 && selected === 1 && [0, 1].includes(current.dji_wake);
  $('dji-wake').hidden = !wake;
  if (wake) {
    const peer = current.wake_peer;
    const known = typeof peer === 'string' && /^[0-9A-F]{12}0[01]$/.test(peer) &&
      !/^(0{12}|F{12})/.test(peer) && !current.profile_save_error;
    $('dji-wake-state').textContent = known ?
      'Auto wake ' + (current.dji_wake ? 'on' : 'off') + ' · ' + peer.slice(0, 12).match(/../g).join(':') + '/' + peer.at(-1) +
      (current.link_paused ? ' · Link paused' : '') : 'Pair and save a camera to enable auto wake.';
    $('set-dji-wake').textContent = current.dji_wake ? 'Disable auto wake' : 'Enable auto wake';
    $('set-dji-wake').disabled = readOnly || locked || !known || (!current.dji_wake && !!current.link_paused);
  }
  $('camera-info').textContent = cameraNotes[selected] || '';
  $('wiring-link').hidden = !current;
  if (current) wiringPreview();
  $('save-settings').disabled = $('save-layout').disabled = locked;
  $('save-camera').disabled = locked || !options.changed || !selected || (selected === NANO && $('nano-option').disabled);
  $('save-camera').hidden = !options.changed;
  $('settings-controls').disabled = readOnly || options.changed || current?.settings_raw === undefined;
  const editing = !$('recording').hidden || !$('layout').hidden;
  const gate = !current ? 'Connect to edit settings and manage your device.' :
    options.changed && editing ? 'Save your camera choice or reselect the current camera to continue.' : '';
  $('gate').hidden = !$('connection').hidden || !gate;
  $('gate').firstElementChild.textContent = gate;
  $('settings-hint').textContent = current && current.settings_raw === undefined ?
    'Update the firmware to edit recording settings.' : '';
  $('layout-hint').hidden = !current || current.osd_layout_version === 1;
  // Older firmware exposes the count only as a recording setting.
  const legacy = current && current.osd_layout_version !== 1;
  const owner = legacy ? $('trigger-controls') : $('layout-heading');
  if ($('line-selector').parentElement !== owner) owner.append($('line-selector'));
  $('line-selector').hidden = !legacy;
  $('line-selector').firstElementChild.classList.toggle('sr-only', !legacy);
  for (const button of $('line-buttons').children) button.disabled = current?.settings_raw === undefined;
  $('osd').disabled = current?.settings_raw === undefined;
  $('osd-link').href = legacy ? '#recording' : '#layout';
  $('record-controls').disabled = readOnly || !extended;
  $('record-mode').disabled = !extended;
  $('mode-hint').textContent = modes[Number($('record-mode').value)];
  $('automatic').hidden = !options.automatic;
  showField('stop-delay', options.delay);
  showField('low-remaining', extended);
  showField('heads-up', extended);
  showField('gopro-auto-wake', options.gopro);
  showField('hilight-user', options.tag);
  // Even in ARM mode, a stored USER assignment must differ from HiLight.
  const conflict = Number($('hilight-user').value) + 39 === Number($('user').value);
  $('switch-conflict').textContent = options.tag && conflict ? 'Use different USER modes for HiLight and the recording switch.' : '';
  showField('user', options.user || (options.tag && conflict));
  $('action2-option').hidden = !options.action2;
  $('action2-auto-video').disabled = !options.action2 || current.action2_controls !== 1;
  $('action2-update').hidden = !options.action2 || current.action2_controls === 1;
  $('action2-tokens').hidden = current?.action2_controls !== 1;
  $('layout-controls').disabled = readOnly || options.changed || current?.osd_layout_version !== 1;
  renderLayout();
  $('export-diagnostics').disabled = busy || !current;
  $('wifi-controls').disabled = unavailable || !current?.wifi_capable;
  $('wifi-enter').disabled = locked || !current || !$('wifi-credentials').textContent || !!current.wifi_active;
  $('wifi-exit').hidden = !current?.wifi_active;
  $('wifi-exit').disabled = unavailable;
  $('reset-controls').disabled = unavailable || current?.reset_capable !== 1;
  $('reset-device').disabled = locked || !current || !$('reset-confirm').checked;
  const block = pairingBlock(current, selected);
  const picker = current?.telemetry?.picker_version === 1;
  $('pair-label').textContent = picker ? 'Find cameras' : 'Pair camera';
  $('pair').disabled = unavailable || !!block;
  $('pair-hint').textContent = block || (picker ?
    'Put the new camera in pairing mode, then choose it from the nearby list. Searching keeps your saved pairing.' :
    (current.profile_save_error ? profileWarning : current.phase === 7 ?
    'Camera connected. Skip pairing unless you want to replace it.' :
    'Let a saved camera reconnect. For a new pairing, put only the intended camera in pairing mode and watch its screen.') +
    (selected === 3 ? ' A new search clears the saved GoPro pairing.' : ''));
  $('pair-hint').hidden = !block && $('camera-panel').hidden && !current?.profile_save_error && (picker || selected !== 3);
  $('package').disabled = busy;
  const problem = current && pkg ? updateProblem(pkg, current) : '';
  $('package-error').textContent = problem;
  $('flash').disabled = locked || !current || !pkg || !!current.reset_pending || !!problem;
  $('cancel').disabled = !flashing || cancelRequested;
  $('update-link').hidden = !$('tools').hidden || !updating;
  $('connection-badge').textContent = busy && busy !== 'poll' ? 'Busy' : client ? (current.wifi_active ? 'Wi-Fi' : 'USB') + ' connected' : 'Offline';
  $('connection-badge').classList.toggle('connected', !!client);
  firmwarePanel?.(current, locked || !!current?.reset_pending, updating);
}
function showInfo(value, populate) {
  current = value;
  $('version').textContent = value.version;
  const nano = value.camera === NANO, action2 = value.camera === ACTION2;
  const telemetry = value.telemetry;
  const d = value.diagnostics;
  if (populate === 'all' || populate === 'uart' || $('uart-options').hidden)
    $('uart-direction').value = String(d?.saved_uart_direction ?? 0);
  $('uart-state').textContent = d ? (value.wifi_active ? 'UART inactive in Wi-Fi setup' :
    'Active setting · ' + directions[d.uart_direction]) + ' · Next startup · ' + directions[d.saved_uart_direction] : '';
  $('wake-result').hidden = !d?.wake_result;
  $('wake-result').textContent = d?.wake_result ?
    'This startup · ' + d.wake_result + ' · Broadcasts sent · ' + d.wake_broadcasts : '';
  $('flight-observation').hidden = !d?.wait;
  $('flight-observation').textContent = !d?.wait ? '' : Number.isInteger(d.sample_age_s) ?
    'Before setup · ' + d.sample_age_s + ' s ago · ' + d.wait + '. See Tools for control history.' : d.wait;
  $('control-history').hidden = false;
  $('control-snapshot').replaceChildren();
  for (const [name, text] of controlHistory(value)) {
    const term = document.createElement('dt'), detail = document.createElement('dd');
    term.textContent = name; detail.textContent = text;
    $('control-snapshot').append(term, detail);
  }
  $('phase').textContent = value.profile_save_error && value.phase === 11 ? 'Profile not saved' :
    nano && value.phase === 4 ? 'Connecting to Osmo Nano' : phases[value.phase] ?? 'Unknown state';
  overview(value);
  $('device-status').textContent = value.command_pending ? 'Waiting for the camera command to finish' : value.saving ? 'Camera busy or saving' : !value.recording_valid ? 'Recording status unconfirmed' : value.recording ? 'Recording' : 'Camera idle';
  const recordResults = ['', 'Starting recording. Waiting for camera confirmation.', 'Waiting for the camera to confirm that recording has stopped.', 'Recording failed to start. Check the camera.', 'Recording has not stopped. Keep the camera powered on.', 'Recording status unknown. Check the camera.', 'Recording stopped unexpectedly. Check the camera.'];
  if (recordResults[value.record_result]) $('device-status').textContent = recordResults[value.record_result];
  else if (value.stop_delay_remaining) $('device-status').textContent = `RotorREC will request a stop in ${value.stop_delay_remaining} s. Wait for camera confirmation.`;
  else if (telemetry?.starting) $('device-status').textContent = recordResults[1];
  const pairing = [3, 5].includes(value.phase) && value.camera !== 3;
  $('pair-code').hidden = !pairing; $('pair-code').textContent = pairing ? `Pairing code ${String(value.pairing_code ?? 0).padStart(4, '0')} · Confirm on the camera screen.` : '';
  const messages = [];
  if (value.camera_busy) messages.push('Wait for camera standby before saving, resetting or updating. You can still edit drafts.');
  if (value.profile_save_error) messages.push(profileWarning);
  if (value.pending_verify) messages.push('The new firmware is completing its first boot checks.');
  if (value.storage_error) messages.push('A storage error prevents saving the camera selection and settings. Repair storage or update the firmware.');
  if (value.reset_pending) messages.push('Reset incomplete. Restart the module. If the problem persists, check storage and consider a factory reset.');
  if (value.stop_storage_error) messages.push('Could not save the pending stop request. It may be lost on restart. Check recording on the camera.');
  if (value.saved_settings_raw !== undefined && value.saved_settings_raw !== value.settings_raw) messages.push('Restart to apply the saved settings.');
  if (value.settings_raw === undefined) messages.push('Update the firmware to access basic settings.');
  if (value.control_raw === undefined) messages.push('Update the firmware to configure ARM, button modes and the stop delay.');
  else if (value.saved_control_raw !== value.control_raw) messages.push('Restart to apply the saved recording settings.');
  $('pending').textContent = messages.join(' ');
  $('preflight-status').textContent = value.wifi_active ?
    'Exit Wi-Fi when finished. Check recording and the OSD on the hardware.' :
    telemetry?.storage_block ? 'New recordings are blocked. Check camera storage before the next clip.' :
    'After the FC power cycle, verify that the OSD updates and the camera starts and stops recording.';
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
  const warnings = [[1, 'No SD card'], [2, 'SD card full'], [4, 'SD card format error'], [8, 'SD card writes too slow'],
    [8192, 'Check camera storage (zero free space)'], [16384, 'SD card busy'], [32768, 'SD card changed'],
    [16, 'Switch to video mode'], [32, 'Camera too hot'], [64, 'Camera too cold'], [128, 'Low recording time remaining'],
    [256, 'Low camera battery'], [512, 'Wake the camera'], [1024, 'Pre-recording only. Recording has not started'],
    [2048, 'Internal storage full'], [4096, 'Storage full']];
  $('camera-warnings').textContent = warnings.filter(([bit]) => telemetry?.warnings & bit).map(([, text]) => text).join(' · ');
  // A restart after saving one section must not discard drafts in the others.
  if (populate === 'all' || populate === 'layout' || (populate === 'settings' && value.osd_layout_version !== 1))
    $('osd').value = value.settings_raw === undefined ? '2' : decodeSettings(value.saved_settings_raw ?? value.settings_raw).osd_lines;
  if (populate === 'all' || populate === 'layout')
    (value.saved_osd_layout ?? ['', '', '', '']).forEach((row, i) => { $(`layout-${i}`).value = row; });
  if (populate === 'all' || populate === 'camera') $('camera').value = value.camera;
  if (populate === 'all' || populate === 'settings') {
    if (value.settings_raw !== undefined) {
      const settings = decodeSettings(value.saved_settings_raw ?? value.settings_raw);
      $('action2-auto-video').checked = settings.action2_auto_video;
      $('gopro-auto-wake').checked = settings.gopro_auto_wake;
      $('hilight-user').value = settings.hilight_user;
      $('user').value = settings.user_mode_id;
      $('led').value = settings.led_percent; $('low-battery').value = settings.low_battery_percent; $('link-pause').checked = settings.link_paused;
    }
    if ($('link-pause').checked || value.link_paused) $('advanced').open = true;
    if (value.control_raw === undefined) $('record-mode').value = '0';
    else {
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
  setCameraPanel(false);
  $('wiring').open = $('telemetry').open = false;
  $('control-history').hidden = true;
  $('flight-observation').hidden = true;
  $('flight-observation').textContent = '';
  $('control-snapshot').replaceChildren();
  $('reset-confirm').checked = $('direct').checked = false;
  updateTransportLabel();
  for (const id of ['board', 'version', 'phase', 'battery']) $(id).textContent = '—';
  for (const id of ['preflight-status', 'camera-telemetry', 'camera-warnings', 'pending', 'pair-code', 'wifi-credentials']) $(id).textContent = '';
  $('pair-code').hidden = true;
  $('device-status').textContent = wifiPage ? 'Disconnected. The module may still be in Wi-Fi mode. Reconnect and select Exit Wi-Fi or power cycle the module.' : 'Disconnected. Power cycle the flight controller to restore normal control.';
  if (transport) { const closing = transport; transport = null; await closing.close(); }
}
async function run(action, disconnectOnError = true, background = false) {
  if (busy) return;
  busy = background ? 'poll' : true;
  clearTimeout(poll);
  renderControls();
  try { await action(); }
  catch (error) {
    result(error.message || String(error), 'error');
    // A local ZIP error leaves the device session intact. For transport
    // failures closeConnection skips EXIT when the outcome is uncertain.
    if (disconnectOnError) await closeConnection();
  } finally {
    busy = false; flashing = updating = false; renderControls();
    if (client) poll = setTimeout(pollStatus, 8000);
  }
}
function pollStatus() {
  if (!client || busy) return;
  if (wifiPage && current?.wifi_active && Date.now() - lastActivity >= 600000) {
    return run(async () => {
      await client.request(CMD.RUN);
      await closeConnection(false);
      result('Wi-Fi exit requested after 10 minutes without input. Power-cycle the FC if you used USB passthrough.');
    });
  }
  // Read in the background without disabling text fields or closing the mobile keyboard.
  return run(async () => showInfo(await client.info()), true, true);
}
if (wifiPage) {
  for (const event of ['pointerdown', 'keydown', 'input', 'scroll'])
    document.addEventListener(event, () => { lastActivity = Date.now(); }, { passive: true });
}
$('connect').addEventListener('click', () => {
  if (!wifiPage && !$('direct').checked && !$('uart').reportValidity()) return;
  return run(connect);
});
async function connect() {
  $('wifi-credentials').textContent = '';
  if (wifiPage) { transport = new HttpTransport(); await transport.open(); }
  else {
    let port;
    try { port = await navigator.serial.requestPort(); }
    catch (error) {
      if (error.name === 'NotFoundError') return result('No port selected. Choose the flight controller USB port when ready.');
      throw error;
    }
    transport = new SerialTransport(port); await transport.open();
    if (!$('direct').checked) await enterPassthrough(transport, $('uart').value, log);
  }
  client = new Client(transport); showInfo(await client.info(true), 'all');
  result(wifiPage ? 'Connected to the local Wi-Fi page. Camera and flight controller controls are disabled. Exit Wi-Fi when finished.' : 'Connected to RotorREC. Radio recording controls and the OSD are paused. Power cycle the flight controller when finished.', 'success');
}
function updateTransportLabel() {
  if (!wifiPage) $('transport-label').textContent = $('direct').checked ? 'USB · Passthrough' : 'USB · MSP 115200';
}
$('direct').addEventListener('change', updateTransportLabel);
$('uart').addEventListener('input', () => { $('direct').checked = false; updateTransportLabel(); });
$('disconnect').addEventListener('click', () => run(async () => {
  await closeConnection();
  result(wifiPage ? 'Disconnected from this page. The module is still in Wi-Fi mode. Hold BOOT for 1.2 seconds and release to exit.' : 'Disconnected. Power cycle the flight controller to exit passthrough.');
}));
$('refresh').addEventListener('click', () => run(async () => { showInfo(await client.info()); result('Status refreshed. Your draft settings are unchanged.', 'success'); }));
for (const id of ['camera', 'record-mode', 'auto-stop', 'osd', 'hilight-user', 'user']) $(id).addEventListener('change', renderControls);
$('save-camera').addEventListener('click', () => run(async () => {
  const camera = Number($('camera').value); await client.request(CMD.CAMERA, Uint8Array.of(camera));
  showInfo(await client.reboot({ camera }), 'camera'); result('Camera selection saved and verified after restart.', 'success');
}));
$('uart-direction').addEventListener('change', renderControls);
$('save-uart').addEventListener('click', () => {
  const direction = Number($('uart-direction').value);
  if (direction && !confirm('Use ' + directions[direction] + ' UART direction at next startup? Check the wiring first. An incorrect choice can stop USB passthrough. Use module Wi-Fi to restore Auto.')) return;
  run(async () => {
    showInfo(await client.setUartDirection(current, direction), 'uart');
    result('UART direction saved and verified. Power-cycle the module to apply it, then check the Betaflight connection.', 'success');
  });
});
$('set-dji-wake').addEventListener('click', () => run(async () => {
  const enabled = !current.dji_wake;
  showInfo(await client.setDjiWake(current, enabled));
  result('Auto wake ' + (enabled ? 'enabled' : 'disabled') + ' for this camera from the next normal startup.', 'success');
}));
$('save-settings').addEventListener('click', () => {
  // Disabled fieldsets skip native validation, so check before run() locks them.
  for (const field of $('settings-controls').elements) {
    if (!field.checkValidity()) {
      const group = field.closest('details');
      if (group) group.open = true;
      field.reportValidity();
      return;
    }
  }
  const options = policy();
  const changes = { user_mode_id: Number($('user').value),
    led_percent: $('led').valueAsNumber, low_battery_percent: $('low-battery').valueAsNumber, link_paused: $('link-pause').checked };
  if (current.osd_layout_version !== 1) changes.osd_lines = Number($('osd').value);
  if (current.control_raw !== undefined) {
    const delay = $('stop-delay').valueAsNumber;
    if (Number.isInteger(delay) && delay >= 0 && delay <= 30) changes.stop_delay_seconds = delay;
    Object.assign(changes, { record_mode: Number($('record-mode').value),
      auto_record: $('auto-record').checked, auto_stop: $('auto-stop').checked,
      low_remaining_seconds: $('low-remaining').valueAsNumber, heads_up_warnings: $('heads-up').checked });
  }
  if (!$('action2-auto-video').disabled) changes.action2_auto_video = $('action2-auto-video').checked;
  if (options.gopro) changes.gopro_auto_wake = $('gopro-auto-wake').checked;
  if (options.tag) changes.hilight_user = Number($('hilight-user').value);
  const tag = changes.hilight_user ?? decodeSettings(current.saved_settings_raw ?? current.settings_raw).hilight_user;
  if (tag + 39 === changes.user_mode_id) {
    return result('Use different USER modes for HiLight and the recording switch. USER' + tag + ' is reserved for GoPro HiLight.', 'error');
  }
  return run(async () => {
    showInfo(await client.setSettings(changes), 'settings');
    result('Settings saved and verified after restart.', 'success');
  });
});
async function pickCamera() {
  const dialog = $('picker'), options = $('nearby'), choose = $('choose-camera');
  options.replaceChildren();
  choose.disabled = true;
  let index = -1, started = false, confirmed = false, list;
  $('scan-status').textContent = 'Searching for ' + $('camera').selectedOptions[0].text + '…';
  $('cancel-scan').onclick = () => dialog.close();
  choose.onclick = () => { confirmed = index >= 0; dialog.close(); };
  dialog.showModal();
  try {
    await client.request(CMD.SCAN);
    started = true;
    const deadline = performance.now() + 85000;
    while (dialog.open && performance.now() < deadline) {
      const scan = await client.nearby();
      if (!dialog.open) break;
      if (scan.state === 'ready' && !list) {
        list = scan;
        if (!scan.cameras.length) return result('No matching cameras found. Wake the camera, enable pairing and try again.');
        $('scan-status').textContent = 'Select one camera. Strongest signals appear first.';
        scan.cameras.forEach((c, i) => {
          const label = document.createElement('label'), button = document.createElement('input');
          button.type = 'radio'; button.name = 'peer'; button.value = String(i);
          button.onchange = () => { index = i; choose.disabled = false; };
          const name = document.createElement('strong'), details = document.createElement('small');
          name.textContent = c.name || 'Unnamed camera';
          details.textContent = c.address + (c.type ? ' · Random' : ' · Public') + ' · ' + c.rssi + ' dBm';
          name.append(details); label.append(button, name); options.append(label);
        });
      } else if ((list && scan.id !== list.id) || !['waiting', 'scanning', 'ready'].includes(scan.state)) {
        return result('The scan ended. Check the camera and search again.', 'error');
      }
      await sleep(500);
    }
  } finally {
    dialog.close();
    if (started && !confirmed && client && !client.uncertain) await client.request(CMD.CANCEL_SCAN);
  }
  if (!confirmed) return result('Search cancelled or expired. No camera was selected.');
  await client.chooseCamera(list, index);
  result('Pairing with ' + list.cameras[index].address + '. Check the camera for an approval prompt.');
  const deadline = performance.now() + 140000;
  while (performance.now() < deadline) {
    await sleep(1000);
    const status = await client.nearby();
    const value = await client.info(); showInfo(value);
    if (status.id !== list.id) break;
    if (status.state === 'save_error') return result(profileWarning, 'error');
    if (status.state === 'failed') return result('Selected camera not verified. The previous pairing was kept. Check the camera and try again.', 'error');
    if (status.state === 'saved') return result('Verified and saved ' + list.cameras[index].address + '. Check reconnection after restart.', 'success');
    if (!['queued', 'pairing'].includes(status.state)) break;
  }
  result('Pairing outcome unconfirmed. Check camera status before trying again.', 'error');
}
$('pair').addEventListener('click', async () => {
  const hadPicker = current?.telemetry?.picker_version === 1;
  await run(pairCamera);
  if (hadPicker && document.activeElement === document.body) $('pair').focus({preventScroll: true});
});
async function pairCamera() {
  if (current.telemetry?.picker_version === 1) return pickCamera();
  if (current.camera === 3 && !window.confirm('Start a new GoPro search? This clears the saved GoPro pairing and Bluetooth bond.')) return;
  await client.request(CMD.PAIR); result('Pairing for up to 120 seconds. Watch for a prompt on the camera.');
  const deadline = performance.now() + 120000;
  while (performance.now() < deadline) {
    await sleep(1000); const value = await client.info(); showInfo(value);
    if (value.profile_save_error && !value.command_pending && [7, 11].includes(value.phase))
      return result(profileWarning, 'error');
    if (value.phase === 7 && !value.command_pending) { result('Camera paired and connected. Check reconnection after restart.', 'success'); return; }
    if ([9, 10, 11, 12].includes(value.phase) && !value.command_pending) {
      return result(phases[value.phase] + '. Check the camera model and pairing mode, then try again.', 'error');
    }
  }
  result('Pairing unconfirmed. Check the camera screen and refresh the device status.', 'error');
}
$('save-layout').addEventListener('click', () => {
  renderLayout();
  for (const input of layoutInputs) if (!input.reportValidity()) return;
  return run(async () => {
    const count = current.settings_raw === undefined ? undefined : Number($('osd').value);
    showInfo(await client.setLayout(layoutInputs.map(input => input.value), count), 'layout');
    result('OSD layout saved and verified after restart.' + (count ? ' Active lines · ' + count : ''), 'success');
  });
});
$('reset-layout').addEventListener('click', () => {
  for (const field of layoutInputs) field.value = '';
  renderLayout();
});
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
  result('Wi-Fi mode requested. Connect your phone to the hotspot in Tools → Wi-Fi maintenance and open the URL. If the hotspot does not appear, check the module status again. The flight controller is still in passthrough. Power cycle it when finished.');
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
  const problem = current && updateProblem(pkg, current);
  result(problem || 'Package contents, manifest and hash verified. The module is checked again before writing.', problem ? 'error' : 'success');
}, false));
// Only the hosted site attaches a release panel. Both paths use the same
// session, cancellation, pre-write device checks and post-reboot verification.
export function attachFirmwarePanel(render) {
  if (wifiPage) return;
  firmwarePanel = render;
  renderControls();
  return (download, device) => {
    if (current !== device || !current || busy || current.camera_busy || current.reset_pending ||
        updateProblem(download, current)) return;
    $('firmware-section').open = true;
    if ($('tools').hidden) location.hash = 'firmware-section';
    return run(() => flashFirmware(download, device));
  };
}
$('flash').addEventListener('click', () => run(() => flashFirmware(pkg)));
async function flashFirmware(selectedPackage, expectedDevice) {
  flashing = updating = true; cancelRequested = false; $('progress').value = 0; renderControls();
  const started = performance.now(); result('Starting update. Keep power connected, this tab in the foreground and your computer awake.');
  const value = await client.update(selectedPackage, progress => {
    $('progress').value = progress.sent * 100 / progress.total;
    if (progress.phase === 'verify') {
      flashing = false; renderControls(); $('progress-text').textContent = 'Transfer complete · Verifying firmware, restart and fingerprint…';
    } else {
      const rate = progress.sent / ((performance.now() - started) / 1000);
      $('progress-text').textContent = `${Math.floor(progress.sent * 100 / progress.total)}% · ${(progress.sent / 1024).toFixed(0)} / ${(progress.total / 1024).toFixed(0)} KiB · ${(rate / 1024).toFixed(1)} KiB/s`;
    }
  }, () => cancelRequested, expectedDevice);
  showInfo(value, 'all'); $('progress-text').textContent = 'Update complete · Version and ELF fingerprint verified';
  result(wifiPage ? 'Firmware and ELF fingerprint verified after restart. Exit Wi-Fi when you finish setup.' : 'New firmware started. Version and ELF fingerprint verified. Power cycle the flight controller.', 'success');
}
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
$('support').hidden = supported;
if (!supported) $('phone-help').open = true;
if (wifiPage) {
  $('first-use').hidden = true;
  $('wifi-enter').hidden = true;
  $('connect').textContent = 'Connect over Wi-Fi';
  $('disconnect').textContent = 'Disconnect page';
  $('connection-title').textContent = 'Connect to RotorREC';
  $('connection-description').textContent = 'Change settings and update firmware over the module’s Wi-Fi.';
  $('transport-label').textContent = 'Local Wi-Fi';
  $('uart').closest('label').hidden = true; $('direct').closest('label').hidden = true;
  $('connection-hint').textContent = 'Stay on the hotspot even without internet. Wi-Fi exits after 10 idle minutes. Save changes before leaving.';
  document.body.classList.add('wifi');
  $('maintenance-notice').textContent = 'Remove propellers and keep the FC disarmed. Camera and FC controls are paused. Exit Wi-Fi when done. If you used USB passthrough, power-cycle the FC afterward.';
  for (const link of document.querySelectorAll('a[href^="bf-setup.html"]')) link.hidden = true;
  $('help-link').removeAttribute('target');
  $('help-link').href = '#wifi-section'; $('help-link').textContent = 'Wi-Fi help';
}
showPage();
