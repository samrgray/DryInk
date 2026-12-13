/**
 * DryInk web flasher: ESP32 flashing over Web Serial.
 *
 * Adapted from the CrossPoint flasher (crosspoint-reader/crosspoint-tools,
 * src/lib/flasher.js @ f2469e8, MIT License, Copyright (c) 2025 SoFriendly).
 * See ../THIRD_PARTY_NOTICES.md.
 *
 * Two write paths, and nothing else:
 *
 *   flashOta()     Writes the app into the OTA slot that is NOT running, then
 *                  points otadata at it. Never touches the bootloader,
 *                  partition table, NVS, or the running slot, so an
 *                  interrupted flash still boots the old firmware.
 *
 *   flashAppOnly() Writes the app into the one app partition the bootloader
 *                  boots, and nothing else: no otadata, no bootloader, no
 *                  partition table. Used on the BOOX Picco, whose vendor
 *                  bootloader and `safeboot` recovery partition must survive.
 *
 * There is deliberately no erase, full-image, bootloader, or partition-table
 * write in this module.
 */

let ESPLoader, Transport;

export async function loadEsptool() {
  if (ESPLoader) return;
  const mod = await import('./esptool.bundle.js');
  ESPLoader = mod.ESPLoader;
  Transport = mod.Transport;
}

// --- CRC32 / bytes ---

const CRC32_TABLE = new Uint32Array(256);
for (let i = 0; i < 256; i++) {
  let crc = i;
  for (let j = 0; j < 8; j++) crc = crc & 1 ? 0xedb88320 ^ (crc >>> 1) : crc >>> 1;
  CRC32_TABLE[i] = crc >>> 0;
}

function crc32(data, previous = 0) {
  let crc = previous === 0 ? 0 : (previous ^ 0xffffffff) >>> 0;
  for (let i = 0; i < data.length; i++) crc = CRC32_TABLE[(crc ^ data[i]) & 0xff] ^ (crc >>> 8);
  return (crc ^ 0xffffffff) >>> 0;
}

function u32le(val) {
  return new Uint8Array([val & 0xff, (val >>> 8) & 0xff, (val >>> 16) & 0xff, (val >>> 24) & 0xff]);
}

function readU32le(bytes) {
  return ((bytes[0] || 0) | ((bytes[1] || 0) << 8) | ((bytes[2] || 0) << 16) | ((bytes[3] || 0) << 24)) >>> 0;
}

function bytesEqual(a, b) {
  if (a.length !== b.length) return false;
  for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false;
  return true;
}

// ESP-IDF stores crc32_le(UINT32_MAX, ota_seq, 4) in each otadata entry.
function otaSeqCrc(sequence) {
  return u32le(crc32(u32le(sequence), 0xffffffff));
}

// --- MD5 (WebCrypto has none; the flasher stub reports MD5 digests) ---

const MD5_K = new Uint32Array(64);
for (let i = 0; i < 64; i++) MD5_K[i] = Math.floor(Math.abs(Math.sin(i + 1)) * 2 ** 32);
const MD5_S = [
  7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
];

