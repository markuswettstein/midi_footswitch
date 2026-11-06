#include <MIDI.h>
#include <EEPROM.h>

// ------------ PIN CONFIG ------------
const int SW1_PIN = 2;  // FS1
const int SW2_PIN = 3;  // FS2 (long: tuner toggle, short: tap tempo)
const int SW3_PIN = 4;  // FS3 (short: preset down, long: preset 1)
const int SW4_PIN = 5;  // FS4 (short: preset up,   long: preset 6)

const int LED_A_PIN = 6;  // LED 1
const int LED_B_PIN = 7;  // LED 2

// ------------ TIMING CONFIG ------------
const unsigned long DEBOUNCE_MS    = 20;   // debounce
const unsigned long LONG_PRESS_MS  = 800;  // long-press threshold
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

// Track current preset number (PC)
byte currentProgram = 0;  // 0–127

// Preset is saved to EEPROM so a reset doesn't lose track of it
const int  EE_MAGIC_ADDR = 0;
const int  EE_PROG_ADDR  = 1;
const byte EE_MAGIC      = 0xA5;
const int  EE_PWRCNT_ADDR  = 2;   // power-on boots (rig switched on, or power dropout)
const int  EE_RSTCNT_ADDR  = 3;   // all other resets (brown-out, watchdog, ...)
const int  EE_RSTLAST_ADDR = 4;   // RSTFR flags of the last "other" reset
const int  EE_PROGINV_ADDR = 5;   // ~program, detects a corrupted preset byte

// Use Serial1 for DIN MIDI
MIDI_CREATE_INSTANCE(HardwareSerial, Serial1, MIDI);

// ------------ FORWARD DECLARATIONS ------------
void onShortPress(int i);
void onLongPress(int i);
void presetUp();
void presetDown();
void jumpToPreset(byte p);
void toggleTuner();
void setIdleLEDState();
void saveProgram();
byte readAndClearResetCause();
void enableWatchdog();


void setup() {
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
    // Fresh EEPROM: start counters at 0
    EEPROM.update(EE_PWRCNT_ADDR, 0);
    EEPROM.update(EE_RSTCNT_ADDR, 0);
    EEPROM.update(EE_RSTLAST_ADDR, 0);
    saveProgram();
  }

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
  // missing bytes; a complete new message clears that.  The message must not
  // change anything, so send FS1's CC with FS1's real state.  This is the value
  // the Stomp should already have, and it also releases the effect if FS1 was
  // let go while the board was down.
  MIDI.sendControlChange(SPECIAL_CC, lastStableState[0] ? 127 : 0, MIDI_CHANNEL);

  // Log the reset for later inspection over USB (no effect on playing).
  byte cntAddr = (resetCause & 0x01) ? EE_PWRCNT_ADDR : EE_RSTCNT_ADDR;
  byte cnt = EEPROM.read(cntAddr);
  if (cnt < 255) EEPROM.update(cntAddr, cnt + 1);
  if (!(resetCause & 0x01)) EEPROM.update(EE_RSTLAST_ADDR, resetCause);

  Serial.begin(115200);
  if (Serial) {
    Serial.print("midi_footswitch ready, reset cause flags 0x");
    Serial.print(resetCause, HEX);
    Serial.print(", preset ");
    Serial.print(currentProgram);
    Serial.print(", power-ons ");
    Serial.print(EEPROM.read(EE_PWRCNT_ADDR));
    Serial.print(", other resets ");
    Serial.print(EEPROM.read(EE_RSTCNT_ADDR));
    Serial.print(" (last flags 0x");
    Serial.print(EEPROM.read(EE_RSTLAST_ADDR), HEX);
    Serial.println(")");
  }
}


void loop() {
  __asm__ __volatile__("wdr");  // pet the watchdog

  // No MIDI.read(): RX is unconnected and nothing is received.

  unsigned long now = millis();
  anyPressed = false;

  for (int i = 0; i < NUM_SW; i++) {
    bool rawPressed = (digitalRead(swPins[i]) == LOW);

    if (rawPressed != lastRawState[i]) {
      lastDebounceTime[i] = now;
      lastRawState[i]     = rawPressed;
    }

    if ((now - lastDebounceTime[i]) > DEBOUNCE_MS) {
      if (rawPressed != lastStableState[i]) {
        lastStableState[i] = rawPressed;

        // -------- FS1: MOMENTARY CC + LED BEHAVIOUR --------
        if (i == 0) {
          if (rawPressed) {
            MIDI.sendControlChange(SPECIAL_CC, 127, MIDI_CHANNEL);
            if (Serial) Serial.println("FS1 press -> SPECIAL_CC 127");
            digitalWrite(LED_A_PIN, HIGH);
            digitalWrite(LED_B_PIN, HIGH);
            lastEventTime = now;  // prevent idle-reset from clobbering orange this same pass
          } else {
            MIDI.sendControlChange(SPECIAL_CC, 0, MIDI_CHANNEL);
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

  if (!anyPressed && (now - lastEventTime >= LED_IDLE_DELAY)) {
    setIdleLEDState();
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
    MIDI.sendControlChange(TAP_TEMPO_CC, 127, MIDI_CHANNEL);
  } else if (i == 2) {
    presetDown();
  } else if (i == 3) {
    presetUp();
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
    jumpToPreset(0);
  } else if (i == 3) {
    jumpToPreset(5);
  }
}

// ------------ MIDI HELPERS ------------

void presetUp() {
  if (currentProgram < 127) currentProgram++;
  if (Serial) { Serial.print("Preset UP -> "); Serial.println(currentProgram); }
  MIDI.sendProgramChange(currentProgram, MIDI_CHANNEL);
  saveProgram();
}

void presetDown() {
  if (currentProgram > 0) currentProgram--;
  if (Serial) { Serial.print("Preset DOWN -> "); Serial.println(currentProgram); }
  MIDI.sendProgramChange(currentProgram, MIDI_CHANNEL);
  saveProgram();
}

void jumpToPreset(byte p) {
  if (p > 127) p = 127;
  currentProgram = p;
  if (Serial) { Serial.print("Jump to preset -> "); Serial.println(currentProgram); }
  MIDI.sendProgramChange(currentProgram, MIDI_CHANNEL);
  saveProgram();
}

void toggleTuner() {
  tunerOn    = !tunerOn;
  byte val   = tunerOn ? TUNER_ON_VAL : TUNER_OFF_VAL;
  if (Serial) { Serial.print("Tuner "); Serial.println(tunerOn ? "ON" : "OFF"); }
  MIDI.sendControlChange(TUNER_CC, val, MIDI_CHANNEL);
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

// ------------ RESET DIAGNOSTICS ------------

// RSTCTRL.RSTFR (0x0040) on the ATmega4809. Bits: 0 power-on, 1 brown-out,
// 2 reset pin, 3 watchdog, 4 software, 5 UPDI. Write 1s to clear.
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
