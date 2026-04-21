# Set FQBN to match your board:
#   arduino:avr:leonardo         Arduino Leonardo (default)
#   sparkfun:avr:promicro        SparkFun Pro Micro
FQBN=arduino:avr:leonardo
PORT?=/dev/cu.usbmodem1101
SKETCH=firmware/midi_footswitch

clean:
	rm -rf build

build:
	arduino-cli compile --fqbn $(FQBN) $(SKETCH)

upload:
	arduino-cli upload -p $(PORT) --fqbn $(FQBN) $(SKETCH)
