#include <Arduino.h>

#include "USB.h"
#include "USBHIDKeyboard.h"

#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>

USBHIDKeyboard Keyboard;

/* ================= BLE UUID (NUS-like) ================= */

static BLEUUID SERVICE_UUID("6E400001-B5A3-F393-E0A9-E50E24DCCA9E");
static BLEUUID RX_UUID     ("6E400002-B5A3-F393-E0A9-E50E24DCCA9E"); // Write / WriteNR
static BLEUUID TX_UUID     ("6E400003-B5A3-F393-E0A9-E50E24DCCA9E"); // Notify

static BLECharacteristic* g_tx = nullptr;

/* ================= AUTH ================= */

static const char* AUTH_PASSWORD = "123456";
static bool g_authed = false;

/* ================= PACING ================= */

static volatile uint16_t g_charDelayMs  = 6;
static volatile uint16_t g_enterDelayMs = 35;

/* ---- Separating the modifier from the key in time ----
 * Critical for RDP/VDI targets (e.g. Termidesk): otherwise Shift is lost, because the
 * remote-input channel decomposes the atomic "Shift+key" HID report into separate events
 * and races them. On a physical USB host these delays are harmless.
 * g_shiftSetupMs — pause AFTER pressing Shift and BEFORE releasing it.
 * g_keyHoldMs    — how long the key itself is held down.
 * Tunable at runtime over BLE via "HOLD <setup> <hold>" (no reflashing needed).
 */
static volatile uint16_t g_shiftSetupMs = 12;
static volatile uint16_t g_keyHoldMs    = 12;

/* ================= LAYOUT ================= */

enum LayoutMode { LAYOUT_EN, LAYOUT_RU };
static LayoutMode currentLayout = LAYOUT_EN;

static void toggleLayoutCtrlShift() {
  Keyboard.press(KEY_LEFT_CTRL);
  Keyboard.press(KEY_LEFT_SHIFT);
  delay(20);
  Keyboard.releaseAll();
  delay(20);
}

static void ensureLayout(LayoutMode desired) {
  if (currentLayout == desired) return;
  toggleLayoutCtrlShift();
  currentLayout = desired;
}

/* ================= RING BUFFER ================= */

static const size_t RING_SIZE = 16384;
static uint8_t ringBuf[RING_SIZE];
static volatile size_t ringHead = 0;
static volatile size_t ringTail = 0;

static bool ringIsFull() {
  return ((ringHead + 1) % RING_SIZE) == ringTail;
}
static bool ringIsEmpty() {
  return ringHead == ringTail;
}
static size_t ringFree() {
  if (ringHead >= ringTail) return (RING_SIZE - 1) - (ringHead - ringTail);
  return (ringTail - ringHead - 1);
}
static void ringPush(uint8_t b) {
  if (ringIsFull()) return;
  ringBuf[ringHead] = b;
  ringHead = (ringHead + 1) % RING_SIZE;
}
static bool ringPop(uint8_t &b) {
  if (ringIsEmpty()) return false;
  b = ringBuf[ringTail];
  ringTail = (ringTail + 1) % RING_SIZE;
  return true;
}

/* ================= DRAIN tracking ================= */

static bool g_hadData = false;
static unsigned long g_lastDrainNotifyMs = 0;

/* ================= UTF-8 DECODER ================= */

static uint32_t utf8_codepoint = 0;
static uint8_t  utf8_bytes_needed = 0;

static bool utf8FeedByte(uint8_t b, uint32_t &outCp) {
  if (utf8_bytes_needed == 0) {
    if ((b & 0x80) == 0) {
      outCp = b;
      return true;
    }
    if ((b & 0xE0) == 0xC0) {
      utf8_codepoint = b & 0x1F;
      utf8_bytes_needed = 1;
      return false;
    }
    if ((b & 0xF0) == 0xE0) {
      utf8_codepoint = b & 0x0F;
      utf8_bytes_needed = 2;
      return false;
    }
    outCp = '?';
    return true;
  } else {
    if ((b & 0xC0) != 0x80) {
      utf8_bytes_needed = 0;
      outCp = '?';
      return true;
    }
    utf8_codepoint = (utf8_codepoint << 6) | (b & 0x3F);
    utf8_bytes_needed--;
    if (utf8_bytes_needed == 0) {
      outCp = utf8_codepoint;
      return true;
    }
    return false;
  }
}

/* ================= CYRILLIC MAPPING ================= */

static bool isCyrillic(uint32_t cp) {
  return (cp >= 0x0410 && cp <= 0x044F) || cp == 0x0401 || cp == 0x0451;
}

