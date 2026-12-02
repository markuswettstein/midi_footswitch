#include <MIDI.h>
#include <EEPROM.h>

// ------------ PIN CONFIG ------------
const int SW1_PIN = 2;  // FS1
const int SW2_PIN = 3;  // FS2 (long: tuner toggle, short: tap tempo)
const int SW3_PIN = 4;  // FS3 (short: preset down, long: PC 1, see FS3_LONG_PRESET)
const int SW4_PIN = 5;  // FS4 (short: preset up,   long: PC 5)

const int LED_A_PIN = 6;  // LED 1
const int LED_B_PIN = 7;  // LED 2

// ------------ TIMING CONFIG ------------
const unsigned long DEBOUNCE_MS    = 20;   // debounce
const unsigned long LONG_PRESS_MS  = 800;  // long-press threshold
const unsigned long RESTART_HOLD_MS = 2000; // FS3+FS4 held this long -> restart
const unsigned long LED_IDLE_DELAY = 500;  // ms until LEDs return to idle

// ------------ SWITCH STATE ------------
const int NUM_SW = 4;
const int swPins[NUM_SW] = { SW1_PIN, SW2_PIN, SW3_PIN, SW4_PIN };

bool          lastStableState[NUM_SW];   // debounced state (true = pressed)
bool          lastRawState[NUM_SW];      // last raw read
unsigned long lastDebounceTime[NUM_SW];  // last time raw changed
unsigned long pressStartTime[NUM_SW];    // time when press began
bool          longPressFired[NUM_SW];    // long press already fired?

bool anyPressed = false;  // at least one switch currently held

// Diagnostics
bool          pendingLow[NUM_SW];         // raw went LOW while released, not yet a press
byte          glitchCount[NUM_SW];        // RAM copy, flushed to EEPROM at most once a minute
bool          glitchDirty = false;
unsigned long lastGlitchFlush = 0;
unsigned long lastSwitchActivity = 0;     // last accepted press/release on any switch
unsigned long fs3IdleBefore = 0;          // idle time before the current FS3 press
uint16_t      vddNow = 0, vddMin = 0xFFFF, vddMax = 0;  // supply voltage since boot (mV)
int16_t       tempNow = 0, tempMin = 9999, tempMax = -9999; // chip temperature since boot (0.1 degC, smoothed)
bool          tempValid = false;
unsigned long lastVddCheck = 0;

// ------------ LED STATE ------------
unsigned long lastEventTime = 0;  // last short/long event

// ------------ MIDI CONFIG ------------
const byte MIDI_CHANNEL = 1;  // set to your HX Stomp channel

// HX Stomp tuner CC
const byte TUNER_CC      = 68;
const byte TUNER_OFF_VAL = 0;
const byte TUNER_ON_VAL  = 127;
bool tunerOn = false;

// Tap tempo CC (Helix/HX convention)
const byte TAP_TEMPO_CC = 64;

// "Special" CC for pitch wham / special function (assign in HX Stomp)
const byte SPECIAL_CC = 20;

// Preset up/down (FS3/FS4 short): the Stomp's own "next/previous preset" CC
// (HX firmware 3.10+), so it steps from whatever preset is active, including
// one picked with the knob.  The box no longer counts presets itself.
// 64–127 = next, 0–63 = previous; if it steps the wrong way, swap the values.
const byte PRESET_STEP_CC   = 72;
const byte PRESET_UP_VAL    = 127;
const byte PRESET_DOWN_VAL  = 0;

// Last fixed preset sent by a long press (PC); only for the log.
byte currentProgram = 0;  // 0–127

// FS3 long press target.  Was PC 0; moved to PC 1 while hunting spurious
// jumps, so a Stomp found on PC 1 means "FS3 long fired", PC 0 means "not us".
const byte FS3_LONG_PRESET = 1;
const byte FS4_LONG_PRESET = 5;

