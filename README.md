<picture>
    <source media="(prefers-color-scheme: dark)" srcset="/.github/assets/dark_theme_banner.png">
    <source media="(prefers-color-scheme: light)" srcset="/.github/assets/light_theme_banner.png">
    <img
        alt="Banner with the '▶ BUSY Bar' logo and the text 'Official firmware: Source code, tools & documentation' on the left, and a BUSY Bar device showing 'Hello World' on the right."
        src="/.github/assets/light_theme_banner.png">
</picture>

# BUSY Bar Firmware

This repository contains the BUSY Bar firmware. For application development, [see here](applications_js).

## Sidecar

This branch, `sidecar`, is the stock firmware plus local smart home control and a few device settings. It replaces only the main (STM32U5) firmware: the wireless chip (Si917) keeps the stock firmware it shipped with, so Wi-Fi, BLE and Matter work as they do on a stock bar.

### What it adds

**Room screen.** With a Lutron processor or Hue bridge paired, the switch position between Busy and Off opens a room screen instead of the custom Busy mode.

- The front display shows a symbol for each thing in the room: the shades as tall windows on the left, then lights (bed, closet, door, bath, lamp). Each light's symbol is drawn in its colour and brightness; each shade shows where its blind is, with a white line where it is being sent.
- Turn the knob to choose a symbol, press to set it, turn to change it. On a colour light, press again to set its colour (whites from warm to cool, or the full spectrum), and again to go back to its level. Clockwise lowers a shade; counter-clockwise raises it.
- Lutron status arrives by subscription and Hue changes by the bridge's event stream, so the screen follows changes made elsewhere. While the knob turns, levels and colours are sent at most every 300 ms.
- The front display fades out after a while without input: by default after 30 s in a dark room.
- `scripts/room_preview` renders the screens to PNG on a computer, without flashing.

**Room devices.** What each symbol controls is kept in `apps_data/room/room.json` on the SD card, and can be edited in three places:

- On the bar: Settings > Smart home > Room devices. Choose a symbol to see its devices with where each one is, add Lutron and Hue devices by browsing the processor's areas or the bridge's rooms, or remove one. The last row shows the address of the web editor.
- In the bar's settings web page (`http://<bar address>/`, signed in as usual): Settings > Smart home > Room devices. Each symbol with its devices, a searchable picker of everything the processor and bridge offer, grouped by room, and the room screen's white light steps, idle time and front display. Changes save as you make them.
- In a standalone page: `http://<bar address>/room/`, which asks for an API key when the web API is not open. Every symbol and its devices on one page, with a searchable list of everything the processor and bridge offer, grouped by room. It also sets the white light steps, the idle time and when the front display fades. It uses `GET`/`PUT /api/room` and `/api/room/catalog`, under the web API's usual access rules.

The room screen reads the file when it opens.

**Pairing.** Settings > Smart home also pairs a WiiM player, a Lutron processor and a Philips Hue bridge on the local network, with no cloud account.

**Busy automations.** A service that follows the busy timer: on session start, work, rest and session end it can recall a Hue scene and start, resume or pause WiiM playback, and a Hue switch button can start, stop or pause the timer. It is configured through the local-only `/api/automations` endpoints.

**Device settings.**

- Settings > Brightness > Back screen off: turn the back display off after a period without input.
- Settings > System > Charging: a charge limit, and charging to 100% once. Also `GET`/`POST /api/power/charging`.

**Command line** (over the USB serial console):

- `hue`: pair with a bridge and control lights.
- `wiim`: presets, play/pause and volume.
- `lutron`: pair, and list or read zones, scenes, keypad buttons and any resource.
- `crash`: the last crash (thread, PC, LR and fault registers) kept in backup RAM; `crash clear` forgets it.

**Updates.** A Sidecar build is a custom build: it is not offered published updates and autoupdate skips it, so a stock update never replaces it unasked. Installing a bundle by hand still works.

### Building and installing Sidecar

The [Taskfile](Taskfile.yml) holds the Sidecar tasks; the dev container in `.devcontainer/` has everything they need.

```shell
task release
```

builds the update bundle for the main firmware only into `dist/sidecar/sidecar-<version>-f22-u5-for-si917-<hash>-update.tgz`. Install it from the bar's web page, under Firmware > Update from file. The stock wireless firmware only talks to a main firmware that presents its version, so the build claims the version read from the bar attached over USB (`STOCK_INTERCOM_VERSION`, by default `15e28273`, from 1.6.2-rc). Don't install a bundle that also contains wireless (Si917) firmware.

`task flash:usb` builds the same firmware and installs it on a bar attached over USB.

## Cloning

Ensure there is enough free disk space and clone the source code:

```shell
git clone --recursive https://github.com/busy-app/busybar-firmware.git
```

## VS Code integration

Run the following to generate the project configuration in the `.vscode` folder:

```shell
./fbt vscode_dist
```

Then open the workspace file (`.vscode/fbt.code-workspace`) in VS Code (File > Open Workspace from File...) and pick a build task from the `Ctrl+Shift+B` menu. See the [Build System documentation](documentation/Build%20System.dox.md) for additional options, such as selecting a language server.

## Building

To build the firmware, run:

```shell
./fbt
```

The build output is placed in the `dist/` folder. See the [Build System documentation](documentation/Build%20System.dox.md) for hardware target selection and other build options.

## Flashing

### Using USB

With the device connected via USB and its virtual ethernet interface initialised, the firmware can be flashed with:

```shell
./fbt flash_usb
```

The `INTERCOM_FORCE_VERSION` variable may be used to override the intercom (Si917) version check when it differs from the build — see the [Build System documentation](documentation/Build%20System.dox.md) for details.

### Using an in-circuit debugger (Main firmware only)

The SWD interface is not accessible on an assembled device — it has to be partially disassembled and the BSB debug board attached. Connect an ST-Link or a CMSIS-DAP compatible debugger to the SWD pins on the debug board and run:

```shell
./fbt flash
```

### Resource provisioning

Resource files are required for correct firmware operation. They are included by default when flashing with `./fbt flash_usb`, so this step is only needed when the firmware was flashed separately (e.g. via a debugger).

To build and upload the resources, run

```shell
./fbt resources_upload
```

while the device is connected via USB and its virtual ethernet interface is initialised.

## Project structure

- `applications`        - Applications and services used in firmware
- `applications_js`     - Default JavaScript applications
- `assets`              - Assets used by applications and services
- `documentation`       - Documentation generation system configs and input files
- `fbt_layers`          - Build system layers
- `lib`                 - Custom and third-party libraries, drivers and tools
- `site_scons`          - Build system configuration and modules
- `scripts`             - Supplementary scripts and various python libraries
- `targets`             - Firmware targets: platform specific code

Also, see `ReadMe.md` files inside those directories for further details.

## Documentation

The developer documentation is authored as Doxygen sources in the [documentation](documentation/) folder. Render and view it by running `./fbt doxy`.

### Documentation sources

The sources are `.dox.md` files, which are best read in the rendered Doxygen output. They can also be browsed directly:

- [Quick Start](documentation/Quick%20Start.dox.md)
- [Concepts](documentation/Concepts.dox.md)
- [Hardware](documentation/Hardware.dox.md)
- [Firmware](documentation/Firmware.dox.md)
- [Build System](documentation/Build%20System.dox.md)
- [Contributing](documentation/Contributing.dox.md)
