# Protocol

This project uses a small custom protocol over BLE GATT.

## BLE service layout

### Service

- UUID: `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`

### RX characteristic

- UUID: `6E400002-B5A3-F393-E0A9-E50E24DCCA9E`
- Properties:
  - Write
  - Write Without Response

Used for:

- commands
- UTF-8 text payloads

### TX characteristic

- UUID: `6E400003-B5A3-F393-E0A9-E50E24DCCA9E`
- Properties:
  - Notify

Used for:

- acknowledgements
- state/status notifications

## Commands

Commands are sent as plain UTF-8 text strings over RX.

### AUTH

```text
AUTH 123456
```

Effect:

- enables typing if the password matches
- responds on TX with:
  - `AUTH OK`
  - or `AUTH FAIL`

### PACE

```text
PACE <char_ms> <enter_ms>
```

Example:

```text
PACE 15 105
```

Effect:

- configures typing delays in firmware
- responds on TX with:

```text
PACE OK 15 105
```

## Status notifications

### CONNECTED

Sent when a BLE central connects.

```text
CONNECTED
```

### RCV

Sent after each ordinary payload write.

```text
RCV <accepted_bytes> FREE <free_buffer_bytes>
```

Example:

```text
RCV 140 FREE 16234
```

Meaning:

- `accepted_bytes`: how many bytes from the last write were accepted into the ring buffer
- `free_buffer_bytes`: remaining free space in the ring buffer

### DRAIN

Sent when the ring buffer becomes empty after having contained data.

```text
DRAIN
```

Meaning:

- the board has finished draining its internal queue
- sender scripts use this as the final completion signal

## Sender behavior

Recommended sender behavior:

1. connect
2. subscribe to TX
3. send `AUTH`
4. send `PACE`
5. send chunked payloads
6. read `RCV` notifications
7. if partial accept occurs, resend the remainder
8. wait for `DRAIN`

## Notes

- command strings are intercepted in firmware and are **not** typed into the target machine
- regular text is queued and typed according to current pacing
- UTF-8 is supported, but output depends on the firmware's key mapping logic