// ------------ EEPROM LAYOUT ------------
// Preset is saved so a reset doesn't lose track of it; the rest is a diagnostic
// log, dumped over USB serial at boot or when any character is sent.
const byte EE_MAGIC        = 0xA6;  // bump when the layout changes
const int  EE_MAGIC_ADDR   = 0;
const int  EE_PROG_ADDR    = 1;
const int  EE_PWRCNT_ADDR  = 2;   // power-on boots (rig switched on, or power dropout)
const int  EE_RSTCNT_ADDR  = 3;   // all other resets (brown-out, watchdog, ...)
const int  EE_RSTLAST_ADDR = 4;   // RSTFR flags of the last "other" reset
const int  EE_PROGINV_ADDR = 5;   // ~program, detects a corrupted preset byte
const int  EE_FS3L_CNT     = 6;   // FS3 long presses fired
const int  EE_FS3L_UPMIN   = 7;   // 2 bytes: uptime (min) at the last FS3 long
const int  EE_FS3L_IDLEMIN = 9;   // 2 bytes: minutes with no switch activity before it
const int  EE_GLITCH_BASE  = 11;  // 4 bytes: rejected short LOW pulses per switch
const int  EE_RING_IDX     = 15;  // next ring slot
const int  EE_RING_BASE    = 16;  // 8 x {source, program}: last PCs sent
const int  RING_LEN        = 8;
const int  EE_VDDMAX_ADDR  = EE_RING_BASE + 2 * RING_LEN;  // 2 bytes: highest VDD ever (mV)
const int  EE_VDDBOOT_ADDR = EE_VDDMAX_ADDR + 2;          // 2 bytes: VDD at last boot (mV)
const int  EE_TMAX_ADDR    = EE_VDDBOOT_ADDR + 2;          // 1 byte: highest chip temp ever, degC + 40 (0xFF = unset)
const int  EE_LOG_END      = EE_TMAX_ADDR + 1;
// Last MIDI messages sent (and boots), to see what preceded a Stomp hang.
// Each slot: {seq, status, data1, data2, uptime s (2 bytes)}.  The newest slot is
// found by its sequence number, so no single index byte is rewritten per message.
// Status 0 = boot marker (data1 = reset flags).  Unwritten slots read 0xFF.
const int  MSG_LEN         = 16;
const int  MSG_SLOT        = 6;
const int  EE_MSG_BASE     = EE_LOG_END;
const int  EE_MSG_END      = EE_MSG_BASE + MSG_LEN * MSG_SLOT;  // must stay <= 256
static_assert(EE_MSG_END <= 256, "EEPROM layout exceeds 256 bytes");

// Ring source codes
const byte SRC_FS3_SHORT = 1, SRC_FS4_SHORT = 2, SRC_FS3_LONG = 3, SRC_FS4_LONG = 4;

// Filler CC sent after every Program Change (see sendPC).  Undefined in the
// MIDI spec and not in the HX fixed CC map: must stay unassigned on the Stomp.
const byte ANCHOR_CC = 102;

const int MIDI_TX_PIN = 1;  // Serial1 TX on the Nano Every

// Use Serial1 for DIN MIDI
MIDI_CREATE_INSTANCE(HardwareSerial, Serial1, MIDI);

// ------------ FORWARD DECLARATIONS ------------
void onShortPress(int i);
void onLongPress(int i);
void presetUp();
void presetDown();
void jumpToPreset(byte p);
void logProgramChange(byte src);
void sendPC(byte p);
void sendCC(byte cc, byte val);
void logMsg(byte status, byte d1, byte d2);
void initMsgLog();
void incCounter(int addr);
void dumpLog();
uint16_t measureVddMv();
int16_t measureTempDeci();
void printDeci(int16_t v);
void checkVdd();
void toggleTuner();
void setIdleLEDState();
void saveProgram();
byte readAndClearResetCause();
void enableWatchdog();
void softwareReset();