export function md5(input) {
  const bitLen = input.length * 8;
  const paddedLen = (Math.floor((input.length + 8) / 64) + 1) * 64;
  const msg = new Uint8Array(paddedLen);
  msg.set(input);
  msg[input.length] = 0x80;
  msg.set(u32le(bitLen >>> 0), paddedLen - 8);
  msg.set(u32le(Math.floor(bitLen / 2 ** 32)), paddedLen - 4);
  let a0 = 0x67452301, b0 = 0xefcdab89, c0 = 0x98badcfe, d0 = 0x10325476;
  const M = new Uint32Array(16);
  for (let chunk = 0; chunk < paddedLen; chunk += 64) {
    for (let i = 0; i < 16; i++) M[i] = readU32le(msg.subarray(chunk + i * 4, chunk + i * 4 + 4));
    let A = a0, B = b0, C = c0, D = d0;
    for (let i = 0; i < 64; i++) {
      let F, g;
      if (i < 16) { F = (B & C) | (~B & D); g = i; }
      else if (i < 32) { F = (D & B) | (~D & C); g = (5 * i + 1) % 16; }
      else if (i < 48) { F = B ^ C ^ D; g = (3 * i + 5) % 16; }
      else { F = C ^ (B | ~D); g = (7 * i) % 16; }
      F = (F + A + MD5_K[i] + M[g]) >>> 0;
      A = D; D = C; C = B;
      B = (B + ((F << MD5_S[i]) | (F >>> (32 - MD5_S[i])))) >>> 0;
    }
    a0 = (a0 + A) >>> 0; b0 = (b0 + B) >>> 0; c0 = (c0 + C) >>> 0; d0 = (d0 + D) >>> 0;
  }
  const out = new Uint8Array(16);
  out.set(u32le(a0), 0); out.set(u32le(b0), 4); out.set(u32le(c0), 8); out.set(u32le(d0), 12);
  return out;
}

function hex(bytes) {
  return Array.from(bytes, (b) => b.toString(16).padStart(2, '0')).join('');
}

// --- Firmware image validation ---

const ESP_IMAGE_MAGIC = 0xe9;
const IMG_HEADER_SIZE = 24;
const IMG_SEG_HEADER_SIZE = 8;
const IMG_SHA_TRAILER = 32;
const IMG_CHECKSUM_SEED = 0xef;

// esp_chip_id_t in the image extended header (bytes 12-13, LE).
const ESP_IMAGE_CHIP_IDS = { 'ESP32': 0x0000, 'ESP32-S2': 0x0002, 'ESP32-C3': 0x0005, 'ESP32-S3': 0x0009 };

export function imageChipName(data) {
  if (data.length < 14) return null;
  const id = data[12] | (data[13] << 8);
  const entry = Object.entries(ESP_IMAGE_CHIP_IDS).find(([, chipId]) => chipId === id);
  return entry ? entry[0] : null;
}

// Walks the ESP app image (header, segments, XOR checksum, SHA-256 trailer).
// Rejects HTML error pages, truncated downloads, and non-app files before
// anything is written. Bounds use subtraction so a hostile length can't wrap.
export async function validateFirmwareImage(data) {
  const totalSize = data.length;
  if (totalSize < IMG_HEADER_SIZE) throw new Error('Firmware too small: header is truncated.');
  if (data[0] !== ESP_IMAGE_MAGIC) {
    throw new Error('Invalid firmware: this is not an ESP32 app image (magic byte 0xE9 missing).');
  }
  const segCount = data[1];
  const hashAppended = (data[23] & 0x01) !== 0;
  let xorAccum = IMG_CHECKSUM_SEED;
  let pos = IMG_HEADER_SIZE;
  for (let i = 0; i < segCount; i++) {
    if (totalSize - pos < IMG_SEG_HEADER_SIZE) throw new Error('Invalid firmware: segment header runs past end of file.');
    const dataLen = readU32le(data.subarray(pos + 4, pos + 8));
    pos += IMG_SEG_HEADER_SIZE;
    if (dataLen > totalSize - pos) throw new Error('Invalid firmware: segment data runs past end of file.');
    const end = pos + dataLen;
    for (let j = pos; j < end; j++) xorAccum ^= data[j];
    pos = end;
  }
  const padEnd = (pos + 16) & ~15;
  const expectedTotal = padEnd + (hashAppended ? IMG_SHA_TRAILER : 0);
  if (expectedTotal !== totalSize) {
    throw new Error(`Invalid firmware: declared size ${expectedTotal} does not match file size ${totalSize}.`);
  }
  if ((xorAccum & 0xff) !== data[padEnd - 1]) throw new Error('Invalid firmware: segment checksum mismatch.');
  if (hashAppended) {
    const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', data.subarray(0, totalSize - IMG_SHA_TRAILER)));
    if (!bytesEqual(digest, data.subarray(totalSize - IMG_SHA_TRAILER))) {
      throw new Error('Invalid firmware: SHA-256 trailer mismatch. The file is corrupt or truncated.');
    }
  }
}

