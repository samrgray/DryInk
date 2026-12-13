// Safety tests for the web flasher: node --test flasher/test
import assert from 'node:assert/strict';
import test from 'node:test';
import { createHash } from 'node:crypto';

import {
  DryInkFlasher,
  appOnlyTarget,
  md5,
  otaLayout,
  parseOtadata,
  parsePartitionTable,
  validateFirmwareImage,
} from '../lib/flasher.js';

const PICCO = [
  { type: 'data-nvs', offset: 0x9000, size: 0xc000 },
  { type: 'data-ota', offset: 0x15000, size: 0x2000 },
  { type: 'app-factory', offset: 0x20000, size: 0xc0000 },
  { type: 'app-ota_0', offset: 0xe0000, size: 0xe70000 },
  { type: 'data-spiffs', offset: 0xf50000, size: 0x80000 },
  { type: 'data-coredump', offset: 0xfd0000, size: 0x10000 },
];
const PICCO_TARGET = { type: 'app-ota_0', offset: 0xe0000 };

const DRYINK = [
  { type: 'data-nvs', offset: 0x9000, size: 0x5000 },
  { type: 'data-ota', offset: 0xe000, size: 0x2000 },
  { type: 'app-ota_0', offset: 0x10000, size: 0x640000 },
  { type: 'app-ota_1', offset: 0x650000, size: 0x640000 },
  { type: 'data-spiffs', offset: 0xc90000, size: 0x360000 },
  { type: 'data-coredump', offset: 0xff0000, size: 0x10000 },
];

function crc32Le(seq) {
  let crc = 0;
  for (const byte of [seq & 0xff, (seq >>> 8) & 0xff, (seq >>> 16) & 0xff, seq >>> 24]) {
    crc ^= byte;
    for (let i = 0; i < 8; i++) crc = crc & 1 ? (crc >>> 1) ^ 0xedb88320 : crc >>> 1;
  }
  return (crc ^ 0xffffffff) >>> 0;
}

function otadataWithSeq(seq) {
  const data = new Uint8Array(0x2000).fill(0xff);
  const view = new DataView(data.buffer);
  view.setUint32(0, seq, true);
  view.setUint32(0x18, 2, true);
  view.setUint32(0x1c, crc32Le(seq), true);
  return data;
}

function partitionBinary(table) {
  const out = new Uint8Array(0x1000).fill(0xff);
  const types = {
    'app-factory': [0, 0x00], 'app-ota_0': [0, 0x10], 'app-ota_1': [0, 0x11],
    'data-ota': [1, 0x00], 'data-nvs': [1, 0x02], 'data-coredump': [1, 0x03], 'data-spiffs': [1, 0x82],
  };
  table.forEach((p, i) => {
    const e = new DataView(out.buffer, i * 32, 32);
    for (let j = 0; j < 32; j++) e.setUint8(j, 0);
    e.setUint8(0, 0xaa); e.setUint8(1, 0x50);
    e.setUint8(2, types[p.type][0]); e.setUint8(3, types[p.type][1]);
    e.setUint32(4, p.offset, true); e.setUint32(8, p.size, true);
  });
  out[table.length * 32] = 0xeb;
  out[table.length * 32 + 1] = 0xeb;
  return out;
}

// Smallest valid ESP app image: one segment, checksum, SHA-256 trailer.
function appImage(chipId = 0x0009, payload = 64) {
  const segLen = payload;
  const body = new Uint8Array(24 + 8 + segLen);
  body[0] = 0xe9; body[1] = 1; body[12] = chipId & 0xff; body[13] = chipId >> 8; body[23] = 1;
  new DataView(body.buffer).setUint32(28, segLen, true);
  let xor = 0xef;
  for (let i = 0; i < segLen; i++) { body[32 + i] = i; xor ^= i; }
  const padEnd = (body.length + 16) & ~15;
  const img = new Uint8Array(padEnd + 32);
  img.set(body);
  img[padEnd - 1] = xor;
  img.set(createHash('sha256').update(img.subarray(0, padEnd)).digest(), padEnd);
  return img;
}

test('Picco app-only flash always targets ota_0 at 0xE0000, never safeboot', () => {
  for (const ota of [new Uint8Array(0x2000).fill(0xff), otadataWithSeq(1), otadataWithSeq(2), null]) {
    assert.deepEqual(appOnlyTarget(PICCO, ota, PICCO_TARGET), PICCO[3]);
  }
});

test('Picco app-only flash refuses a device without an OTA slot', () => {
  assert.throws(() => appOnlyTarget([PICCO[0], PICCO[1], PICCO[2]], null, PICCO_TARGET), /no OTA app partition/);
});

test('Picco installer refuses a non-Picco partition table', () => {
  assert.throws(() => appOnlyTarget(DRYINK, otadataWithSeq(1), PICCO_TARGET), /only writes app-ota_0 at 0xe0000/);
});

test('app-only flash refuses an app slot that overlaps recovery', () => {
  const bad = PICCO.map((p) => (p.type === 'app-factory' ? { ...p, size: 0xd0000 } : p));
  assert.throws(() => appOnlyTarget(bad, null, PICCO_TARGET), /overlaps the recovery partition/);
});