void setup() {
  // Drive MIDI TX to idle (HIGH = no current in the loop) right away, so the
  // line is defined before Serial1 takes the pin over.
  digitalWrite(MIDI_TX_PIN, HIGH);
  pinMode(MIDI_TX_PIN, OUTPUT);

  // Boot must stay fast: no delays anywhere in setup().
  byte resetCause = readAndClearResetCause();
  enableWatchdog();  // first, so even a hang during setup recovers

  byte prog    = EEPROM.read(EE_PROG_ADDR);
  byte progInv = EEPROM.read(EE_PROGINV_ADDR);
  if (EEPROM.read(EE_MAGIC_ADDR) == EE_MAGIC) {
    // Use the saved preset only if both copies agree (not torn by a power loss
    // mid-write); otherwise fall back to 0.  Nothing is sent either way.
    if (prog <= 127 && progInv == (byte)~prog) currentProgram = prog;
  } else {
    // Fresh EEPROM or old layout: clear the log area
    for (int a = EE_PWRCNT_ADDR; a < EE_LOG_END; a++) {
      if (a != EE_PROGINV_ADDR) EEPROM.update(a, 0);
    }
    saveProgram();
  }
  for (int i = 0; i < NUM_SW; i++) glitchCount[i] = EEPROM.read(EE_GLITCH_BASE + i);
  initMsgLog();

  for (int i = 0; i < NUM_SW; i++) {
    pinMode(swPins[i], INPUT_PULLUP);
    bool raw          = (digitalRead(swPins[i]) == LOW);
    lastRawState[i]    = raw;
    lastStableState[i] = raw;
    lastDebounceTime[i] = millis();
    pressStartTime[i]  = 0;
    // A switch already held at boot (foot still on it through a reset) must not
    // count as a new press: mark it consumed so neither short nor long fires.
    longPressFired[i]  = raw;
    pendingLow[i]      = false;
  }

  pinMode(LED_A_PIN, OUTPUT);
  pinMode(LED_B_PIN, OUTPUT);
  setIdleLEDState();
  lastEventTime = millis();

  MIDI.begin(MIDI_CHANNEL_OMNI);
  // The library echoes everything received on RX to TX by default ("thru").
  // RX is not connected, so noise on it could become random MIDI messages.
  MIDI.turnThruOff();

  // Resync the HX Stomp's MIDI parser: if we reset mid-message it waits for the
  // missing bytes, and it may still be in Program Change running status from
  // before.  A complete filler CC fixes both and changes nothing on the Stomp.
  sendCC(ANCHOR_CC, 0);

  // Log the reset for later inspection over USB (no effect on playing).
  // Power-on, or "other".  A reset that is only UPDI (0x20) comes from
  // programming or from opening the USB serial port (the USB bridge resets
  // the chip then), so it isn't counted.
  if (resetCause != 0x20) logMsg(0, resetCause, 0);
  if (resetCause & 0x01) {
    incCounter(EE_PWRCNT_ADDR);
  } else if (resetCause != 0x20) {
    incCounter(EE_RSTCNT_ADDR);
    EEPROM.update(EE_RSTLAST_ADDR, resetCause);
  }

  checkVdd();
  EEPROM.put(EE_VDDBOOT_ADDR, vddNow);

  Serial.begin(115200);
  if (Serial) {
    Serial.print("midi_footswitch ready, reset cause flags 0x");
    Serial.println(resetCause, HEX);   // send any character for the full log
  }
}


