FQBN=arduino:megaavr:nona4809
PORT?=/dev/cu.usbmodem1101
SKETCH=firmware/midi_footswitch
# BODCFG fuse: brown-out detector on at 4.3 V (LVL=7, ACTIVE=enabled).
# Holds the chip in reset while the supply is too low for 16 MHz, instead of
# letting it run erratically. Written on every upload; harmless to repeat.
BODCFG=0xE4

clean:
	rm -rf build

build:
	arduino-cli compile --fqbn $(FQBN) $(SKETCH)

upload:
	arduino-cli upload -p $(PORT) --fqbn $(FQBN) \
		--upload-property "upload.extra_files=-Ufuse1:w:$(BODCFG):m" $(SKETCH)