// --- Partition table ---

const PARTITION_TYPES = {
  0x00: { 0x00: 'app-factory', 0x10: 'app-ota_0', 0x11: 'app-ota_1' },
  0x01: { 0x00: 'data-ota', 0x01: 'data-phy', 0x02: 'data-nvs', 0x03: 'data-coredump', 0x82: 'data-spiffs' },
};

export function parsePartitionTable(data) {
  const partitions = [];
  for (let offset = 0; offset + 32 <= data.length; offset += 32) {
    const chunk = data.subarray(offset, offset + 32);
    if (chunk.every((b) => b === 0xff)) break;
    if (chunk[0] === 0xeb && chunk[1] === 0xeb) continue; // MD5 row
    if (chunk[0] !== 0xaa || chunk[1] !== 0x50) {
      throw new Error('The partition table on the device is unreadable. Nothing was written.');
    }
    partitions.push({
      type: PARTITION_TYPES[chunk[2]]?.[chunk[3]] || 'unknown',
      offset: readU32le(chunk.subarray(4, 8)),
      size: readU32le(chunk.subarray(8, 12)),
    });
  }
  return partitions;
}

export function samePartitionLayout(actual, expected) {
  return actual.length === expected.length &&
    expected.every((p, i) => actual[i].type === p.type && actual[i].offset === p.offset && actual[i].size === p.size);
}

const FLASH_END = 0x1000000;
// 0x0..0x8000 is the 2nd-stage bootloader and 0x8000..0x9000 the partition
// table. No write may start below this.
const SAFE_WRITE_FLOOR = 0x9000;

function assertSafeRange(p) {
  const end = (p.offset + p.size) >>> 0;
  if (p.offset < SAFE_WRITE_FLOOR || end < p.offset || end > FLASH_END) {
    throw new Error(`Partition ${p.type} (0x${p.offset.toString(16)}..0x${end.toString(16)}) is outside the safe flash window. Nothing was written.`);
  }
}

// --- otadata ---

const OTA_SECTOR_BYTES = 0x1000;
const OTADATA_BYTES = 2 * OTA_SECTOR_BYTES;
const OTA_STATE_NEW = 0;
const INVALID_OTA_STATES = new Set([3, 4]); // INVALID, ABORTED

function parseOtaEntry(data, offset) {
  const sequence = readU32le(data.subarray(offset, offset + 4));
  const state = readU32le(data.subarray(offset + 0x18, offset + 0x1c));
  const crcValid = bytesEqual(data.subarray(offset + 0x1c, offset + 0x20), otaSeqCrc(sequence));
  return { sequence, state, crcValid };
}

// IDF: active slot = (seq - 1) % 2, taken from the highest valid entry. The
// new entry goes into the other otadata sector so the old one survives a
// power cut mid-write.
export function parseOtadata(data) {
  const slot0 = parseOtaEntry(data, 0);
  const slot1 = parseOtaEntry(data, OTA_SECTOR_BYTES);
  const eligible = [[0, slot0], [1, slot1]]
    .filter(([, s]) => s.sequence !== 0xffffffff && s.crcValid && !INVALID_OTA_STATES.has(s.state))
    .map(([sector, s]) => ({ sector, seq: s.sequence }))
    .sort((a, b) => b.seq - a.seq);
  const activeSector = eligible.length ? eligible[0].sector : -1;
  const activeSeq = eligible.length ? eligible[0].seq : 0;
  const activeApp = eligible.length ? (activeSeq - 1) % 2 : 0;
  const inactiveApp = 1 - activeApp;
  let newSeq = activeSeq + 1;
  while ((newSeq - 1) % 2 !== inactiveApp) newSeq++;
  return { slot0, slot1, activeApp, inactiveApp, activeSeq, newSeq, targetSector: activeSector < 0 ? 0 : 1 - activeSector };
}