void loop() {
  __asm__ __volatile__("wdr");  // pet the watchdog

  // No MIDI.read(): RX is unconnected and nothing is received.

  // Any character on USB serial prints the log without resetting the board;
  // 'c' first clears the stored voltage and temperature peaks.
  if (Serial.available()) {
    bool clear = false;
    while (Serial.available()) if (Serial.read() == 'c') clear = true;
    if (clear) {
      EEPROM.put(EE_VDDMAX_ADDR, vddNow);
      EEPROM.update(EE_TMAX_ADDR, (byte)constrain((tempNow + 5) / 10 + 40, 0, 254));
      EEPROM.update(EE_RSTCNT_ADDR, 0);
      EEPROM.update(EE_RSTLAST_ADDR, 0);
      Serial.println("peaks and other-reset counter cleared");
    }
    dumpLog();
  }

  unsigned long now = millis();
  anyPressed = false;

  for (int i = 0; i < NUM_SW; i++) {
    bool rawPressed = (digitalRead(swPins[i]) == LOW);

    if (rawPressed != lastRawState[i]) {
      lastDebounceTime[i] = now;
      lastRawState[i]     = rawPressed;
      if (rawPressed && !lastStableState[i]) pendingLow[i] = true;
    }

    // A LOW pulse that never became a press: count it as a glitch.
    if (pendingLow[i] && !rawPressed && !lastStableState[i] &&
        (now - lastDebounceTime[i]) > DEBOUNCE_MS) {
      pendingLow[i] = false;
      if (glitchCount[i] < 254) { glitchCount[i]++; glitchDirty = true; }
    }

    if ((now - lastDebounceTime[i]) > DEBOUNCE_MS) {
      if (rawPressed != lastStableState[i]) {
        lastStableState[i] = rawPressed;
        pendingLow[i] = false;
        if (i == 2 && rawPressed) fs3IdleBefore = now - lastSwitchActivity;
        lastSwitchActivity = now;

        // -------- FS1: MOMENTARY CC + LED BEHAVIOUR --------
        if (i == 0) {
          if (rawPressed) {
            sendCC(SPECIAL_CC, 127);
            if (Serial) Serial.println("FS1 press -> SPECIAL_CC 127");
            digitalWrite(LED_A_PIN, HIGH);
            digitalWrite(LED_B_PIN, HIGH);
            lastEventTime = now;  // prevent idle-reset from clobbering orange this same pass
          } else {
            sendCC(SPECIAL_CC, 0);
            if (Serial) Serial.println("FS1 release -> SPECIAL_CC 0");
            setIdleLEDState();
          }
        }
        // -------- ALL OTHER SWITCHES: SHORT/LONG LOGIC --------
        else {
          if (rawPressed) {
            pressStartTime[i] = now;
            longPressFired[i] = false;
          } else {
            unsigned long pressDuration = now - pressStartTime[i];
            if (!longPressFired[i] && pressDuration < LONG_PRESS_MS) {
              onShortPress(i);
            }
          }
        }

      } else {
        if (lastStableState[i]) {
          anyPressed = true;

          if (i != 0) {
            if (!longPressFired[i] && (now - pressStartTime[i] >= LONG_PRESS_MS)) {
              longPressFired[i] = true;
              onLongPress(i);
            }
          }
        }
      }
    }
  }

  // -------- FS3 + FS4 TOGETHER: RESTART THE FOOTSWITCH --------
  // Both held: neither counts as a short or long press.  Press them together:
  // a switch held alone for 800 ms first still fires its long press.
  // Armed only once both have been released since boot, so holding them
  // through the restart can't trigger another one (it used to loop).
  static bool          comboArmed = false;
  static unsigned long comboStart = 0;
  bool bothHeld = lastStableState[2] && lastStableState[3];
  if (!lastStableState[2] && !lastStableState[3]) comboArmed = true;
  if (bothHeld) longPressFired[2] = longPressFired[3] = true;
  if (bothHeld && comboArmed) {
    if (comboStart == 0) comboStart = now ? now : 1;
    if (now - comboStart >= RESTART_HOLD_MS) {
      if (Serial) Serial.println("FS3+FS4 -> restart");
      softwareReset();
    }
  } else {
    comboStart = 0;
  }

  if (!anyPressed && (now - lastEventTime >= LED_IDLE_DELAY)) {
    setIdleLEDState();
  }

  if (now - lastVddCheck >= 5000UL) checkVdd();

  // Flush glitch counters at most once a minute (EEPROM wear).
  if (glitchDirty && (now - lastGlitchFlush >= 60000UL)) {
    for (int k = 0; k < NUM_SW; k++) EEPROM.update(EE_GLITCH_BASE + k, glitchCount[k]);
    glitchDirty = false;
    lastGlitchFlush = now;
  }

  delay(2);
}

// ------------ EVENT HANDLERS ------------

void onShortPress(int i) {
  if (Serial) {
    Serial.print("FS"); Serial.print(i + 1); Serial.println(" SHORT");
  }
  digitalWrite(LED_A_PIN, HIGH);
  digitalWrite(LED_B_PIN, HIGH);
  lastEventTime = millis();

  if (i == 1) {
    sendCC(TAP_TEMPO_CC, 127);
  } else if (i == 2) {
    presetDown();
    logProgramChange(SRC_FS3_SHORT);
  } else if (i == 3) {
    presetUp();
    logProgramChange(SRC_FS4_SHORT);
  }
}

