import {SerialTransport} from './serial.mjs';
import {FlightSetup, unpackPosition, proposedPositions} from './bf-setup.mjs';
const $ = id => document.getElementById(id);
let transport, setup, snapshot, reviewed, busy = false;
for (let i = 0; i < 4; i++) {
  const row = document.createElement('div'); row.className = 'settings-grid';
  row.innerHTML = `<label class="check"><input id="enable-${i}" type="checkbox">Custom Message ${i + 1}</label><label>X<input id="x-${i}" type="number" min="0" max="47"></label><label>Y<input id="y-${i}" type="number" min="0" max="30"></label><span id="old-${i}" class="hint"></span>`;
  $('rows').append(row);
}
function controls() {
  $('read').disabled = busy || !('serial' in navigator) || !window.isSecureContext;
  $('close').disabled = busy || !transport; $('placement').disabled = busy || !snapshot || setup?.uncertain;
  $('apply').disabled = busy || !reviewed || !$('ground').checked; $('export').disabled = busy || !snapshot;
}
function invalidate() { reviewed = null; $('ground').checked = false; $('proposal').textContent = 'Preview the updated positions before applying them.'; controls(); }
function show(value) {
  snapshot = value; reviewed = null; $('ground').checked = false;
  $('status').textContent = `Betaflight API ${value.api} · Canvas ${value.canvas.cols} × ${value.canvas.rows} · OSD profile ${value.profile}\nDisarmed. Failsafe is inactive.`;
  $('modes').textContent = value.modes.filter(m => m.id >= 40 && m.id <= 43).map(m => `USER${m.id - 39}: AUX${m.aux} ${m.low}–${m.high}`).join(' · ') || 'No AUX ranges assigned to USER1–4. ARM mode follows the flight controller directly. Assign a USER switch for USER, Button or Combi mode.';
  value.positions.forEach((raw, i) => {
    $(`x-${i}`).max = value.canvas.cols - 16;
    $(`y-${i}`).max = value.canvas.rows - 1;
    const p = unpackPosition(raw, value.profile); $(`x-${i}`).value = p.x; $(`y-${i}`).value = p.y; $(`enable-${i}`).checked = p.enabled;
    $(`old-${i}`).textContent = `Current ${p.enabled ? 'visible' : 'hidden'} (${p.x}, ${p.y})`;
  });
  $('proposal').textContent = 'No changes to preview.'; controls();
}
async function run(action) {
  if (busy) return; busy = true; controls();
  try { await action(); } catch (error) {
    reviewed = null; $('status').textContent = error.message;
    if (!setup || setup.uncertain) {
      try { await transport?.close(); } catch {}
      transport = setup = snapshot = null;
      $('status').textContent += '\nPower-cycle the flight controller before reconnecting. Read it again to check which changes were saved.';
    }
  }
  finally { busy = false; controls(); }
}
$('read').onclick = () => run(async () => {
  if (!transport) { transport = new SerialTransport(await navigator.serial.requestPort()); await transport.open(); setup = new FlightSetup(transport); }
  show(await setup.read());
});
$('close').onclick = () => run(async () => { await transport.close(); transport = setup = snapshot = reviewed = null; $('status').textContent = 'Disconnected. Power-cycle the flight controller, check the OSD in your goggles and test starting and stopping a recording.'; });
$('preset').onclick = () => { for (let i = 0; i < 4; i++) { $(`x-${i}`).value = snapshot.canvas.cols === 16 ? 0 : 1; $(`y-${i}`).value = i; $(`enable-${i}`).checked = true; } invalidate(); };
$('preview').onclick = () => run(async () => {
  const value = Array.from({length: 4}, (_, i) => ({
    x: $(`x-${i}`).valueAsNumber, y: $(`y-${i}`).valueAsNumber, enabled: $(`enable-${i}`).checked
  }));
  proposedPositions(snapshot, value);
  reviewed = value;
  $('proposal').textContent = value.map((p, i) => `Custom Message ${i + 1}: ${$(`old-${i}`).textContent} → ${p.enabled ? 'visible' : 'hidden'} (${p.x}, ${p.y})`).join('\n');
  $('ground').checked = false;
});
$('rows').addEventListener('input', invalidate); $('ground').onchange = controls;
$('apply').onclick = () => run(async () => { if (!reviewed || !$('ground').checked) return; show(await setup.apply(snapshot, reviewed)); $('status').textContent += '\nSaved and verified all four positions. Power-cycle the flight controller and check the OSD in your goggles.'; });
$('export').onclick = () => { const link = document.createElement('a'); link.href = URL.createObjectURL(new Blob([JSON.stringify({captured_at: new Date().toISOString(), flight_controller: snapshot}, null, 2)], {type: 'application/json'})); link.download = 'rotorrec-betaflight-check.json'; link.click(); setTimeout(() => URL.revokeObjectURL(link.href), 1000); };
window.addEventListener('beforeunload', e => { if (transport) { e.preventDefault(); e.returnValue = ''; } });
controls();
