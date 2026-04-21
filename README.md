# midi_footswitch

Firmware for a 4-switch MIDI footswitch controller (ATmega32U4) targeting the HX Stomp.

## Build / Upload
- `make build`
- `make upload PORT=/dev/cu.usbmodemXXXX`

## Notes
- MCU: ATmega32U4 (Arduino Pro Micro / Leonardo)
- MIDI OUT: DIN on Serial1 (31250 baud)
- Debug: USB Serial (115200 baud) — only active when USB host is connected
- Switches: active-low with internal pull-ups, pins 2–5
- LEDs: pins 6–7