void onLongPress(int i) {
  if (Serial) {
    Serial.print("FS"); Serial.print(i + 1); Serial.println(" LONG");
  }
  digitalWrite(LED_A_PIN, LOW);
  digitalWrite(LED_B_PIN, HIGH);
  lastEventTime = millis();

  if (i == 1) {
    toggleTuner();
  } else if (i == 2) {
    jumpToPreset(FS3_LONG_PRESET);
    logProgramChange(SRC_FS3_LONG);
    unsigned long t = millis();
    incCounter(EE_FS3L_CNT);
    EEPROM.put(EE_FS3L_UPMIN,   (uint16_t)min(t / 60000UL, 65535UL));
    EEPROM.put(EE_FS3L_IDLEMIN, (uint16_t)min(fs3IdleBefore / 60000UL, 65535UL));
  } else if (i == 3) {
    jumpToPreset(FS4_LONG_PRESET);
    logProgramChange(SRC_FS4_LONG);
  }
}

// ------------ MIDI HELPERS ------------

void presetUp() {
  if (Serial) Serial.println("Preset UP (CC 72)");
  sendCC(PRESET_STEP_CC, PRESET_UP_VAL);
}

void presetDown() {
  if (Serial) Serial.println("Preset DOWN (CC 72)");
  sendCC(PRESET_STEP_CC, PRESET_DOWN_VAL);
}

void jumpToPreset(byte p) {
  if (p > 127) p = 127;
  currentProgram = p;
  if (Serial) { Serial.print("Jump to preset -> "); Serial.println(currentProgram); }
  sendPC(currentProgram);
  saveProgram();
}

void toggleTuner() {
  tunerOn    = !tunerOn;
  byte val   = tunerOn ? TUNER_ON_VAL : TUNER_OFF_VAL;
  if (Serial) { Serial.print("Tuner "); Serial.println(tunerOn ? "ON" : "OFF"); }
  sendCC(TUNER_CC, val);
}

// ------------ SAFE MIDI SENDING ------------
// MIDI "running status": after a message, a receiver applies the last status
// byte to any further data bytes.  After a Program Change, one stray byte on
// the line (a glitch decoding as 0x00 is the most likely) would read as
// "PC 0".  So every PC is followed by a filler CC: running status becomes CC,
// and a lone stray byte is an incomplete CC that gets dropped.
// (An empty SysEx after every message was tried and removed: the Stomp got
// stuck once while it was in, and waiting for a SysEx end is a classic hang.)
void sendPC(byte p) {
  MIDI.sendProgramChange(p, MIDI_CHANNEL);
  MIDI.sendControlChange(ANCHOR_CC, 0, MIDI_CHANNEL);
  logMsg(0xC0 | (MIDI_CHANNEL - 1), p, 0xFF);   // the filler CC is implied
}

void sendCC(byte cc, byte val) {
  MIDI.sendControlChange(cc, val, MIDI_CHANNEL);
  if (cc != ANCHOR_CC) logMsg(0xB0 | (MIDI_CHANNEL - 1), cc, val);
}

// ------------ MESSAGE LOG ------------
byte msgNext = 0;  // slot for the next entry
byte msgSeq  = 0;  // sequence number for the next entry

// Newest slot = the one whose successor doesn't continue its sequence.
void initMsgLog() {
  for (byte i = 0; i < MSG_LEN; i++) {
    byte s  = EEPROM.read(EE_MSG_BASE + i * MSG_SLOT);
    byte sn = EEPROM.read(EE_MSG_BASE + ((i + 1) % MSG_LEN) * MSG_SLOT);
    if (sn != (byte)(s + 1)) { msgNext = (i + 1) % MSG_LEN; msgSeq = s + 1; return; }
  }
}

void logMsg(byte status, byte d1, byte d2) {
  int a = EE_MSG_BASE + msgNext * MSG_SLOT;
  uint16_t up = (uint16_t)min(millis() / 1000UL, 65535UL);
  EEPROM.update(a + 1, status);
  EEPROM.update(a + 2, d1);
  EEPROM.update(a + 3, d2);
  EEPROM.put(a + 4, up);
  EEPROM.update(a, msgSeq);   // last: a torn write leaves the old sequence intact
  msgSeq++;
  msgNext = (msgNext + 1) % MSG_LEN;
}

void saveProgram() {
  EEPROM.update(EE_PROG_ADDR, currentProgram);   // only writes if changed
  EEPROM.update(EE_PROGINV_ADDR, (byte)~currentProgram);
  EEPROM.update(EE_MAGIC_ADDR, EE_MAGIC);
}