// State NEW keeps the bootloader's rollback safety net on rollback-enabled
// bootloaders: if the new app can't boot, the device falls back to the old one.
export function buildOtadataSector(existingSector, newSeq) {
  const out = new Uint8Array(existingSector);
  out.set(u32le(newSeq), 0);
  out.set(u32le(OTA_STATE_NEW), 0x18);
  out.set(otaSeqCrc(newSeq), 0x1c);
  return out;
}

// Finds the otadata partition and both OTA slots, all inside the safe window.
export function otaLayout(partitions) {
  const otadata = partitions.find((p) => p.type === 'data-ota');
  const app0 = partitions.find((p) => p.type === 'app-ota_0');
  const app1 = partitions.find((p) => p.type === 'app-ota_1');
  if (!otadata) throw new Error('The device has no otadata partition. Nothing was written.');
  if (!app0 || !app1) throw new Error('The device does not have two OTA app slots. Nothing was written.');
  if (otadata.size < OTADATA_BYTES) throw new Error('The device otadata partition is too small. Nothing was written.');
  [otadata, app0, app1].forEach(assertSafeRange);
  return { otadataOffset: otadata.offset, appSlots: [app0, app1] };
}

// App-only target for devices with a protected boot region (Picco). Only an
// OTA slot can be chosen: a factory partition is vendor recovery and is never
// a target. `expected` pins the exact offset and type the device definition
// allows, so a surprising partition table stops the flash instead of being
// trusted.
export function appOnlyTarget(partitions, otadataRaw, expected) {
  const otaSlots = ['app-ota_0', 'app-ota_1'].map((t) => partitions.find((p) => p.type === t)).filter(Boolean);
  if (!otaSlots.length) throw new Error('The device has no OTA app partition. Nothing was written.');
  const seq = otadataRaw ? parseOtadata(otadataRaw).activeSeq : 0;
  const target = otaSlots[seq ? (seq - 1) % otaSlots.length : 0];
  assertSafeRange(target);
  if (expected && (target.type !== expected.type || target.offset !== expected.offset)) {
    throw new Error(
      `The device would boot ${target.type} at 0x${target.offset.toString(16)}, but this installer only writes ` +
      `${expected.type} at 0x${expected.offset.toString(16)}. Nothing was written.`
    );
  }
  // Protected partitions (factory/safeboot) must lie entirely outside the write.
  for (const p of partitions) {
    if (p === target || p.type !== 'app-factory') continue;
    const overlaps = p.offset < target.offset + target.size && target.offset < p.offset + p.size;
    if (overlaps) throw new Error('The app partition overlaps the recovery partition. Nothing was written.');
  }
  return target;
}

// --- Flasher ---

const READ_FLASH_BLOCK = 256;
const READ_FLASH_PACKET_TIMEOUT_MS = 3000;

export class DryInkFlasher {
  // expectedChip: esptool CHIP_NAME the device must report ('ESP32-C3' or
  // 'ESP32-S3'). connect() aborts on a mismatch before anything is written.
  constructor(port, { expectedChip, deviceName }) {
    this.port = port;
    this.expectedChip = expectedChip;
    this.deviceName = deviceName;
    this.espLoader = null;
  }

  // Call synchronously from a click handler, before any await.
  static async requestPort(showAll = false) {
    if (!navigator.serial) throw new Error('This browser has no Web Serial. Use Chrome or Edge on a computer.');
    // Espressif (any product ID: USB-Serial-JTAG, ROM download mode, TinyUSB)
    // and Seeed (stock Sticky firmware).
    const filters = [{ usbVendorId: 0x303a }, { usbVendorId: 0x2886 }];
    return navigator.serial.requestPort(showAll ? {} : { filters });
  }

