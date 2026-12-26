import { decodeSettings, encodeLayout } from './protocol.mjs';

export const modes = [
  'Start with the switch low. Switch high to record and low to stop.',
  'Follow the flight controller’s arm state. No USER switch is needed.',
  'Assign a momentary button in Betaflight. Press once to record and again to stop.',
  'Combine automatic recording with a momentary button. Press during the countdown to keep recording.',
  'Monitor the camera only. Radio recording and HiLight are off. Camera and BOOT controls still work.'
];

export function settingsPolicy(info, selected, mode, autoStop) {
  const extended = info?.control_raw !== undefined;
  const automatic = extended && (mode === 1 || mode === 3);
  const active = !!info && info.camera === selected;
  const gopro = active && selected === 3 && info.gopro_controls === 1;
  return {
    automatic, delay: automatic && autoStop,
    user: !extended || (mode !== 1 && mode !== 4),
    gopro, tag: gopro && mode !== 4,
    action2: active && selected === 2,
    changed: !!info && !active,
  };
}

export function pairingBlock(info, selected) {
  if (!info) return 'Connect to read the saved camera.';
  if (info.reset_pending || info.storage_error) return 'Check the storage or reset message above before pairing.';
  if (selected !== info.camera) return 'Save the camera selection and restart before pairing the new camera.';
  if (info.phase === 13 || info.link_paused || [info.settings_raw, info.saved_settings_raw]
    .some(raw => raw !== undefined && decodeSettings(raw).link_paused))
    return 'Turn off Link Pause in Recording and save settings before pairing.';
  if (info.wifi_active) return 'Save any changes and select Exit Wi-Fi. Hold BOOT for about 2 seconds after startup and release to pair.';
  if (info.command_pending || [3, 5].includes(info.phase)) return 'Check the camera for a prompt and wait for the current operation to finish.';
  if (info.camera_busy || [4, 5].includes(info.record_result) || (info.phase === 7 &&
    (info.recording || info.saving || !info.recording_valid || info.telemetry?.starting)))
    return 'Check the camera and wait for confirmed standby before pairing.';
  return '';
}

// A normal USB passthrough session interrupts FC polling. Ages always refer to
// the last refresh and an empty history must never imply a disarmed FC.
export function controlHistory(info) {
  const h = info?.telemetry?.history;
  if (!h) return [['History', 'Unavailable on this firmware.']];
  const age = (label, seconds) => Number.isInteger(seconds) ? label + ' · ' + seconds + ' s ago' : 'No sample';
  const inputs = {valid: 'Valid', paused: 'Link Pause', off: 'Control off', unmapped: 'Check mode assignments',
    failsafe: 'Failsafe', waiting_low: 'Waiting for 200 ms with the switch low'};
  const issues = {'!REC FAILED': 'Start failed', '!NOT STOPPED': 'Stop failed', '!REC UNKNOWN': 'Recording status lost',
    '!REC STOPPED': 'Recording stopped unexpectedly', '!STOP NOT SAVED': 'Stop request could not be saved',
    profile_save_failed: 'Camera could not be saved', scan_failed: 'Camera not found', pair_rejected: 'Pairing rejected',
    unsupported_services: 'Unsupported camera services', subscribe_failed: 'Status subscription failed',
    osd_rejected: 'Flight controller rejected OSD text'};
  const input = [inputs[h.input], ['Disarmed', 'Armed'][h.armed],
    [0, 1].includes(h.user) && 'USER' + (info.user_mode_id - 39) + (h.user ? ' high' : ' low')].filter(Boolean).join(' · ');
  const issue = [issues[h.issue] || h.issue, h.issue_warning].filter(Boolean).join(' · ');
  const d = info.diagnostics;
  const n = d?.nano_0280;
  return [
    ...(d?.wake_result ? [['DJI wake this boot', d.wake_result + ' · Broadcasts sent · ' + d.wake_broadcasts]] : []),
    ...(d?.status_recovery ? [['DJI status recovery', d.status_recovery]] : []),
    ...(d ? [
      ['Before setup', Number.isInteger(d.sample_age_s) ? age(d.wait, d.sample_age_s) : d.wait],
      ['Last stop request', age(d.stop, d.stop_age_s)],
      ['Last blocked start', age(d.blocked, d.blocked_age_s)],
      ['Last confirmed REC', age('Camera reported recording', d.rec_age_s)],
      ['Last start retry', age('Recording still requested after 20 s', d.retry_age_s)],
    ] : []),
    ...(n ? [['Nano 02/80', '+17 ' + n.at_17 + ' · +29 ' + n.at_29 + ' · raw bytes']] : []),
    ['Last issue', issue ? age(issue, h.issue_age_s) : 'None observed this boot'],
    ...(Number.isInteger(h.uart_tx) && h.uart_tx >= 0 && Number.isInteger(h.uart_rx) && h.uart_rx >= 0 ?
      [['Module UART', 'TX GPIO' + h.uart_tx + ' · RX GPIO' + h.uart_rx +
        (h.swapped ? ' · Swapped' : ' · Standard') + (h.msp ? ' · Betaflight identified this boot' : ' · Management only')]] : []),
    ['FC input', age(input, h.fc_age_s)],
    ['Last request', age(['Stop', 'Start'][h.request], h.request_age_s)],
    ['At pause', ({start: 'Waiting to start', stop: 'Stop unconfirmed', countdown: 'Stop countdown',
      review: 'Previous stop unconfirmed. Check the camera. No automatic stop queued.'})[h.pending] || 'No pending request observed'],
    ['Camera', age(h.camera, h.camera_age_s)],
    ['Last OSD write', ({ack: 'Acknowledged', no_ack: 'No acknowledgement', rejected: 'Rejected'})[h.osd] || 'No sample'],
    ['Last OSD ACK', age('Text received by FC', h.ack_age_s)],
  ];
}

