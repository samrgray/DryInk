---
title: Installation
nav_order: 2
---

# Installation

## Supported Devices

- Xteink X3 and X4
- Xteink X4 Classic and X4 Pro
- Seeed Studio Sticky

Don't have a device yet? Get one directly from [Xteink](https://go.sjv.io/X4RGBb) or [Seeed Studio](https://www.seeedstudio.com/reTerminal-Sticky-p-6861.html?sensecap_affiliate=1Nxo3Gw&referring_service=link).

Note: Your purchases using the above affiliate links help support ongoing development of DryInk.

## Languages and hyphenation

You can add menu languages and hyphenation packs without erasing your reader.
Some devices keep installed packs on the SD card, so keep that card in the
reader. See [Languages](./languages.md) for setup and recovery.

## Web Installation via USB

#### For updates and new installs.

Flashing means writing the DryInk firmware (the reader's software) onto the device. The DryInk flasher does this from your browser over a USB cable. Use a browser that supports it, such as Chrome or Edge on a computer.

1. Connect your reader to your computer with a USB-C data cable.
2. Open [the DryInk flasher](https://samrgray.github.io/DryInk/) and choose your reader.
3. Leave **Latest build** selected. It is built automatically from the newest DryInk code on `main`.
4. Click **Connect and install**, pick your reader from the browser's list, and follow the steps on the page.

Keep the reader connected until the page says it is finished. The flasher never erases the reader or rewrites its bootloader, and your books and settings stay in place:

- On Xteink, Sticky, and EEGO readers it writes DryInk into the spare update slot, so an interrupted install still starts the previous firmware.
- On the BOOX Picco it writes only the app partition and leaves the factory recovery partition alone.

The Seeed Sticky and EEGO Reader A4 must already run DryInk or CrossInk; the flasher checks this before writing. For a first install on those readers, use [Inky](https://inky.crossink.dev/#flash-tools) or PlatformIO.

## USB Drive

On the X4 Classic and X4 Pro, you can plug the reader into your computer and use its SD card like a USB stick. This is handy for copying books and fonts.

1. On the reader, go to **Home > File Transfer > USB Drive**.
2. Connect the reader to your computer with a USB-C cable.
3. When you are done, eject the drive on your computer first, then unplug the cable.

The reader returns to the Home screen once the drive is ejected or the cable is removed.

## SD Card Firmware Update

#### For installing newer versions of DryInk. Can be used by USB locked devices.

1. Open [the DryInk flasher](https://samrgray.github.io/DryInk/), choose your reader, and click **Download this .bin**.
2. Copy the downloaded `firmware-*.bin` file to your SD card. It can go in any folder.
3. On the reader, go to **Settings > System > SD Card Firmware Update**, choose the `.bin` file, and confirm the update.
4. Do not turn the reader off until the update finishes.

If your reader already runs DryInk, **Settings > System > Check for Updates** can also check for the latest version and install it over Wi-Fi.

## USB Locked Devices

Some devices ship with USB data transfer turned off, so a computer cannot flash them. If that is yours:

1. Open [https://inky.crossink.dev/#flash-tools](https://inky.crossink.dev/#flash-tools) and tick **I have a locked device** at the top.
2. The latest version is selected for you. To go back to an earlier build, pick it from the dropdown.
3. Choose the firmware option you want to download.
4. Click **Download update.bin** and follow the instructions on the page.
