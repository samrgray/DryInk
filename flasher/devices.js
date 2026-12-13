// Readers the DryInk flasher supports. The firmware file, partition layouts,
// and Picco's app offset come from build.json, which CI generates from
// platformio.ini and the partition CSVs (scripts/build_flasher_manifest.py).
//
// mode 'ota':      write the inactive OTA slot, then switch otadata to it.
// mode 'app-only': write only the app partition the bootloader boots (Picco).
export const DEVICES = [
  {
    id: 'x3-x4',
    name: 'Xteink X3 / X4',
    chip: 'ESP32-C3',
    mode: 'ota',
    before: ['Turn the reader on and connect it with a USB-C data cable.'],
    after: 'Unplug the cable, then press the power button to start DryInk.',
  },
  {
    id: 'x4-pro',
    name: 'Xteink X4 Pro',
    chip: 'ESP32-S3',
    mode: 'ota',
    before: ['Turn the reader on and connect it with a USB-C data cable.'],
    after: 'Unplug and reconnect the cable, then press and hold the power button to start DryInk.',
  },
  {
    id: 'x4-classic',
    name: 'Xteink X4 Classic',
    chip: 'ESP32-S3',
    mode: 'ota',
    before: ['Turn the reader on and connect it with a USB-C data cable.'],
    after: 'Unplug and reconnect the cable, then press and hold the power button to start DryInk.',
  },
  {
    id: 'picco',
    name: 'BOOX Picco',
    chip: 'ESP32-S3',
    mode: 'app-only',
    before: [
      'Connect the Picco with a USB-C data cable.',
      'If it already runs DryInk or CrossInk, that is all. From stock firmware, or if the reader does not appear, hold Power and Up together for more than 10 seconds to enter flash mode.',
    ],
    after: 'The Picco restarts by itself. If the screen stays unchanged, press Power.',
    safety:
      'Only the app partition is written. The Picco’s bootloader, boot settings, and safeboot recovery partition are never touched, so the stock recovery stays available.',
  },
  {
    id: 'sticky',
    name: 'Seeed reTerminal Sticky',
    chip: 'ESP32-S3',
    mode: 'ota',
    requiresDryInkLayout: true,
    before: ['Turn the Sticky on and connect it with a USB-C data cable.'],
    after: 'Press and hold the power button (top right) until the reader starts.',
    safety:
      'Updates only. The Sticky must already run DryInk or CrossInk, because its stock bootloader can’t start firmware from an update slot. The flasher checks this and stops before writing if it doesn’t match.',
  },
  {
    id: 'eego_a4',
    name: 'EEGO Reader A4',
    chip: 'ESP32-S3',
    mode: 'ota',
    requiresDryInkLayout: true,
    before: ['Turn the reader on and connect it with a USB-C data cable.'],
    after: 'Press the power button to start DryInk.',
    safety:
      'Updates only. The reader must already run DryInk or CrossInk. The flasher checks this and stops before writing if it doesn’t match.',
  },
];
