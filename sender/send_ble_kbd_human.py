import asyncio
import random
import re
import sys
from typing import Optional

from bleak import BleakClient, BleakScanner

DEVICE_NAME = "BLE-USB-Keyboard"

RX_UUID = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
TX_UUID = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"

PASSWORD = "123456"

BASE_CHAR_MS = 15
BASE_ENTER_MS = 105
CHAR_JITTER = 4
ENTER_JITTER = 25
MAX_CHUNK = 140

RCV_RE = re.compile(r"RCV\s+(\d+)\s+FREE\s+(\d+)", re.IGNORECASE)

class AckState:
    def __init__(self):
        self.last_rcv: Optional[int] = None
        self.last_drain = False
        self.event = asyncio.Event()

    def reset(self):
        self.last_rcv = None
        self.last_drain = False
        self.event.clear()

    def feed(self, line: str):
        u = line.upper()
        if "DRAIN" in u:
            self.last_drain = True
            self.event.set()
            return
        m = RCV_RE.search(line)
        if m:
            self.last_rcv = int(m.group(1))
            self.event.set()
            return
        if "AUTH OK" in u or "PACE OK" in u or "CONNECTED" in u:
            self.event.set()

def normalize_text(s: str) -> str:
    s = s.replace("\r\n", "\n").replace("\r", "\n")
    s = s.replace("\t", "  ")
    return s

def chunk_bytes(data: bytes):
    chunks = []
    i = 0
    while i < len(data):
        j = min(i + MAX_CHUNK, len(data))
        while j > i and (data[j - 1] & 0xC0) == 0x80:
            j -= 1
        if j == i:
            j = min(i + MAX_CHUNK, len(data))
        chunks.append(data[i:j])
        i = j
    return chunks

def human_pace():
    char_ms = BASE_CHAR_MS + random.randint(-CHAR_JITTER, CHAR_JITTER)
    enter_ms = BASE_ENTER_MS + random.randint(-ENTER_JITTER, ENTER_JITTER)
    char_ms = max(0, min(80, char_ms))
    enter_ms = max(0, min(300, enter_ms))
    return char_ms, enter_ms

async def find_device():
    print(f"Scanning for '{DEVICE_NAME}' ...")
    dev = await BleakScanner.find_device_by_filter(
        lambda d, ad: (d.name == DEVICE_NAME) or (ad.local_name == DEVICE_NAME),
        timeout=10.0,
    )
    if not dev:
        raise RuntimeError("Device not found.")
    print(f"Found: {dev.address} ({dev.name})")
    return dev.address

async def wait_event(ack: AckState, timeout: float):
    try:
        await asyncio.wait_for(ack.event.wait(), timeout)
        return True
    except asyncio.TimeoutError:
        return False

async def send_text(text: str):
    text = normalize_text(text)
    data = text.encode("utf-8")
    chunks = chunk_bytes(data)

    address = await find_device()
    ack = AckState()

    def on_notify(_, payload):
        line = payload.decode("utf-8", errors="replace").strip()
        if line:
            print("[TX]", line)
            ack.feed(line)

    offset = 0

    while True:
        try:
            async with BleakClient(address) as client:
                print("Connected.")
                await client.start_notify(TX_UUID, on_notify)

                ack.reset()
                await client.write_gatt_char(RX_UUID, f"AUTH {PASSWORD}\n".encode(), response=True)
                await wait_event(ack, 3.0)

                c_ms, e_ms = human_pace()
                ack.reset()
                await client.write_gatt_char(RX_UUID, f"PACE {c_ms} {e_ms}\n".encode(), response=True)
                await wait_event(ack, 2.0)

                print(f"Sending {len(data)} bytes...")
                byte_pos = 0
                think_counter = 0
                think_after = random.randint(10, 25)

                for chunk in chunks:
                    next_pos = byte_pos + len(chunk)
                    if next_pos <= offset:
                        byte_pos = next_pos
                        continue

                    if offset > byte_pos:
                        chunk = chunk[offset - byte_pos:]
                        byte_pos = offset

                    remaining = chunk

                    if random.random() < 0.25:
                        c_ms, e_ms = human_pace()
                        ack.reset()
                        await client.write_gatt_char(
                            RX_UUID,
                            f"PACE {c_ms} {e_ms}\n".encode(),
                            response=True,
                        )
                        await wait_event(ack, 2.0)

                    while remaining:
                        ack.reset()
                        await client.write_gatt_char(RX_UUID, remaining, response=False)
                        got = await wait_event(ack, 2.0)

                        if got and ack.last_rcv is not None:
                            rcv = ack.last_rcv
                            if rcv <= 0:
                                await asyncio.sleep(0.2)
                                continue
                            if rcv >= len(remaining):
                                offset += len(remaining)
                                remaining = b""
                            else:
                                offset += rcv
                                remaining = remaining[rcv:]
                                await asyncio.sleep(0.05)
                        else:
                            offset += len(remaining)
                            remaining = b""

                        print(f"Progress: {offset}/{len(data)}")
                        await asyncio.sleep(random.uniform(0.02, 0.09))

                    if b"\n" in chunk:
                        await asyncio.sleep(random.uniform(0.05, 0.20))

                    think_counter += 1
                    if think_counter >= think_after:
                        await asyncio.sleep(random.uniform(0.3, 0.8))
                        think_counter = 0
                        think_after = random.randint(10, 25)

                    byte_pos = next_pos

                print("Waiting for DRAIN...")
                ack.reset()
                while True:
                    await wait_event(ack, 5.0)
                    if ack.last_drain:
                        print("DRAIN received. Done.")
                        break
                    ack.reset()

                await client.stop_notify(TX_UUID)
                return

        except Exception as e:
            print("Error:", e)
            print("Reconnecting...")
            await asyncio.sleep(1.0)

async def main():
    if len(sys.argv) < 2:
        print("Usage:")
        print("  send_ble_kbd_human.py \"text\"")
        print("  send_ble_kbd_human.py -f file.txt")
        return

    if sys.argv[1] == "-f":
        with open(sys.argv[2], "r", encoding="utf-8") as f:
            text = f.read()
    else:
        text = sys.argv[1]

    await send_text(text)

if __name__ == "__main__":
    asyncio.run(main())
