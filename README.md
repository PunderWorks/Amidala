<p align="center">
  <img src="assets/amidala.png" alt="Amidala" width="320">
</p>

<p align="center">
  <a href="https://github.com/PunderWorks/Amidala/actions/workflows/ci.yml">
    <img src="https://github.com/PunderWorks/Amidala/actions/workflows/ci.yml/badge.svg" alt="CI">
  </a>
  <a href="https://github.com/PunderWorks/Amidala/releases/latest">
    <img src="https://img.shields.io/github/v/release/PunderWorks/Amidala" alt="Latest Release">
  </a>
</p>

**Amidala** is an ESP32-S3 firmware for controlling your droids. It runs on the [Amidala PCB](PCB/v1.x/) — a PCB designed to make wiring a full-featured droid build straightforward — on the ESP32-S3 N16R8 module (16 MB flash, 8 MB PSRAM). Amidala is designed to pair with [Snips Controllers](https://github.com/PunderWorks/SnipsControllers), coming soon, but can work with older Stealth controllers, bluetooth, or RC.

> **Building from source?** Amidala only supports the ESP32-S3 N16R8 module (16 MB flash, 8 MB Octal PSRAM); flash size and PSRAM mode are baked into the firmware image at build time. Build and upload with `pio run -t upload` (the `esp32s3-n16r8` environment, for the V1 board, is the default; use `pio run -e esp32s3-v2 -t upload` for V2 and `pio run -e esp32s3-v2lite -t upload` for V2 Lite). Just want to flash a droid rather than develop firmware? The **Firmware Installer** wizard below flashes a prebuilt image over USB — no toolchain needed.

> **[Amidala on PunderWorks →](https://punderworks.com/amidala/)** — project overview and feature tour on Jessica's PunderWorks.

> **[Live Web UI Demo →](https://punderworks.github.io/Amidala/demo/)** — explore the full Amidala web interface right in your browser with simulated hardware, no board required.

> **[Amidala Wizards →](https://punderworks.github.io/Amidala/)** — browser-based tools for setting up your droid. Includes a **Firmware Installer** for flashing prebuilt firmware over Web Serial, and a **Config Converter** for migrating Stealth RC / OG Amidala configs to the current format.

---

## Features

- **XBee wireless control** — secure, long-range, low-latency control via XBee 3 modules
- **Multiple Controller Support** — works with Snips Controllers (currently in prototype stage), classic stealth controllers, standard Bluetooth gamepads, and analog RC (PPM) input.
- **Wi-Fi configuration UI** — browser-based interface for fully configuring your droid without needing to pull the SD card.
- **WCB mesh networking** — join a [WCB](https://github.com/greghulette/WCBClient) ESP-NOW mesh to coordinate commands across multiple boards (e.g. a separate body controller) with no extra wiring.
- **Native HCR support** — full Human Cyborg Relations vocalizer integration, whether the HCR is wired straight to the board or owned by a WCB running its native HCR mode (Audio page → Serial Configuration).
- **Built in Monitor** — full featured onboard monitor to view traffic in real time, even across your WCB Mesh.
- **Advanced Dome Drive** — Built-in support for auto dome drive with a Pololu encoder motor and hall sensor, or any other basic PWM dome drive.
- **Flexible drive systems** — PWM, Sabertooth serial, or RoboteQ (PWM, serial, or hybrid)
- **Native built-in safety features** — Web based e-stop, dome obstruction motor disconnect, auto motor disable on controller disconnect.
- **Layers of controller button configurations** — with short-press, double-press, long-press, and alt-modifier layers
- **Effectively unlimited serial strings and gestures** — the only limits are your imagination!
- **Reassignable GPIO pin roles** — trade any of the board's digital output, analog input, PPM, or servo headers for another role right from the web UI (e.g. give up a digital output for a 5th servo channel), no reflashing needed
- **Reassignable dome/drive serial ports** — move the dome drive or drive system's serial link (RoboClaw, Sabertooth, RoboteQ serial) onto either of the board's two hardware UARTs from the web UI, for wiring that doesn't match the reference PCB or to free up a header for other hardware
- **And more** — I2C aux output, digital outputs, analog inputs, SD card config, servo outputs, and emergency stop handling

---

## Controller Support

Amidala is natively designed to work with [Snips Controllers](https://github.com/PunderWorks/SnipsControllers) or other XBee-based dual handheld pocket controllers. It can also be used with standard Bluetooth controllers and RC.

## Web Configuration UI

<p align="center">
  <img src="assets/amidala-web-ui.png" alt="Amidala" width="1000">
</p>

The Amidala web interface allows you total control over your droid's configuration. You can set up your controller configuration, which buttons trigger what, add commands, set defaults for audio, dome positioning, safety timeouts, emergency stop commands, configure Bluetooth, see digital pin statuses, use the monitor, configure your droid's gadgets, and even use the droid control page to trigger sequences, trigger emotes, and dome controls. See more in the wiki.

Try it yourself in the [Live Web UI Demo](https://punderworks.github.io/Amidala/demo/) — no hardware required.

## Availability and Pricing

Amidala boards are currently available to beta testers. Please let me know if you would prefer to have it pre-soldered or bare. Either way, it will come with the headers, slots, jumper, and power terminals. The ESP32-S3-N16R8 is standard and can be sourced from your favorite location. You will also need an XBee3 module if you intend to use Snips or Stealth controllers with your build. See the Wiki page for details on the recommended options. Price is $30 per board plus shipping, which includes a small donation to charity. Note: This does __not__ include controllers. However, once Snips Controllers are past the prototype phase, we will offer them together with Amidala.

Please reach out if you are interested in helping beta test.

## Get Started

> **[Documentation Wiki →](https://github.com/PunderWorks/Amidala/wiki)**

The wiki covers everything from first flash through full configuration. Every setting can be changed in the web UI.

---

## The Amidala PCB

The Amidala PCB puts all the connectors a typical R2 build needs onto a single board. The current boards, V2 and V2 Lite, have the ESP32-S3 built in. V1 is the earlier board, which carries a separate ESP32-S3 dev board.

### V2

<p align="center">
  <img src="assets/PCB-v2-front.JPG" alt="Amidala V2 board, front, fully soldered with an XBee fitted" width="420">
  <img src="assets/PCB-v2-back.JPG" alt="Amidala V2 board, back" width="420">
</p>

- Built-in ESP32-S3 (N16R8), with USB-C
- 5 V power input on lever terminals
- XBee socket
- Micro SD card reader
- 4 servo headers, each with a locking JST-XH connector and a standard 3-pin header
- Dome Hall sensor input
- 3 serial ports
- CAN bus, with two connectors for daisy-chaining
- Built-in audio player with a line out jack
- 3 general-purpose pins, including PPM input for RC receivers
- I2C and SPI headers

> **[V2 details, Stackup circuit design, and BOM →](PCB/v2.x/)**

### V2 Lite

<p align="center">
  <img src="assets/PCB-v2-lite-front.JPG" alt="Amidala V2 Lite board, front, fully soldered with an XBee fitted" width="420">
  <img src="assets/PCB-v2-lite-back.JPG" alt="Amidala V2 Lite board, back" width="420">
</p>

A smaller, cheaper V2 (87 × 80 mm instead of 99.8 × 80 mm). It leaves out the built-in audio, the general-purpose pins, and the I2C and SPI headers. For sound, connect an HCR Vocalizer.

> **[V2 Lite details, Stackup circuit design, and BOM →](PCB/v2.x-lite/)**

### V1

<p align="center">
  <img src="assets/PCB-front.jpg" alt="Amidala V1 PCB front" width="420">
  <img src="assets/PCB-back.jpg" alt="Amidala V1 PCB back" width="420">
</p>

V1 is a carrier for an ESP32-S3 dev board:

- 4 servo headers (LEDC PWM)
- 4 digital output pins
- 2 analog inputs
- 3 serial headers (UART0 primary out, plus UART1 and UART2 for the dome drive and drive system's serial link — reassignable between the two, see below)
- Auxiliary I2C header
- Native XBee slot (SPI, no adapter needed)
- Micro SD card reader
- Additional SPI breakout
- PPM input for RC receivers

> The servo, digital output, analog input, and PPM header counts above are just the defaults — each of those 11 pins can be independently reassigned to a different role from the web UI's Pins page (e.g. trade a digital output for a 5th servo channel, up to the ESP32-S3's 8-channel PWM ceiling). A reboot applies the change; no reflashing or rewiring of the PCB itself is needed.
>
> Likewise, UART1 and UART2 default to the dome drive and drive system's serial link respectively (matching the reference wiring), but either can be reassigned to the other from the web UI's Serial Ports page — e.g. if your build's wiring swaps which header the RoboClaw is actually connected to. UART0 always carries the primary serial-out / WCB mesh path and isn't reassignable.

> **[V1 details, Stackup circuit design, and BOM →](PCB/v1.x/)**

---

## License

This project is released under the [GNU General Public License v2](LICENSE). You are free to use, modify, and distribute it — including your own modifications — as long as you share the source code of any distributed derivatives under the same license.

---

## Contributing

Bug reports and feature requests are welcome — please use the [issue tracker](https://github.com/PunderWorks/Amidala/issues).

If you'd like to contribute code, see [CONTRIBUTING.md](CONTRIBUTING.md).
