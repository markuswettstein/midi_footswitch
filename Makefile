FQBN=arduino:megaavr:nona4809
PORT?=/dev/cu.usbmodem1101
SKETCH=firmware/midi_footswitch

clean:
	rm -rf build

build:
	arduino-cli compile --fqbn $(FQBN) $(SKETCH)

upload:
	arduino-cli upload -p $(PORT) --fqbn $(FQBN) $(SKETCH)