static char cyrToLatKey(uint32_t cp) {
  if (cp >= 0x0410 && cp <= 0x042F) cp += 0x20;
  if (cp == 0x0401) cp = 0x0451;

  switch (cp) {
    case 0x0439: return 'q';
    case 0x0446: return 'w';
    case 0x0443: return 'e';
    case 0x043a: return 'r';
    case 0x0435: return 't';
    case 0x043d: return 'y';
    case 0x0433: return 'u';
    case 0x0448: return 'i';
    case 0x0449: return 'o';
    case 0x0437: return 'p';
    case 0x0445: return '[';
    case 0x044a: return ']';

    case 0x0444: return 'a';
    case 0x044b: return 's';
    case 0x0432: return 'd';
    case 0x0430: return 'f';
    case 0x043f: return 'g';
    case 0x0440: return 'h';
    case 0x043e: return 'j';
    case 0x043b: return 'k';
    case 0x0434: return 'l';
    case 0x0436: return ';';
    case 0x044d: return '\'';

    case 0x044f: return 'z';
    case 0x0447: return 'x';
    case 0x0441: return 'c';
    case 0x043c: return 'v';
    case 0x0438: return 'b';
    case 0x0442: return 'n';
    case 0x044c: return 'm';
    case 0x0431: return ',';
    case 0x044e: return '.';
    case 0x0451: return '`';
  }
  return 0;
}

/* ================= TX helper ================= */

static void txNotify(const String &s) {
  if (!g_tx) return;
  g_tx->setValue(s.c_str());
  g_tx->notify();
}

/* ================= Command parsing ================= */

static void applyCommandLine(String line) {
  line.trim();
  if (line.length() == 0) return;

  if (line.startsWith("AUTH ")) {
    String pass = line.substring(5);
    pass.trim();
    g_authed = (pass == AUTH_PASSWORD);
    txNotify(g_authed ? "AUTH OK\n" : "AUTH FAIL\n");
    return;
  }

  if (line.startsWith("PACE ")) {
    line.remove(0, 5);
    line.trim();

    int sp = line.indexOf(' ');
    if (sp < 0) {
      txNotify("PACE ERR\n");
      return;
    }
    String a = line.substring(0, sp);
    String b = line.substring(sp + 1);
    a.trim();
    b.trim();

    int charMs = a.toInt();
    int enterMs = b.toInt();

    if (charMs < 0) charMs = 0;
    if (enterMs < 0) enterMs = 0;
    if (charMs > 80) charMs = 80;
    if (enterMs > 300) enterMs = 300;

    g_charDelayMs = (uint16_t)charMs;
    g_enterDelayMs = (uint16_t)enterMs;

    txNotify("PACE OK " + String(g_charDelayMs) + " " + String(g_enterDelayMs) + "\n");
    return;
  }

  if (line.startsWith("HOLD ")) {
    line.remove(0, 5);
    line.trim();

    int sp = line.indexOf(' ');
    if (sp < 0) {
      txNotify("HOLD ERR\n");
      return;
    }
    String a = line.substring(0, sp);
    String b = line.substring(sp + 1);
    a.trim();
    b.trim();

    int setupMs = a.toInt();
    int holdMs  = b.toInt();

    if (setupMs < 0) setupMs = 0;
    if (holdMs  < 0) holdMs  = 0;
    if (setupMs > 100) setupMs = 100;
    if (holdMs  > 100) holdMs  = 100;

    g_shiftSetupMs = (uint16_t)setupMs;
    g_keyHoldMs    = (uint16_t)holdMs;

    txNotify("HOLD OK " + String(g_shiftSetupMs) + " " + String(g_keyHoldMs) + "\n");
    return;
  }

  txNotify("CMD?\n");
}

/* ================= Typing ================= */

static void typeDelayChar() {
  if (g_charDelayMs) delay(g_charDelayMs);
}
static void typeDelayEnter() {
  if (g_enterDelayMs) delay(g_enterDelayMs);
}

/* US layout: decide whether Shift is needed and return the BASE (unshifted) key.
 * The base key must be pressed directly (e.g. '5', ';', 'a') so the internal asciimap
 * does not add/clear Shift on its own — the modifier is driven manually, with delays. */
static bool asciiToBase(uint8_t c, uint8_t &base, bool &needShift) {
  if (c >= 'A' && c <= 'Z') { base = (uint8_t)(c - 'A' + 'a'); needShift = true;  return true; }
  if (c >= 'a' && c <= 'z') { base = c;                        needShift = false; return true; }
  if (c >= '0' && c <= '9') { base = c;                        needShift = false; return true; }
  switch (c) {
    case '!': base = '1';  needShift = true; return true;
    case '@': base = '2';  needShift = true; return true;
    case '#': base = '3';  needShift = true; return true;
    case '$': base = '4';  needShift = true; return true;
    case '%': base = '5';  needShift = true; return true;
    case '^': base = '6';  needShift = true; return true;
    case '&': base = '7';  needShift = true; return true;
    case '*': base = '8';  needShift = true; return true;
    case '(': base = '9';  needShift = true; return true;
    case ')': base = '0';  needShift = true; return true;
    case '_': base = '-';  needShift = true; return true;
    case '+': base = '=';  needShift = true; return true;
    case '{': base = '[';  needShift = true; return true;
    case '}': base = ']';  needShift = true; return true;
    case '|': base = '\\'; needShift = true; return true;
    case ':': base = ';';  needShift = true; return true;
    case '"': base = '\''; needShift = true; return true;
    case '<': base = ',';  needShift = true; return true;
    case '>': base = '.';  needShift = true; return true;
    case '?': base = '/';  needShift = true; return true;
    case '~': base = '`';  needShift = true; return true;
    case '-': case '=': case '[': case ']': case '\\':
    case ';': case '\'': case ',': case '.': case '/': case '`':
      base = c; needShift = false; return true;
  }
  return false;
}

