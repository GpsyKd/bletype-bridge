# BleType Bridge

A small open hardware/software bridge that turns an ESP32-S3 board into a **BLE-controlled USB keyboard injector**.

The project is intentionally simple:

- **macOS/Linux sender** connects to the board over **BLE GATT**
- the **ESP32-S3** receives text, buffers it, and replays it as a **USB HID keyboard**
- the target **Windows** machine sees a normal USB keyboard

This is **not** a Bluetooth HID keyboard. BLE is used only as a control channel.

## Architecture

```text
Mac / Linux sender  -- BLE GATT -->  ESP32-S3  -- USB HID -->  Windows
```

See [docs/architecture.md](docs/architecture.md) for the full explanation.

## Repository layout

```text
firmware/
  ble_usb_keyboard_bridge.ino
sender/
  send_ble_kbd_fast.py
  send_ble_kbd_human.py
  requirements.txt
docs/
  architecture.md
  protocol.md
  security.md
README.md
LICENSE
```

## Hardware used

An ESP32-S3 board with **two USB-C ports**:

- **left USB-C (`COM`)**: flashing / serial logs
- **right USB-C (`USB` / `OTG`)**: USB HID keyboard output

## How it works

- The board exposes a BLE service with:
  - one **RX** characteristic for incoming commands / data
  - one **TX** characteristic for notifications / acknowledgements
- The sender authenticates with `AUTH <password>`
- The sender configures typing speed with `PACE <char_ms> <enter_ms>`
- Modifier timing can be tuned with `HOLD <shift_setup_ms> <key_hold_ms>` (for RDP/VDI targets)
- Text is sent in chunks
- The board acknowledges each chunk with `RCV <n> FREE <m>`
- When the typing queue is fully drained, the board sends `DRAIN`

## BLE UUIDs

- Service: `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`
- RX: `6E400002-B5A3-F393-E0A9-E50E24DCCA9E`
- TX: `6E400003-B5A3-F393-E0A9-E50E24DCCA9E`

## Features

- UTF-8 input support
- English typing
- Russian typing through keyboard-layout mapping
- configurable pacing
- configurable modifier timing for reliable Shift on RDP/VDI targets
- reliable chunked delivery with resume-on-reconnect
- final `DRAIN` confirmation
- two sender modes:
  - `fast`
  - `human`

## Security model

Current security is **application-level**, not BLE pairing-level:

- anyone nearby can technically connect to the BLE peripheral
- actual typing is blocked until `AUTH <password>` succeeds
- the default password in this repo is `123456`

See [docs/security.md](docs/security.md) for hardening notes.

## Flashing the firmware

### 1. Install Arduino IDE support for ESP32

Add this Boards Manager URL:

```text
https://espressif.github.io/arduino-esp32/package_esp32_index.json
```

Install:

- **ESP32 by Espressif Systems**

### 2. Open the sketch

Open:

```text
firmware/ble_usb_keyboard_bridge.ino
```

### 3. Board settings

Use:

- Board: **ESP32S3 Dev Module**
- USB CDC On Boot: **Enabled**
- Erase All Flash Before Sketch Upload: **Enabled**

### 4. Connect the board

For flashing, connect the board to your Mac using the **left USB-C port (`COM`)**.

### 5. Upload

Upload the sketch from Arduino IDE.

### 6. Move the board to the target Windows machine

For USB keyboard output, connect the board to Windows using the **right USB-C port (`USB` / `OTG`)**.

## Python sender setup

### 1. Create a virtual environment

```bash
mkdir -p ~/bletype-bridge
python3 -m venv ~/bletype-bridge/.venv
source ~/bletype-bridge/.venv/bin/activate
pip install --upgrade pip
pip install -r sender/requirements.txt
```

### 2. Suggested aliases

Example aliases for `~/.zshrc`:

```bash
alias blekbd-fast="~/bletype-bridge/.venv/bin/python /path/to/repo/sender/send_ble_kbd_fast.py"
alias blekbd-human="~/bletype-bridge/.venv/bin/python /path/to/repo/sender/send_ble_kbd_human.py"
alias blekbd-file-fast="~/bletype-bridge/.venv/bin/python /path/to/repo/sender/send_ble_kbd_fast.py -f"
alias blekbd-file-human="~/bletype-bridge/.venv/bin/python /path/to/repo/sender/send_ble_kbd_human.py -f"
```

Replace `/path/to/repo` with your actual clone path.

Then run:

```bash
source ~/.zshrc
```

## Usage

### Fast mode

Send a text snippet:

```bash
blekbd-fast "hello
world
"
```

Send a file:

```bash
blekbd-file-fast ./example.txt
```

### Human mode

Send a text snippet:

```bash
blekbd-human "hello
world
"
```

Send a file:

```bash
blekbd-file-human ./config.yml
```

## Notes about indentation and editors

- Tabs are normalized to **two spaces** by the sender scripts
- Windows editors with aggressive auto-indent can modify structure while typing
- Plain **Notepad** is the most predictable target for testing

## Troubleshooting

### The board appears as USB keyboard but sender cannot find it

- make sure BLE is enabled on the sender machine
- make sure the board is powered
- check that the board name is `BLE-USB-Keyboard`

### Text arrives only partially

- use the **human** sender
- keep the target editor focused
- try a simpler editor such as Notepad
- avoid IDE auto-format / auto-indent during tests

### Shift is lost / case is scrambled on a remote or VDI target

Symptoms: uppercase comes out mixed-case (`USERPROFILE` → `uSERProfiLe`) and shifted symbols
turn into their unshifted key (`%`→`5`, `:`→`;`, `"`→`'`, `_`→`-`).

Cause: some remote-input channels (RDP, and VDI clients such as **Termidesk**) decompose the
atomic `Shift+key` USB HID report into separate events and race them, dropping the modifier.
This does not happen on a physical USB host or on VDI clients that pass HID through cleanly
(e.g. Citrix worked, Termidesk over RDP did not).

Fix: the firmware separates the modifier from the key in time. Increase the separation over
BLE without reflashing:

```text
HOLD 20 20
```

Raise further (`25 25`, `30 30`) until Shift is stable. Note: `PACE` does **not** help here —
it only changes the gap *between* characters, while the race is *within* a single character.

### Russian text looks broken

This firmware maps Cyrillic to keyboard keys and expects:

- English + Russian layouts installed on Windows
- layout switching with **Ctrl+Shift**

## Limitations

- no BLE pairing/bonding by default
- no clipboard integration on the target machine
- no cryptographic payload protection
- typing still depends on the target editor/window behavior

## License

MIT