test('OTA flash refuses the Picco layout, which has a single app slot', () => {
  assert.throws(() => otaLayout(PICCO), /two OTA app slots/);
});

test('OTA flash refuses partitions inside the bootloader region', () => {
  const bad = DRYINK.map((p) => (p.type === 'data-ota' ? { ...p, offset: 0x7000 } : p));
  assert.throws(() => otaLayout(bad), /outside the safe flash window/);
});

test('otadata parsing writes the slot that is not running', () => {
  assert.equal(parseOtadata(new Uint8Array(0x2000).fill(0xff)).inactiveApp, 1);
  const running0 = parseOtadata(otadataWithSeq(1));
  assert.equal(running0.activeApp, 0);
  assert.equal(running0.inactiveApp, 1);
  assert.equal(running0.newSeq, 2);
  assert.equal(running0.targetSector, 1);
  const running1 = parseOtadata(otadataWithSeq(2));
  assert.equal(running1.inactiveApp, 0);
  assert.equal(running1.newSeq, 3);
});

test('partition table round trip and garbage rejection', () => {
  assert.deepEqual(parsePartitionTable(partitionBinary(PICCO)), PICCO);
  const garbage = new Uint8Array(0x1000).fill(0x41);
  assert.throws(() => parsePartitionTable(garbage), /unreadable/);
});

test('firmware validation accepts an app image and rejects HTML and truncation', async () => {
  const img = appImage();
  await validateFirmwareImage(img);
  await assert.rejects(validateFirmwareImage(new TextEncoder().encode('<!doctype html><html><body>Not Found</body></html>')), /not an ESP32 app image/);
  await assert.rejects(validateFirmwareImage(img.subarray(0, img.length - 10)), /does not match file size|SHA-256/);
});

test('md5 matches node crypto', () => {
  const data = new Uint8Array(1000).map((_, i) => i * 7);
  assert.equal(Buffer.from(md5(data)).toString('hex'), createHash('md5').update(data).digest('hex'));
});

// A fake esptool loader that records writes, so the whole flash flow can run.
function fakeFlasher(partitions, otadata, { chip = 'ESP32-S3' } = {}) {
  const flash = new Map([[0x8000, partitionBinary(partitions)]]);
  const otaPart = partitions.find((p) => p.type === 'data-ota');
  if (otaPart) flash.set(otaPart.offset, new Uint8Array(otadata));
  const writes = [];
  const flasher = new DryInkFlasher({}, { expectedChip: chip, deviceName: 'test reader' });
  flasher.connect = async () => {
    flasher.espLoader = {
      writeFlash: async ({ fileArray }) => {
        for (const f of fileArray) {
          writes.push({ address: f.address, length: f.data.length });
          if (otaPart && f.address >= otaPart.offset && f.address < otaPart.offset + otaPart.size) {
            flash.get(otaPart.offset).set(f.data, f.address - otaPart.offset);
          }
        }
      },
    };
  };
  flasher.readFlash = async (addr, size) => flash.get(addr).slice(0, size);
  flasher.disconnect = async () => { flasher.espLoader = null; };
  return { flasher, writes };
}

test('Picco flow writes exactly one range: the app at 0xE0000', async () => {
  const img = appImage();
  const { flasher, writes } = fakeFlasher(PICCO, otadataWithSeq(1));
  const result = await flasher.flashAppOnly(img, { expectedTarget: PICCO_TARGET });
  assert.deepEqual(writes, [{ address: 0xe0000, length: img.length }]);
  assert.equal(result.offset, 0xe0000);
});

test('OTA flow writes the spare slot and one otadata sector, nothing else', async () => {
  const img = appImage();
  const { flasher, writes } = fakeFlasher(DRYINK, otadataWithSeq(1));
  const result = await flasher.flashOta(img, {});
  assert.deepEqual(writes, [
    { address: 0x650000, length: img.length },
    { address: 0xe000 + 0x1000, length: 0x1000 },
  ]);
  assert.equal(result.slot, 'app1');
});

test('layout check stops the OTA flow before any write', async () => {
  const { flasher, writes } = fakeFlasher(DRYINK, otadataWithSeq(1));
  await assert.rejects(flasher.flashOta(appImage(), { checkPartitions: () => { throw new Error('stock layout'); } }), /stock layout/);
  assert.equal(writes.length, 0);
});

test('firmware for the wrong chip is refused before connecting', async () => {
  const { flasher, writes } = fakeFlasher(DRYINK, otadataWithSeq(1), { chip: 'ESP32-C3' });
  await assert.rejects(flasher.flashOta(appImage(0x0009), {}), /built for an ESP32-S3/);
  assert.equal(writes.length, 0);
});

test('the write helper refuses anything below 0x9000', async () => {
  const { flasher } = fakeFlasher(DRYINK, otadataWithSeq(1));
  await flasher.connect();
  await assert.rejects(flasher.write(0x0, new Uint8Array(16), 'x'), /Refusing to write below/);
  await assert.rejects(flasher.write(0x8000, new Uint8Array(16), 'x'), /Refusing to write below/);
});