// Only offer fields reported by the selected adapter. Templates remain portable.
export const osdFields = {
  state: 'Status', battery: 'Battery', elapsed: 'Elapsed', remaining: 'Time left',
  format: 'Video format', space: 'Free space', mode: 'Camera mode', preset: 'Preset',
  tags: 'HiLight count', eis: 'Stabilization', voltage: 'Voltage', bat_temp: 'Battery temperature',
  current: 'Battery current', total: 'Total capacity',
};
export function supportsField(name, camera, extended) {
  if (['voltage', 'bat_temp', 'current', 'total'].includes(name)) return camera === 2 && extended;
  if (name === 'tags') return camera === 3;
  if (name === 'eis') return camera === 1;
  if (name === 'preset') return camera === 1 || camera === 3;
  return name !== 'format' || camera !== 4;
}

// Examples mirror bf_camera_osd_layout. They never feed live status or saved settings.
export function sampleLayout(rows, lines, camera, extended, scenario = 'recording') {
  const offline = scenario === 'offline', low = scenario === 'low';
  const elapsed = camera === 2 ? '~01:23' : '01:23';
  const storage = camera === 4 ? 'INT' : camera === 2 ? 'MEM' : 'SD';
  const alerts = {hot: '!CAM TOO HOT', failed: '!NOT STOPPED', starting: 'REC STARTING',
    countdown: 'REC STOP IN 5S', review: '!REC STILL ON', low: '!LOW CAM BAT'};
  const state = alerts[scenario] ?? ({standby: 'CAM STANDBY', offline: 'CAM NO LINK',
    saving: 'CAM BUSY'})[scenario] ?? (lines === 4 ? 'CAM REC ' + elapsed : 'CAM REC');
  const values = {
    state, battery: offline ? 'B--' : low ? 'LOW BAT 8%' : 'B83%',
    elapsed: ['recording', 'failed', 'countdown', 'review', 'low'].includes(scenario) ? elapsed : '--',
    remaining: offline ? 'R--' : 'R12:34', format: '4K 60', space: storage + (offline ? ' --' : ' 8240MB'),
    mode: offline ? 'MODE --' : 'VIDEO', preset: camera === 1 ? 'C1' : 'P1', tags: 'H2', eis: 'RS',
    voltage: '3.98V', bat_temp: '31.5C', current: '-320mA', total: '32000MB',
  };
  for (const key of ['format', 'preset', 'tags', 'eis', 'voltage', 'bat_temp', 'current', 'total']) {
    if (offline || !supportsField(key, camera, extended))
      values[key] = key === 'tags' ? 'H--' : key === 'format' ? 'FORMAT --' : '--';
  }
  const defaults = [state, offline ? 'CAM BAT --' : low ? 'LOW BAT 8%' : lines === 4 ? 'B83% R12:34' : 'CAM BAT 83%',
    values.format === 'FORMAT --' ? 'CAM SETTINGS --' : values.format, values.space];
  return rows.map((row, i) => {
    try { encodeLayout([row, '', '', ''], extended); }
    catch (error) { return { error: error.message }; }
    const unsupported = new Set();
    let text = row ? row.replace(/\{([a-z_]+)\}/g, (token, name) => {
      if (!supportsField(name, camera, extended)) unsupported.add(token);
      return values[name];
    }) : defaults[i];
    const protectedLine = i === 0 && !!alerts[scenario];
    if (protectedLine) text = state;
    return {text: text.slice(0, 16), clipped: text.length > 16, overflow: text.slice(16),
      protectedLine, unsupported: [...unsupported]};
  });
}
