# Troubleshooting log

## Symptoms (up to 2026-11-08)

- The HX Stomp sometimes jumped to preset 0 (01A) on its own, once after hours with the rig idle.
- The setup sometimes got stuck: the Stomp no longer reacted to the footswitch. Power-cycling only the footswitch fixed it. This also happened before any of the changes below.

## Rehearsal 2026-12-01

- FS3/FS4 jumped after the Stomp's knob had changed the preset: the box counted presets itself. Fixed with CC 72 (see table below).
- The Stomp stopped reacting to MIDI. The box's LEDs still reacted to presses, the Stomp's own controls probably still worked, and restarting only the Stomp fixed it. So the Stomp's MIDI input hung, not the box. Unknown which message came last; the box now logs its last 16 messages to find out next time.
- Log read 2026-12-02 (counters last cleared 2026-11-08): **12 resets other than power-on, the last one a brown-out (0x02)**; 14 power-ons (rehearsals plus one manual power cycle after the hang); FS3 long fired 2 times, the last within a minute of a boot; VDD peak 5.42 V; chip max 34 °C; glitches FS1 2, FS4 1. The last 8 preset changes were ordinary up/down steps (PC 24–28). So the supply still dips below 4.3 V now and then, even at the 6 V setting. A brown-out can cut a MIDI byte in half on the way out, which is one way the Stomp's parser could end up stuck. Moving the supply to VIN is now the priority.
- Flashed CC 72 preset stepping and the message log the same day; counters cleared afterwards.

## Root cause: overvoltage (confirmed 2026-11-08)

The 9 V adapter fed the Nano Every's **USB port** (half USB cable) through an RGP10M rectifier. The USB input isn't regulated, so the chip's supply sat at about 8 V.

- Measured with the firmware's VDD logger: **7.89 V**. The ATmega4809's absolute maximum is 6 V.
- A chip run above its maximum is prone to latch-up and lockups that only a power cycle clears. That fits the stuck states, a restart loop that survived unplugging, and the cut-off EEPROM writes found in the log.

**Current fix:** adapter set to **6 V**, which measures **5.21 V** on the chip, inside the normal range. Do not use the 5 V setting: about 4.2 V after the diode is below the 4.3 V brown-out limit, and the board keeps resetting.

**Better fix (to do):** feed 9 V through the RGP10M into **VIN** (7–21 V) instead of the USB port. The board's regulator then makes 5 V, and a wrong adapter setting can't damage the chip.

**If it freezes again:** the board may be damaged from months at about 8 V. Replace the Nano Every; `make upload` sets everything up.

## Hardware state

- Enclosure and switch housings connected to GND (Dec 3, 2025). A hum when touching the box disappeared.
- 200 Ω in series on the switch lines, exposed pins insulated, Nano mechanically secured (Dec 3, 2025).
- MIDI OUT wired to spec: +5 V → 220 Ω → pin 4, TX (D1) → 220 Ω → pin 5, GND → pin 2 (shield).

## Firmware findings and changes

| Finding | Change |
|---|---|
| On every startup the firmware sent PC 0, identical to an FS3 long press. A reset looked like an FS3 long press. | No program change at startup. |
| The MIDI library forwarded everything from the unconnected RX pin to TX by default, so noise could reach the Stomp as MIDI. | Forwarding off; RX is no longer read. |
| A switch held through a reset fired again after boot. Holding FS3 fired a long press (PC 0) 800 ms later. | Switches held at boot are ignored until released. |
| After a PC the Stomp stays in "program change mode" (running status), so a single stray byte (likely `0x00`) would mean PC 0. | A dummy CC 102 (value 0) follows every PC. **CC 102 must stay unassigned on the Stomp.** |
| An empty SysEx after every message was tried as an extra safeguard. | Removed: not needed next to CC 102, and fewer messages are safer. |
| The 2 s watchdog was slow to recover. | Watchdog at about 250 ms, enabled first in setup. |
| Brown-out detection was off. | BODCFG fuse = `0xE4` (4.3 V). |
| Fuse writes passed through `arduino-cli upload` silently don't apply. | `make upload` runs a separate `make fuses` step with avrdude; the result is read back. |
| A restart without unplugging was needed. | Hold **FS3 + FS4 for 2 s** to restart. It only works again after both are released, because holding through the restart used to loop 26 times in 1.8 s. |
| FS3/FS4 short kept their own preset counter and sent absolute PCs, so after turning the Stomp's knob the next press jumped (Dec 2026). | Short presses send CC 72 (0 = previous, 127 = next; direction verified 2026-12-02); the Stomp steps from its active preset. Long presses still send fixed PCs. |

## Diagnostics

`make log PORT=/dev/cu.usbmodemXXXX` prints the log over USB. **Opening the serial port restarts the board** (the USB bridge does a UPDI reset), so "since boot" and uptime values start over at each read. Everything stored in EEPROM survives. `make clearpeaks PORT=...` resets the voltage and temperature peaks and the other-reset counter, for example before a rehearsal.

- last 8 preset changes, with the switch and press type behind each
- last 16 MIDI messages sent and boots, each with seconds since boot (to see what preceded a Stomp hang)
- FS3 long count, uptime and idle time at the last one
- per-switch glitch counts (short LOW pulses rejected by the debounce)
- power-on count and other resets (last cause flags: `0x02` brown-out, `0x08` watchdog, `0x10` FS3+FS4 restart). Programming and log reads (`0x20` only) aren't counted.
- supply voltage: now, min/max since boot, peak ever, at last boot (measured every 5 s; peak written when it rises by 50 mV)
- chip temperature: now, min/max since boot, peak ever (measured every 5 s, smoothed; peak written when it rises by 1 °C). Absolute accuracy only a few °C; changes are reliable to a few tenths. Use it to see whether the chip heats up over a rehearsal.

EEPROM wear: rated for about 100,000 writes per byte. The current-preset byte is written at every preset change, which lasts about 5 years at 200 changes per rehearsal, two rehearsals a week.

**Temporary:** FS3 long sends **PC 1** instead of PC 0. A stray jump to PC 1 means FS3 long fired; PC 0 means something else sent it. Switch back to PC 0 (`FS3_LONG_PRESET`) once things have been stable for a while.

## If it gets stuck again

1. Check whether the footswitch LEDs still react to presses.
2. Try FS3 + FS4 for 2 s. If that fixes it, the chip's state was upset. If only unplugging fixes it, it's hardware (latch-up).
3. If it loops even after unplugging: connect it to the laptop **without re-flashing**, so the flash can be compared with the build.
4. Read `make log`.

## Tooling notes

- Board: Arduino Nano Every (ATmega4809), FQBN `arduino:megaavr:nona4809`.
- The 1200 baud "touch" (`stty -f PORT 1200`) puts the onboard USB bridge into programming (UPDI) mode for avrdude.
- Writing EEPROM over UPDI with avrdude 6.3 (`jtag2updi`) times out; reading works.
- avrdude 6.3 truncates `-U` file names at a dot; use file names without one.
- Fuse 8 (`BOOTEND`) reads `0xFF` although uploads try to write `0x00`; the board runs normally with it.