  async connect(log) {
    await loadEsptool();
    const transport = new Transport(this.port, false);
    // A 64 KB receive buffer keeps macOS from dropping stub READ_FLASH data.
    this.espLoader = new ESPLoader({
      transport, baudrate: 115200, romBaudrate: 115200, enableTracing: false,
      serialOptions: { bufferSize: 65536 },
      terminal: log ? { clean() {}, writeLine: (l) => log(l), write: () => {} } : undefined,
    });
    await this.espLoader.main();
    const chipName = this.espLoader.chip?.CHIP_NAME;
    if (chipName !== this.expectedChip) {
      try { await this.disconnect(true); } catch {}
      throw new Error(
        `The connected device is an ${chipName || 'unknown chip'}, but the ${this.deviceName} uses an ${this.expectedChip}. ` +
        'Check the device you picked. Nothing was written.'
      );
    }
    await this.disableS3UsbWatchdogs();
  }

  // esptool.py's ESP32S3ROM.disable_watchdogs(): over USB-Serial-JTAG nothing
  // feeds the RTC/super watchdogs in download mode, so the chip can reset
  // mid-flash if the previous firmware left them armed.
  async disableS3UsbWatchdogs() {
    const lo = this.espLoader;
    if (lo.chip?.CHIP_NAME !== 'ESP32-S3') return;
    if (((await lo.readReg(0x3fcef14c)) & 0xff) !== 4) return; // not USB-Serial-JTAG
    const RTC = 0x60008000;
    await lo.writeReg(RTC + 0xb0, 0x50d83aa1);
    await lo.writeReg(RTC + 0x98, 0);
    await lo.writeReg(RTC + 0xb0, 0);
    await lo.writeReg(RTC + 0xb8, 0x8f1d312a);
    await lo.writeReg(RTC + 0xb4, ((await lo.readReg(RTC + 0xb4)) | 0x80000000) >>> 0);
    await lo.writeReg(RTC + 0xb8, 0);
  }

  // Small packets, one in flight: 4 KB packets drop bytes over USB-Serial-JTAG
  // in Chrome. The stub's trailing MD5 catches corruption.
  async readFlash(addr, size) {
    const lo = this.espLoader;
    const words = (...v) => v.reduce((pkt, x) => lo._appendArray(pkt, lo._intToByteArray(x)), new Uint8Array(0));
    await lo.checkCommand('read flash', lo.ESP_READ_FLASH, words(addr, size, READ_FLASH_BLOCK, 1));
    const data = new Uint8Array(size);
    let received = 0;
    while (received < size) {
      const packet = await lo.transport.read(READ_FLASH_PACKET_TIMEOUT_MS);
      if (!packet.length) continue;
      if (received + packet.length > size) throw new Error(`Flash read at 0x${addr.toString(16)} returned too much data.`);
      data.set(packet, received);
      received += packet.length;
      await lo.transport.write(lo._intToByteArray(received));
    }
    const digest = await lo.transport.read(READ_FLASH_PACKET_TIMEOUT_MS);
    if (lo.toHex(digest) !== hex(md5(data))) throw new Error(`MD5 mismatch reading flash at 0x${addr.toString(16)}.`);
    return data;
  }

  async readPartitions() {
    return parsePartitionTable(await this.readFlash(0x8000, 0x1000));
  }

  async write(address, data, label, onProgress) {
    if (address < SAFE_WRITE_FLOOR) throw new Error(`Refusing to write below 0x${SAFE_WRITE_FLOOR.toString(16)}.`);
    await this.espLoader.writeFlash({
      fileArray: [{ data, address }],
      flashSize: 'keep', flashMode: 'keep', flashFreq: 'keep',
      eraseAll: false, compress: true,
      reportProgress: (_, written, total) => onProgress?.(label, written, total),
    });
  }

