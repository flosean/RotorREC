import {SerialTransport} from './serial.mjs';
import {AuxRetry} from './aux-detection.mjs';
import {FlightSetup, unpackPosition, proposedPositions} from './bf-setup.mjs';
const $ = id => document.getElementById(id);
let transport, setup, snapshot, reviewed, detection, busy = false;
for (let i = 0; i < 4; i++) {
  const row = document.createElement('div'); row.className = 'settings-grid';
  row.innerHTML = `<label class="check"><input id="enable-${i}" name="enable-${i}" type="checkbox">Custom Message ${i + 1}</label><label>X<input id="x-${i}" name="x-${i}" inputmode="numeric" autocomplete="off" type="number" min="0" max="47"></label><label>Y<input id="y-${i}" name="y-${i}" inputmode="numeric" autocomplete="off" type="number" min="0" max="30"></label><span id="old-${i}" class="hint"></span>`;
  $('rows').append(row);
}
if ('serial' in navigator && window.isSecureContext) $('status').textContent = '';
function controls() {
  $('placement-card').hidden = $('export').hidden = !snapshot;
  $('close').hidden = !transport;
  $('read').disabled = busy || !('serial' in navigator) || !window.isSecureContext;
  $('read').textContent = snapshot ? 'Read again' : transport ? 'Read OSD settings' : 'Connect and read flight controller';
  $('detect-aux').disabled = $('read').disabled;
  $('detect-aux').textContent = transport ? 'Detect AUX channel' : 'Connect and detect AUX';
  $('cancel-aux').hidden = !detection;
  $('close').disabled = busy || !transport; $('placement').disabled = busy || !snapshot || setup?.uncertain;
  $('ground').disabled = busy || !reviewed;
  $('apply').disabled = busy || !reviewed || !$('ground').checked; $('export').disabled = busy || !snapshot;
}
function drawCanvas() {
  if (!snapshot) return;
  const {cols, rows} = snapshot.canvas;
  const canvas = $('canvas-preview'), labels = [];
  canvas.style.setProperty('--cols', cols);
  canvas.style.setProperty('--rows', rows);
  canvas.replaceChildren();
  for (let i = 0; i < 4; i++) {
    if (!$('enable-' + i).checked) continue;
    const x = $('x-' + i).valueAsNumber, y = $('y-' + i).valueAsNumber;
    if (!Number.isInteger(x) || !Number.isInteger(y) || x < 0 || x + 16 > cols || y < 0 || y >= rows) {
      labels.push('Line ' + (i + 1) + ' outside canvas');
      continue;
    }
    const line = document.createElement('span');
    line.textContent = 'CAM ' + (i + 1);
    Object.assign(line.style, {left: x / cols * 100 + '%', top: y / rows * 100 + '%',
      width: 1600 / cols + '%', height: 100 / rows + '%'});
    canvas.append(line);
    labels.push('Line ' + (i + 1) + ' (' + x + ', ' + y + ')');
  }
  canvas.setAttribute('aria-label', labels.join(', ') || 'All four lines hidden');
  $('canvas-summary').textContent = cols + ' × ' + rows + ' · Custom Messages only. Check for overlap with other elements in your goggles.';
}
function invalidate() { drawCanvas(); reviewed = null; $('ground').checked = false; $('proposal').textContent = 'Preview the updated positions before applying them.'; controls(); }
function clearSnapshot() {
  snapshot = reviewed = null;
  clearAux();
  $('ground').checked = false;
  $('proposal').textContent = $('modes').textContent = '';
  for (let i = 0; i < 4; i++) {
    $(`x-${i}`).value = $(`y-${i}`).value = $(`old-${i}`).textContent = '';
    $(`enable-${i}`).checked = false;
  }
}
function show(value) {
  clearAux();
  snapshot = value; reviewed = null; $('ground').checked = false;
  $('status').textContent = `Betaflight API ${value.api} · Canvas ${value.canvas.cols} × ${value.canvas.rows} · OSD profile ${value.profile}\nDisarmed. Failsafe is inactive.`;
  $('modes').textContent = value.modes.filter(m => m.id >= 40 && m.id <= 43).map(m => `USER${m.id - 39}: AUX${m.aux} ${m.low}–${m.high}`).join(' · ') || 'No AUX ranges assigned to USER1–4. ARM mode follows the flight controller directly. Assign a USER switch for USER, Button or Combi mode.';
  value.positions.forEach((raw, i) => {
    $(`x-${i}`).max = value.canvas.cols - 16;
    $(`y-${i}`).max = value.canvas.rows - 1;
    const p = unpackPosition(raw, value.profile); $(`x-${i}`).value = p.x; $(`y-${i}`).value = p.y; $(`enable-${i}`).checked = p.enabled;
    $(`old-${i}`).textContent = `Current ${p.enabled ? 'visible' : 'hidden'} (${p.x}, ${p.y})`;
  });
  drawCanvas();
  $('proposal').textContent = 'No changes to preview.'; controls();
}
async function run(action, onError) {
  if (busy) return; busy = true; controls();
  try { await action(); } catch (error) {
    clearSnapshot();
    $('status').textContent = !transport && error.name === 'NotFoundError' ? 'No port selected. Choose the flight controller USB port when ready.' : error.message;
    onError?.($('status').textContent);
    if (!setup || setup.uncertain) {
      try { await transport?.close(); } catch {}
      transport = setup = null;
    }
  }
  finally { busy = false; controls(); }
}
async function connect() {
  if (!transport) { transport = new SerialTransport(await navigator.serial.requestPort()); await transport.open(); setup = new FlightSetup(transport); }
}
$('read').onclick = () => run(async () => {
  await connect();
  show(await setup.read());
});
function auxStatus(message, kind = '') {
  if ($('aux-status').textContent !== message) $('aux-status').textContent = message;
  $('aux-status').dataset.kind = kind;
}
function clearAux() {
  auxStatus('');
  $('aux-result').hidden = true;
  for (const field of ['channel', 'off', 'on', 'range', 'uses', 'advice']) $('aux-' + field).textContent = '';
}
function showAux(r) {
  $('aux-channel').textContent = 'AUX' + r.aux;
  $('aux-off').textContent = r.off + ' µs';
  $('aux-on').textContent = r.on + ' µs';
  $('aux-range').textContent = r.user ? r.low + '–' + r.high + ' µs' : 'Review Modes';
  $('aux-uses').textContent = r.labels.length ? 'Assigned in Modes · ' + r.labels.join(' · ') : 'No direct mode ranges on AUX' + r.aux + '.';
  if (r.kind === 'verified') {
    auxStatus('AUX' + r.aux + ' verified · ' + r.user + ' followed OFF → ON → OFF.', r.kind);
    $('aux-advice').textContent = 'Select ' + r.user + ' as the recording switch in RotorREC. Keep GoPro HiLight on a separate switch.';
  } else if (r.kind === 'suggested') {
    auxStatus('AUX' + r.aux + ' detected · Suggested mode ' + r.user + '.');
    $('aux-advice').textContent = 'Check that ' + r.user + ' is free of PINIO and HiLight duties. Disconnect here, then in Betaflight Modes assign ' +
      r.user + ' to AUX' + r.aux + ' at ' + r.low + '–' + r.high + ' µs. Save and repeat detection to verify. Select the same USER in RotorREC.';
  } else {
    auxStatus('AUX' + r.aux + ' detected · Review required.', r.kind);
    $('aux-advice').textContent = r.reason;
  }
  $('aux-result').hidden = false;
}
async function detectSwitch() {
  clearAux();
  await connect();
  detection = new AbortController();
  controls();
  auxStatus('Hold the recording switch OFF while the receiver settles.');
  try {
    const result = await setup.detectAux(detection.signal, (phase, channel, value) => {
      if (detection.signal.aborted) return;
      if (phase === 'on') auxStatus('Move the switch to the recording position and hold it.');
      if (phase === 'return') auxStatus('AUX' + channel + ' · ' + value + ' µs. Return the switch to OFF and hold it.');
    });
    if (!snapshot) $('status').textContent = 'Connected to the flight controller. Read OSD settings to edit positions.';
    if (result) showAux(result);
    else auxStatus('Detection canceled. No settings changed.');
  } catch (error) {
    if (!(error instanceof AuxRetry)) throw error;
    if (!snapshot) $('status').textContent = 'Connected to the flight controller.';
    auxStatus(error.message, 'review');
  } finally { detection = null; }
}
$('detect-aux').onclick = () => run(detectSwitch, message => auxStatus(message, 'review'));
$('cancel-aux').onclick = () => {
  detection?.abort();
  auxStatus('Stopping detection…');
};
$('close').onclick = () => run(async () => {
  await transport.close(); transport = setup = null; clearSnapshot();
  $('status').textContent = 'Disconnected. If you saved changes, power-cycle the flight controller and check your goggles.';
});
function placeLines(count) {
  for (let i = 0; i < count; i++) {
    $(`x-${i}`).value = snapshot.canvas.cols === 16 ? 0 : 1;
    $(`y-${i}`).value = i;
    $(`enable-${i}`).checked = true;
  }
  invalidate();
}
$('preset-basic').onclick = () => placeLines(2);
$('preset').onclick = () => placeLines(4);
$('preview').onclick = () => {
  invalidate();
  const value = Array.from({length: 4}, (_, i) => ({
    x: $(`x-${i}`).valueAsNumber, y: $(`y-${i}`).valueAsNumber, enabled: $(`enable-${i}`).checked
  }));
  let proposed;
  try { proposed = proposedPositions(snapshot, value); }
  catch (error) { $('proposal').textContent = error.message; return; }
  const changes = [];
  proposed.forEach((position, i) => {
    if (position === snapshot.positions[i]) return;
    const p = value[i];
    changes.push(`Custom Message ${i + 1}: ${$(`old-${i}`).textContent} → ${p.enabled ? 'visible' : 'hidden'} (${p.x}, ${p.y})`);
  });
  if (!changes.length) {
    $('proposal').textContent = 'These positions already match the flight controller. Nothing to save.';
    return;
  }
  reviewed = value;
  $('proposal').textContent = changes.join('\n');
  controls();
};
$('rows').addEventListener('input', invalidate); $('ground').onchange = controls;
$('apply').onclick = async () => {
  if (!reviewed || !$('ground').checked) return;
  await run(async () => {
    $('proposal').textContent = 'Checking the flight controller and saving changes. Keep USB connected.';
    show(await setup.apply(snapshot, reviewed));
    $('status').textContent += '\nSaved and verified all four positions. Power-cycle the flight controller and check the OSD in your goggles.';
  });
  $('status').scrollIntoView({block: 'center'});
};
$('export').onclick = () => { const link = document.createElement('a'); link.href = URL.createObjectURL(new Blob([JSON.stringify({captured_at: new Date().toISOString(), flight_controller: snapshot}, null, 2)], {type: 'application/json'})); link.download = 'rotorrec-betaflight-check.json'; link.click(); setTimeout(() => URL.revokeObjectURL(link.href), 1000); };
window.addEventListener('beforeunload', e => { if (transport) { e.preventDefault(); e.returnValue = ''; } });
controls();