// ~250 ms watchdog: a hang costs a quarter second, not two.  loop() runs every
// ~3 ms and its slowest path (EEPROM writes) takes ~10 ms, so the margin is large.
// arduino:megaavr doesn't expose _PROTECTED_WRITE or WDT_PERIOD_* so use raw
// addresses from the ATmega4809 datasheet.  The two instructions must complete
// within 4 cycles; inline asm guarantees they are adjacent.
//   CPU.CCP   = 0x0034 (I/O 0x34), CCP_IOREG_gc            = 0xD8
//   WDT.CTRLA = 0x0100,            WDT_PERIOD_256CLK (~0.25 s) = 0x06
void enableWatchdog() {
  __asm__ __volatile__(
    "wdr"          "\n\t"
    "out 0x34, %0" "\n\t"
    "sts 0x100, %1"
    :: "r"((uint8_t)0xD8), "r"((uint8_t)0x06) : "memory"
  );
}

// ------------ DIAGNOSTIC LOG ------------

// Saturating byte counter.  0xFF reads as 0: that's an erased or torn byte.
void incCounter(int addr) {
  byte v = EEPROM.read(addr);
  if (v == 0xFF) v = 0;
  if (v < 254) v++;
  EEPROM.update(addr, v);
}

void logProgramChange(byte src) {
  byte idx = EEPROM.read(EE_RING_IDX) % RING_LEN;
  EEPROM.update(EE_RING_BASE + 2 * idx,     src);
  EEPROM.update(EE_RING_BASE + 2 * idx + 1, currentProgram);
  EEPROM.update(EE_RING_IDX, (idx + 1) % RING_LEN);
}

void dumpLog() {
  static const char *const srcName[] = { "-", "FS3 short", "FS4 short", "FS3 long", "FS4 long" };
  uint16_t upMin, idleMin;
  EEPROM.get(EE_FS3L_UPMIN, upMin);
  EEPROM.get(EE_FS3L_IDLEMIN, idleMin);
  Serial.println("--- log ---");
  Serial.print("last long-press PC "); Serial.println(currentProgram);
  Serial.print("uptime min        "); Serial.println(millis() / 60000UL);
  Serial.print("power-ons         "); Serial.println(EEPROM.read(EE_PWRCNT_ADDR));
  Serial.print("other resets      "); Serial.print(EEPROM.read(EE_RSTCNT_ADDR));
  Serial.print(" (last flags 0x");    Serial.print(EEPROM.read(EE_RSTLAST_ADDR), HEX); Serial.println(")");
  Serial.print("FS3 long fired    "); Serial.print(EEPROM.read(EE_FS3L_CNT));
  Serial.print(" (last at uptime "); Serial.print(upMin);
  Serial.print(" min, after ");      Serial.print(idleMin); Serial.println(" min idle)");
  uint16_t vMaxEver, vBoot;
  EEPROM.get(EE_VDDMAX_ADDR, vMaxEver);
  EEPROM.get(EE_VDDBOOT_ADDR, vBoot);
  Serial.print("VDD mV now        "); Serial.print(vddNow);
  Serial.print(" (since boot min "); Serial.print(vddMin);
  Serial.print(" max "); Serial.print(vddMax); Serial.println(")");
  byte tMaxEver = EEPROM.read(EE_TMAX_ADDR);
  Serial.print("chip degC now     "); printDeci(tempNow);
  Serial.print(" (since boot min "); printDeci(tempMin);
  Serial.print(" max "); printDeci(tempMax); Serial.println(")");
  Serial.print("chip degC max ever "); 
  if (tMaxEver == 0xFF) Serial.println("-"); else Serial.println((int)tMaxEver - 40);
  Serial.print("VDD mV max ever   "); Serial.print(vMaxEver == 0xFFFF ? 0 : vMaxEver);
  Serial.print(" (at last boot "); Serial.print(vBoot == 0xFFFF ? 0 : vBoot); Serial.println(")");
  Serial.print("glitches FS1-4    ");
  for (int k = 0; k < NUM_SW; k++) { Serial.print(glitchCount[k]); Serial.print(k < NUM_SW - 1 ? " " : "\n"); }
  Serial.println("last preset changes (oldest first):");
  byte idx = EEPROM.read(EE_RING_IDX) % RING_LEN;
  for (int k = 0; k < RING_LEN; k++) {
    int slot = (idx + k) % RING_LEN;
    byte src = EEPROM.read(EE_RING_BASE + 2 * slot);
    if (src == 0 || src > 4) continue;
    if (src == SRC_FS3_SHORT || src == SRC_FS4_SHORT) {
      Serial.print(src == SRC_FS3_SHORT ? "  preset -1" : "  preset +1");
    } else {
      Serial.print("  PC "); Serial.print(EEPROM.read(EE_RING_BASE + 2 * slot + 1));
    }
    Serial.print("  <- "); Serial.println(srcName[src]);
  }
  Serial.println("last messages sent (oldest first, s = seconds since that boot):");
  for (int k = 0; k < MSG_LEN; k++) {
    int a = EE_MSG_BASE + ((msgNext + k) % MSG_LEN) * MSG_SLOT;
    byte st = EEPROM.read(a + 1), d1 = EEPROM.read(a + 2), d2 = EEPROM.read(a + 3);
    uint16_t up; EEPROM.get(a + 4, up);
    if (st == 0xFF) continue;
    Serial.print("  "); Serial.print(up); Serial.print(" s  ");
    if (st == 0)                { Serial.print("BOOT flags 0x"); Serial.println(d1, HEX); }
    else if ((st & 0xF0) == 0xC0) { Serial.print("PC "); Serial.println(d1); }
    else                        { Serial.print("CC "); Serial.print(d1); Serial.print(" = "); Serial.println(d2); }
  }
  Serial.println("-----------");
}