  async disconnect(skipReset = false) {
    if (!this.espLoader) return;
    const t = this.espLoader.transport;
    try { await t.setDTR(false); } catch {}
    if (skipReset) {
      await this.espLoader.after('no_reset_stub');
    } else {
      await t.setRTS(true);
      await sleep(100);
      await this.espLoader.after('hard_reset');
    }
    try { await t.setDTR(false); await t.setRTS(false); await sleep(100); } catch {}
    await t.disconnect();
    this.espLoader = null;
  }

  // checkPartitions(partitions) may throw to stop before any write.
  async flashOta(firmware, { onStep, onProgress, log, checkPartitions, skipReset = true }) {
    await validateFirmwareImage(firmware);
    assertImageChip(firmware, this.expectedChip, this.deviceName);

    onStep?.('connect');
    await this.connect(log);

    onStep?.('inspect');
    const partitions = await this.readPartitions();
    checkPartitions?.(partitions);
    const layout = otaLayout(partitions);
    const otaRaw = await this.readFlash(layout.otadataOffset, OTADATA_BYTES);
    const ota = parseOtadata(otaRaw);
    const dest = layout.appSlots[ota.inactiveApp];
    if (firmware.length > dest.size) {
      throw new Error(`Firmware is ${firmware.length} bytes, too large for app${ota.inactiveApp} (${dest.size} bytes). Nothing was written.`);
    }
    log?.(`Running app${ota.activeApp}; writing app${ota.inactiveApp} at 0x${dest.offset.toString(16)}.`);

    onStep?.('write');
    await this.write(dest.offset, firmware, 'Writing firmware', onProgress);

    onStep?.('boot');
    const sectorStart = ota.targetSector * OTA_SECTOR_BYTES;
    const sector = buildOtadataSector(otaRaw.subarray(sectorStart, sectorStart + OTA_SECTOR_BYTES), ota.newSeq);
    await this.write(layout.otadataOffset + sectorStart, sector, 'Switching boot slot', onProgress);
    const verify = parseOtadata(await this.readFlash(layout.otadataOffset, OTADATA_BYTES));
    if (verify.activeSeq !== ota.newSeq || verify.activeApp !== ota.inactiveApp) {
      throw new Error(`The boot slot did not switch to app${ota.inactiveApp}. The previous firmware will still boot.`);
    }

    onStep?.('finish');
    await this.disconnect(skipReset);
    return { slot: `app${ota.inactiveApp}`, offset: dest.offset };
  }

  async flashAppOnly(firmware, { onStep, onProgress, log, expectedTarget }) {
    await validateFirmwareImage(firmware);
    assertImageChip(firmware, this.expectedChip, this.deviceName);

    onStep?.('connect');
    await this.connect(log);

    onStep?.('inspect');
    const partitions = await this.readPartitions();
    const otadata = partitions.find((p) => p.type === 'data-ota');
    const otadataRaw = otadata && otadata.size >= OTADATA_BYTES ? await this.readFlash(otadata.offset, OTADATA_BYTES) : null;
    const target = appOnlyTarget(partitions, otadataRaw, expectedTarget);
    if (firmware.length > target.size) {
      throw new Error(`Firmware is ${firmware.length} bytes, too large for the app partition (${target.size} bytes). Nothing was written.`);
    }
    log?.(`Writing ${target.type} at 0x${target.offset.toString(16)} only. Bootloader, otadata and recovery are left alone.`);

    onStep?.('write');
    await this.write(target.offset, firmware, 'Writing firmware', onProgress);

    onStep?.('finish');
    await this.disconnect(false);
    return { slot: target.type, offset: target.offset };
  }
}

export function assertImageChip(firmware, expectedChip, deviceName) {
  const chip = imageChipName(firmware);
  if (chip && chip !== expectedChip) {
    throw new Error(`This firmware is built for an ${chip}, but the ${deviceName} uses an ${expectedChip}. Nothing was written.`);
  }
}

function sleep(ms) {
  return new Promise((r) => setTimeout(r, ms));
}
