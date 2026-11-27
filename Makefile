IMAGE ?= pulsetutor-stm32c0:lab1

.PHONY: image build clean

image:
	docker build -t $(IMAGE) docker

build: image
	docker run --rm -v "$(CURDIR):/workspace" -w /workspace \
		--user "$(shell id -u):$(shell id -g)" $(IMAGE) \
		make -C firmware all

clean:
	$(MAKE) -C firmware clean

HOST_CC ?= cc
HOST_BUILD = firmware/build/host
HOST_FLAGS = -std=c11 -Wall -Wextra -Werror -g -Ifirmware/App -Ifirmware/Devices
HOST_SOURCES = tests/test_inputs.c firmware/App/pt_inputs.c firmware/Devices/pt_imu.c

.PHONY: test sanitize check-layers
check-layers:
	python3 tests/check_layers.py

test: check-layers
	mkdir -p "$(HOST_BUILD)"
	$(HOST_CC) $(HOST_FLAGS) $(HOST_SOURCES) -o "$(HOST_BUILD)/test_inputs"
	"$(HOST_BUILD)/test_inputs"

sanitize: check-layers
	mkdir -p "$(HOST_BUILD)"
	$(HOST_CC) $(HOST_FLAGS) -fsanitize=address,undefined $(HOST_SOURCES) -o "$(HOST_BUILD)/test_sanitize"
	"$(HOST_BUILD)/test_sanitize"