// ------------ SUPPLY VOLTAGE ------------

// Measure VDD: ADC full scale = VDD, input = AC0's DAC reference (1.1 V * 255/256).
// VDD = Vref * 1023 / reading.  Accuracy is that of the internal 1.1 V (a few %).
// Works far above 5 V, so it shows overvoltage too.  Takes ~0.2 ms.
uint16_t measureVddMv() {
  VREF.CTRLA = (VREF.CTRLA & ~VREF_AC0REFSEL_gm) | VREF_AC0REFSEL_1V1_gc;
  VREF.CTRLB |= VREF_AC0REFEN_bm;
  AC0.DACREF = 255;
  AC0.MUXCTRLA = AC_MUXNEG_DACREF_gc;
  AC0.CTRLA |= AC_ENABLE_bm;

  byte ctrla = ADC0.CTRLA, ctrlc = ADC0.CTRLC, muxpos = ADC0.MUXPOS;
  ADC0.CTRLA  = 0;
  ADC0.CTRLC  = ADC_SAMPCAP_bm | ADC_REFSEL_VDDREF_gc | ADC_PRESC_DIV16_gc;
  ADC0.MUXPOS = ADC_MUXPOS_DACREF_gc;
  ADC0.CTRLA  = ADC_ENABLE_bm;
  delayMicroseconds(50);

  uint32_t sum = 0;
  for (int k = 0; k < 5; k++) {
    ADC0.COMMAND = ADC_STCONV_bm;
    while (!(ADC0.INTFLAGS & ADC_RESRDY_bm)) {}
    uint16_t r = ADC0.RES;           // reading clears the flag
    if (k > 0) sum += r;             // first result after switching is discarded
  }

  ADC0.CTRLA = 0;
  ADC0.MUXPOS = muxpos; ADC0.CTRLC = ctrlc; ADC0.CTRLA = ctrla;
  AC0.CTRLA &= ~AC_ENABLE_bm;

  if (sum == 0) return 0xFFFE;
  // 1100 mV * 255/256 = 1095.7 mV; 4 samples summed (fits in 32 bits)
  return (uint16_t)min(65000UL, (10957UL * 1023UL * 4UL) / (sum * 10UL));
}