/* Press a key with the modifier explicitly separated in time (fixes Shift loss on RDP/VDI). */
static void pressKeyTimed(uint8_t base, bool needShift) {
  if (needShift) {
    Keyboard.press(KEY_LEFT_SHIFT);
    delay(g_shiftSetupMs);
    Keyboard.press(base);
    delay(g_keyHoldMs);
    Keyboard.release(base);
    delay(g_shiftSetupMs);
    Keyboard.release(KEY_LEFT_SHIFT);
  } else {
    Keyboard.press(base);
    delay(g_keyHoldMs);
    Keyboard.release(base);
  }
}

static void typeCodepoint(uint32_t cp) {
  if (cp == '\r') return;

  if (cp == '\n') {
    ensureLayout(LAYOUT_EN);
    Keyboard.write(KEY_RETURN);
    typeDelayEnter();
    return;
  }

  if (cp == '\t') {
    ensureLayout(LAYOUT_EN);
    Keyboard.write(KEY_TAB);
    typeDelayChar();
    return;
  }

  if (cp == 0x20) {
    ensureLayout(LAYOUT_EN);
    Keyboard.write(' ');
    typeDelayChar();
    return;
  }

  if (isCyrillic(cp)) {
    bool upper = (cp >= 0x0410 && cp <= 0x042F) || (cp == 0x0401);
    char key = cyrToLatKey(cp);
    if (!key) return;

    ensureLayout(LAYOUT_RU);

    pressKeyTimed((uint8_t)key, upper);
    typeDelayChar();
    return;
  }

  ensureLayout(LAYOUT_EN);

  uint8_t base;
  bool needShift;
  if (cp < 128 && asciiToBase((uint8_t)cp, base, needShift)) {
    pressKeyTimed(base, needShift);
  } else if (cp < 128) {
    Keyboard.write((uint8_t)cp);   // other ASCII (control chars, etc.) — as before
  } else {
    Keyboard.write('?');
  }

  typeDelayChar();
}

/* ================= BLE callbacks ================= */

class ServerCB : public BLEServerCallbacks {
  void onConnect(BLEServer*) override {
    g_authed = false;
    g_hadData = false;
    txNotify("CONNECTED\n");
  }
  void onDisconnect(BLEServer* srv) override {
    g_authed = false;
    g_hadData = false;
    srv->getAdvertising()->start();
  }
};

static bool looksLikeCommand(const String &v) {
  String s = v;
  s.trim();
  return s.startsWith("AUTH ") || s.startsWith("PACE ") || s.startsWith("HOLD ");
}

class RXCB : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* ch) override {
    String v = ch->getValue();

    if (looksLikeCommand(v)) {
      applyCommandLine(v);
      return;
    }

    size_t accepted = 0;
    for (size_t i = 0; i < v.length(); i++) {
      if (ringIsFull()) break;
      ringPush((uint8_t)v[i]);
      accepted++;
    }

    txNotify("RCV " + String((int)accepted) + " FREE " + String((int)ringFree()) + "\n");
  }
};

void setup() {
  BLEDevice::init("BLE-USB-Keyboard");

  BLEServer* server = BLEDevice::createServer();
  server->setCallbacks(new ServerCB());

  BLEService* service = server->createService(SERVICE_UUID);

  g_tx = service->createCharacteristic(
    TX_UUID,
    BLECharacteristic::PROPERTY_NOTIFY
  );
  g_tx->addDescriptor(new BLE2902());

  BLECharacteristic* rx = service->createCharacteristic(
    RX_UUID,
    BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR
  );
  rx->setCallbacks(new RXCB());

  service->start();

  BLEAdvertising* adv = server->getAdvertising();
  adv->addServiceUUID(SERVICE_UUID);
  adv->start();

  delay(200);

  USB.begin();
  Keyboard.begin();

  currentLayout = LAYOUT_EN;
}

void loop() {
  const int MAX_PER_LOOP = 20;
  int produced = 0;

  while (produced < MAX_PER_LOOP) {
    uint8_t b;
    if (!ringPop(b)) break;

    uint32_t cp;
    if (!utf8FeedByte(b, cp)) continue;

    if (!g_authed) {
      continue;
    }

    typeCodepoint(cp);
    produced++;
  }

  if (!ringIsEmpty()) {
    g_hadData = true;
  } else if (g_hadData) {
    unsigned long now = millis();
    if (now - g_lastDrainNotifyMs > 200) {
      txNotify("DRAIN\n");
      g_lastDrainNotifyMs = now;
    }
    g_hadData = false;
  }

  delay(5);
}
