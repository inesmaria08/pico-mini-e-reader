# Makefile for easy RPI Pico FW compilation / flashing

BUILD_DIR=build
PROJECT=rp_pico_sd_example
PICO_W=

CMAKE_ARGS=-DCMAKE_EXPORT_COMPILE_COMMANDS=YES $(if $(PICO_W),-DPICO_BOARD=pico_w,)

# set to 1 to force reboot before flashing
FORCE = 

build:
	cmake -B "$(BUILD_DIR)" -GNinja && cmake --build "$(BUILD_DIR)" && \
	ln -sf "$(BUILD_DIR)/compile_commands.json" .

flash:
	picotool load $(if $(FORCE),-F) "$(BUILD_DIR)/$(PROJECT).elf"

picocom:
	picocom -q -b 115200 /dev/ttyACM0

clean:
	rm -rf "$(BUILD_DIR)"

.PHONY: build flash clean

