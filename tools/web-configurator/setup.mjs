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

// Example values for composing templates offline. Never feed these into live status.
export function sampleLayout(rows, lines, camera, extended) {
  const values = {
    state: lines === 4 ? 'CAM REC 01:23' : 'CAM REC', battery: 'B83%', elapsed: '01:23',
    remaining: 'R12:34', format: '4K 60', space: (camera === 4 ? 'INT' : camera === 2 ? 'MEM' : 'SD') + ' 8240MB',
    mode: 'VIDEO', preset: camera === 1 ? 'C1' : 'P1', tags: 'H2', eis: 'RS',
    voltage: '3.98V', bat_temp: '31.5C', current: '-320mA', total: '32000MB',
  };
  const defaults = [values.state, lines === 4 ? 'B83% R12:34' : 'CAM BAT 83%', values.format, values.space];
  return rows.map((row, i) => {
    try { encodeLayout([row, '', '', ''], extended); }
    catch (error) { return { error: error.message }; }
    const text = row ? row.replace(/\{([a-z_]+)\}/g, (_, name) => values[name]) : defaults[i];
    return { text: text.slice(0, 16), clipped: text.length > 16 };
  });
}
