import { DEVICES } from './devices.js';
import { DryInkFlasher, samePartitionLayout } from './lib/flasher.js';

const $ = (id) => document.getElementById(id);

const state = {
  build: null,
  device: null,
  source: 'latest',
  file: null,
  running: false,
};

const STEP_LABELS = {
  ota: [
    ['download', 'Get firmware'],
    ['connect', 'Connect to reader'],
    ['inspect', 'Check chip and partitions'],
    ['write', 'Write firmware to spare slot'],
    ['boot', 'Switch to the new firmware'],
    ['finish', 'Disconnect'],
  ],
  'app-only': [
    ['download', 'Get firmware'],
    ['connect', 'Connect to reader'],
    ['inspect', 'Check chip and partitions'],
    ['write', 'Write app partition'],
    ['finish', 'Restart reader'],
  ],
};

init();

async function init() {
  if (!navigator.serial) $('unsupported').hidden = false;
  renderDevices();
  document.querySelectorAll('input[name="source"]').forEach((el) =>
    el.addEventListener('change', () => { state.source = el.value; render(); }));
  $('file').addEventListener('change', (e) => { state.file = e.target.files[0] || null; render(); });
  $('install').addEventListener('click', install);

  try {
    const res = await fetch('build.json', { cache: 'no-store' });
    if (!res.ok) throw new Error(res.status);
    state.build = await res.json();
  } catch {
    state.build = null;
  }
  render();
}

function renderDevices() {
  const root = $('devices');
  for (const device of DEVICES) {
    const label = document.createElement('label');
    label.className = 'device';
    label.innerHTML = `<input type="radio" name="device" value="${device.id}"><span class="name"></span><span class="chip"></span>`;
    label.querySelector('.name').textContent = device.name;
    label.querySelector('.chip').textContent = device.mode === 'app-only' ? 'App partition only' : 'Update slot';
    label.querySelector('input').addEventListener('change', () => { state.device = device; render(); });
    root.append(label);
  }
}

function buildEntry() {
  return state.device && state.build?.devices?.[state.device.id];
}

function render() {
  const device = state.device;
  const entry = buildEntry();

  // Build summary
  const summary = $('build-summary');
  if (!state.build) {
    summary.textContent = 'No published build found.';
  } else {
    const when = new Date(state.build.builtAt).toLocaleDateString(undefined, { year: 'numeric', month: 'short', day: 'numeric' });
    const parts = [state.build.version, `built ${when}`, `commit ${state.build.commit.slice(0, 7)}`].filter(Boolean);
    summary.textContent = '';
    summary.append(parts.join(' · '));
    if (entry) summary.append(` · ${(entry.size / 1048576).toFixed(1)} MB`);
  }

  $('file-row').hidden = state.source !== 'file';
  const dl = $('download');
  $('download-row').hidden = !(state.source === 'latest' && entry);
  if (entry) {
    dl.href = entry.file;
    dl.setAttribute('download', entry.file.split('/').pop());
  }

  // Device notes
  const notes = $('device-notes');
  notes.textContent = '';
  if (device) {
    const ol = document.createElement('ol');
    for (const line of device.before) {
      const li = document.createElement('li');
      li.textContent = line;
      ol.append(li);
    }
    notes.append(ol);
    if (device.safety) {
      const p = document.createElement('p');
      p.className = 'notice';
      p.textContent = device.safety;
      notes.append(p);
    }
  } else {
    notes.innerHTML = '<p class="muted">Choose a reader first.</p>';
  }

  const haveFirmware = state.source === 'file' ? !!state.file : !!entry;
  $('install').disabled = state.running || !device || !haveFirmware || !navigator.serial;
  $('install').textContent = device ? `Connect and install on ${device.name}` : 'Connect and install';
  document.querySelectorAll('#devices input, input[name="source"], #file').forEach((el) => { el.disabled = state.running; });
}

// --- Progress UI ---

let stepIds = [];

function startProgress(mode) {
  stepIds = STEP_LABELS[mode].map(([id]) => id);
  const ol = $('steps');
  ol.textContent = '';
  for (const [id, label] of STEP_LABELS[mode]) {
    const li = document.createElement('li');
    li.dataset.step = id;
    li.textContent = label;
    ol.append(li);
  }
  $('log').textContent = '';
  setBar(0);
  setStatus('', '');
  $('progress').hidden = false;
}

