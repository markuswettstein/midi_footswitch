# midi_footswitch

Firmware for a 4-switch DIN-MIDI footswitch for the Line 6 HX Stomp, on an Arduino Nano Every (ATmega4809).

## Switches

| Switch | Short press | Long press (800 ms) |
|---|---|---|
| FS1 | CC 20 momentary (127 on press, 0 on release) | — |
| FS2 | Tap tempo (CC 64) | Tuner toggle (CC 68) |
| FS3 | Preset down (CC 72, value 0) | PC 1 (temporary, normally PC 0; see LOG.md) |
| FS4 | Preset up (CC 72, value 127) | PC 5 |
| FS3 + FS4, 2 s | Restart the footswitch | |

Preset up/down uses the Stomp's own next/previous preset command (CC 72, HX firmware 3.10 or later), so it steps from the preset that is active, even one picked with the knob.

Every program change is followed by a dummy CC 102, so CC 102 must stay unassigned on the Stomp.

## Power

The board's USB port takes 5 V only. **Supply above about 6 V must go to VIN (7–21 V).** Feeding 9 V into the USB port put about 8 V on the chip; see LOG.md.

## Build / Upload

- `make build`
- `make upload PORT=/dev/cu.usbmodemXXXX`: flashes the firmware, then sets the brown-out fuse
- `make fuses PORT=...`: brown-out fuse only
- `make log PORT=...`: prints the diagnostic log (opening the port restarts the board; stored values survive)
- `make clearpeaks PORT=...`: resets the stored voltage/temperature peaks and the other-reset counter

## Notes

- MIDI OUT: DIN on Serial1 (31250 baud), TX = D1
- Debug: USB Serial (115200 baud)
- Switches: active-low with internal pull-ups, pins 2–5
- LEDs: pins 6–7
- Troubleshooting history and diagnostics: LOG.md