// Chip (die) temperature in 0.1 degC from the internal sensor, using the
// factory calibration in SIGROW (datasheet formula).  Absolute accuracy is a
// few degC; 16 samples averaged.  ~1 ms.
int16_t measureTempDeci() {
  byte refa = VREF.CTRLA;
  VREF.CTRLA = (refa & ~VREF_ADC0REFSEL_gm) | VREF_ADC0REFSEL_1V1_gc;

  byte ctrla = ADC0.CTRLA, ctrlc = ADC0.CTRLC, ctrld = ADC0.CTRLD;
  byte muxpos = ADC0.MUXPOS, sampctrl = ADC0.SAMPCTRL;
  ADC0.CTRLA    = 0;
  ADC0.CTRLC    = ADC_SAMPCAP_bm | ADC_REFSEL_INTREF_gc | ADC_PRESC_DIV16_gc;
  ADC0.CTRLD    = ADC_INITDLY_DLY64_gc;   // >= 32 us settling (1 MHz ADC clock)
  ADC0.SAMPCTRL = 32;                     // >= 32 us sampling
  ADC0.MUXPOS   = ADC_MUXPOS_TEMPSENSE_gc;
  ADC0.CTRLA    = ADC_ENABLE_bm;
  delayMicroseconds(50);

  uint32_t sum = 0;
  for (int k = 0; k < 17; k++) {
    ADC0.COMMAND = ADC_STCONV_bm;
    while (!(ADC0.INTFLAGS & ADC_RESRDY_bm)) {}
    uint16_t r = ADC0.RES;
    if (k > 0) sum += r;                  // first result discarded, 16 kept
  }

  ADC0.CTRLA = 0;
  ADC0.MUXPOS = muxpos; ADC0.SAMPCTRL = sampctrl;
  ADC0.CTRLD = ctrld; ADC0.CTRLC = ctrlc; ADC0.CTRLA = ctrla;
  VREF.CTRLA = refa;

  int8_t  offset = (int8_t)SIGROW.TEMPSENSE1;
  uint8_t gain   = SIGROW.TEMPSENSE0;
  int32_t t = ((int32_t)sum - 16L * offset) * gain;  // Kelvin * 256 * 16
  t = (t * 10 + 2048) / 4096;                        // 0.1 K
  return (int16_t)(t - 2732);                        // 0.1 degC
}

void printDeci(int16_t v) {
  if (v < 0) { Serial.print('-'); v = -v; }
  Serial.print(v / 10); Serial.print('.'); Serial.print(v % 10);
}

void checkVdd() {
  lastVddCheck = millis();

  // Smooth over readings (time constant ~20 s) so sensor noise doesn't
  // push the stored peak up.
  int16_t t = measureTempDeci();
  tempNow = tempValid ? (int16_t)((3L * tempNow + t) / 4) : t;
  tempValid = true;
  if (tempNow < tempMin) tempMin = tempNow;
  if (tempNow > tempMax) tempMax = tempNow;
  byte tStored = EEPROM.read(EE_TMAX_ADDR);
  int16_t tEnc = constrain((tempNow + 5) / 10 + 40, 0, 254);   // whole degC + 40
  if (tStored == 0xFF || tEnc > (int16_t)tStored) EEPROM.update(EE_TMAX_ADDR, (byte)tEnc);

  vddNow = measureVddMv();
  if (vddNow < vddMin) vddMin = vddNow;
  if (vddNow > vddMax) vddMax = vddNow;
  uint16_t stored;
  EEPROM.get(EE_VDDMAX_ADDR, stored);
  if (stored == 0xFFFF) stored = 0;
  if (vddNow >= stored + 50) EEPROM.put(EE_VDDMAX_ADDR, vddNow);  // rare writes
}

// ------------ RESET DIAGNOSTICS ------------

// RSTCTRL.RSTFR (0x0040) on the ATmega4809. Bits: 0 power-on, 1 brown-out,
// 2 reset pin, 3 watchdog, 4 software, 5 UPDI. Write 1s to clear.
// Software reset: RSTCTRL.SWRR (0x0041) = 1, CCP-protected like the watchdog.
// Logged at next boot as an "other" reset with flags 0x10.  Both switches are
// still held then, so the boot code ignores them until released.
void softwareReset() {
  if (Serial) Serial.flush();
  __asm__ __volatile__(
    "out 0x34, %0" "\n\t"
    "sts 0x41, %1"
    :: "r"((uint8_t)0xD8), "r"((uint8_t)0x01) : "memory"
  );
  while (1) {}
}

byte readAndClearResetCause() {
  volatile uint8_t *rstfr = (volatile uint8_t *)0x0040;
  byte flags = *rstfr;
  *rstfr = flags;
  return flags;
}

// ------------ LED HELPER ------------

void setIdleLEDState() {
  digitalWrite(LED_A_PIN, HIGH);
  digitalWrite(LED_B_PIN, LOW);
}