function setStep(id) {
  const idx = stepIds.indexOf(id);
  document.querySelectorAll('#steps li').forEach((li, i) => {
    li.className = i < idx ? 'done' : i === idx ? 'active' : '';
  });
}

function finishSteps(ok) {
  document.querySelectorAll('#steps li').forEach((li) => {
    if (ok) li.className = 'done';
    else if (li.className === 'active') li.className = 'failed';
  });
}

function setBar(pct) {
  $('bar').style.width = `${pct}%`;
  $('bar').parentElement.setAttribute('aria-valuenow', String(Math.round(pct)));
}

function setStatus(text, kind) {
  const el = $('status');
  el.textContent = text;
  el.className = `status ${kind}`;
}

function log(line) {
  const el = $('log');
  el.textContent += `${line}\n`;
  el.scrollTop = el.scrollHeight;
}

// --- Firmware ---

async function sha256Hex(data) {
  const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', data));
  return Array.from(digest, (b) => b.toString(16).padStart(2, '0')).join('');
}

async function getFirmware() {
  if (state.source === 'file') {
    log(`Using local file ${state.file.name} (${state.file.size} bytes).`);
    return new Uint8Array(await state.file.arrayBuffer());
  }
  const entry = buildEntry();
  log(`Downloading ${entry.file} from commit ${state.build.commit.slice(0, 7)}.`);
  const res = await fetch(entry.file, { cache: 'no-store' });
  if (!res.ok) throw new Error(`Firmware download failed (HTTP ${res.status}).`);
  const data = new Uint8Array(await res.arrayBuffer());
  if (data.length !== entry.size || (await sha256Hex(data)) !== entry.sha256) {
    throw new Error('The downloaded firmware does not match its checksum. Reload the page and try again.');
  }
  log('Checksum matches the published build.');
  return data;
}

// Sticky and EEGO stock bootloaders can't start an app from an OTA slot, so
// only update readers that already carry DryInk's partition table.
function layoutCheck(device) {
  if (!device.requiresDryInkLayout) return undefined;
  const expected = buildEntry()?.layout;
  return (partitions) => {
    if (!expected || !samePartitionLayout(partitions, expected)) {
      throw new Error(
        `This ${device.name} doesn’t have DryInk’s partition layout, so it probably still runs stock firmware. ` +
        'Do the first install with the CrossInk installer or PlatformIO, then use this page for updates. Nothing was written.'
      );
    }
  };
}

// --- Install ---

async function install() {
  const device = state.device;
  if (!device || state.running) return;

  // requestPort must run before any await, while the click still counts as
  // a user gesture.
  let portPromise;
  try {
    portPromise = DryInkFlasher.requestPort();
  } catch (err) {
    setStatus(err.message, 'err');
    return;
  }

  state.running = true;
  render();
  startProgress(device.mode);

  let flasher = null;
  try {
    let port;
    try {
      port = await portPromise;
    } catch (err) {
      throw new Error(err.name === 'NotFoundError'
        ? 'No reader was selected. If yours wasn’t listed, check the cable carries data, then try again.'
        : `Couldn’t open the USB connection: ${err.message}`);
    }

    setStep('download');
    const firmware = await getFirmware();

    flasher = new DryInkFlasher(port, { expectedChip: device.chip, deviceName: device.name });
    const common = {
      onStep: setStep,
      onProgress: (_, done, total) => setBar((done / total) * 100),
      log,
    };
    let result;
    if (device.mode === 'app-only') {
      const target = buildEntry()?.appTarget;
      if (!target) throw new Error('The published build has no app partition for this reader. Nothing was written.');
      result = await flasher.flashAppOnly(firmware, { ...common, expectedTarget: target });
    } else {
      result = await flasher.flashOta(firmware, { ...common, checkPartitions: layoutCheck(device) });
    }
    log(`Done: wrote ${result.slot} at 0x${result.offset.toString(16)}.`);
    finishSteps(true);
    setBar(100);
    setStatus(`DryInk is installed. ${device.after}`, 'ok');
  } catch (err) {
    try { await flasher?.disconnect(true); } catch {}
    finishSteps(false);
    log(`Error: ${err.message}`);
    setStatus(err.message, 'err');
  } finally {
    state.running = false;
    render();
  }
}
