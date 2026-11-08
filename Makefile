FQBN=arduino:megaavr:nona4809
PORT?=/dev/cu.usbmodem1101
SKETCH=firmware/midi_footswitch

# BODCFG fuse: brown-out detector on at 4.3 V (LVL=7, ACTIVE=enabled).
# Holds the chip in reset while the supply is too low for 16 MHz, instead of
# letting it run erratically. Uploads don't touch this fuse, so it stays set;
# `make upload` rewrites it anyway so a replacement board gets it too.
BODCFG=0xE4
AVRDUDE_DIR=$(lastword $(wildcard $(HOME)/Library/Arduino15/packages/arduino/tools/avrdude/*))
AVRDUDE=$(AVRDUDE_DIR)/bin/avrdude -C$(AVRDUDE_DIR)/etc/avrdude.conf -patmega4809 -cjtag2updi -P$(PORT) -b115200

clean:
	rm -rf build

build:
	arduino-cli compile --fqbn $(FQBN) $(SKETCH)

upload:
	arduino-cli upload -p $(PORT) --fqbn $(FQBN) $(SKETCH)
	$(MAKE) fuses PORT=$(PORT)

# Print the diagnostic log (does not reset the board).
log:
	python3 tools/readlog.py $(PORT)

# Reset the stored voltage/temperature peaks to the current values.
clearpeaks:
	python3 tools/readlog.py $(PORT) c

# 1200 baud touch switches the Nano Every's USB bridge into UPDI mode.
fuses:
	stty -f $(PORT) 1200
	$(AVRDUDE) -q -Ufuse1:w:$(BODCFG):m -Ufuse1:r:-:h
