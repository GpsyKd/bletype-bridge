# Architecture

## High-level model

The system is intentionally split into two transports:

1. **BLE GATT** for remote control
2. **USB HID** for target-side text injection

```text
Sender host (macOS / Linux)
        |
        | BLE GATT
        v
ESP32-S3 board
        |
        | USB HID keyboard
        v
Target Windows host
```

## Why BLE GATT instead of Bluetooth HID?

This project does **not** pair as a Bluetooth keyboard.

Instead, the board exposes a custom BLE GATT service:

- one characteristic receives commands and text
- one characteristic emits status notifications

This keeps the design simpler:

- no OS-level Bluetooth keyboard pairing flow
- no Bluetooth keyboard profile implementation on the sender side
- easier scripting from Python using `bleak`

## Why USB HID on the target side?

USB HID has excellent compatibility:

- Windows sees a standard keyboard
- no custom driver is needed
- VDI / remote environments usually accept HID input naturally

## Data flow

### Sender side

The sender script:

1. scans for the board by BLE local name
2. connects to the BLE peripheral
3. subscribes to TX notifications
4. sends `AUTH <password>`
5. sends `PACE <char_ms> <enter_ms>`
6. splits the text into BLE-sized chunks
7. sends chunks while watching acknowledgements
8. waits for final `DRAIN`

### Firmware side

The firmware:

1. receives BLE writes on RX
2. intercepts command strings (`AUTH`, `PACE`)
3. buffers ordinary text into a ring buffer
4. decodes UTF-8
5. converts codepoints into HID keystrokes
6. emits `RCV` acknowledgements and final `DRAIN`

## Queueing model

Incoming BLE payloads are stored in a ring buffer.

This is important because:

- BLE delivery can be bursty
- HID typing must be paced slowly enough for the target system

Without buffering, the sender and target typing speed would be too tightly coupled.

## Layout model

The firmware types:

- ASCII in **EN** layout
- Cyrillic by temporarily switching to **RU** layout and mapping letters to physical key positions

The current implementation assumes:

- English and Russian layouts are installed on Windows
- switching is configured to **Ctrl+Shift**

## Reliability features

The current protocol includes:

- `RCV <n> FREE <m>` acknowledgements per write
- sender-side retry / resume-on-reconnect
- final `DRAIN` when the typing queue becomes empty

This does **not** prove that the target application accepted every keystroke, but it does prove that:

- the board received the bytes
- the board finished draining its own queue

## Failure domains

### BLE side failures

- device not found
- reconnect needed
- partial write acceptance
- temporary queue pressure

These are handled by the sender.

### Target-side failures

- editor loses focus
- auto-indent mutates the text
- VDI or IDE drops keystrokes
- remote-input channel (RDP / VDI such as Termidesk) loses the Shift modifier

These are outside BLE delivery and must be handled operationally:

- use slower pacing
- keep the target editor focused
- prefer simple editors for exact text reproduction

### Modifier timing on RDP / VDI

A physical USB host receives `Shift+key` as one atomic HID report, so the modifier can never
be separated from the key. Some remote-input channels (RDP, and VDI clients such as Termidesk)
instead decompose that report into individual key events and can race them, dropping Shift —
producing scrambled case and unshifted symbols.

To stay robust there, the firmware types shifted characters as an explicitly time-separated
sequence: `Shift down → wait → key down → hold → key up → wait → Shift up`. Each transition
becomes a clean, separately-registered event. The two delays are configurable at runtime via
the `HOLD` command (see [protocol.md](protocol.md)), defaulting to `12 12` ms. This is distinct
from `PACE`, which only spaces characters apart and does not address the intra-character race.
