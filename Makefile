IMAGE ?= pulsetutor-stm32c0:lab1

.PHONY: image toolchain build clean

image:
	docker build -t $(IMAGE) docker

toolchain:
	docker image inspect "$(IMAGE)" >/dev/null 2>&1 || $(MAKE) image

build: toolchain
	docker run --rm -v "$(CURDIR):/workspace" -w /workspace \
		--user "$(shell id -u):$(shell id -g)" $(IMAGE) \
		make -C firmware all
	python3 tools/seed-lab3-flash.py firmware/build/firmware.hex firmware/build/wokwi-lab3.hex --records 0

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

ROUND_SOURCES = firmware/App/pt_round.c firmware/App/pt_inputs.c
JOURNAL_SOURCES = firmware/App/pt_journal.c

.PHONY: test-product sanitize-product
test: test-product
sanitize: sanitize-product

test-product:
	mkdir -p "$(HOST_BUILD)"
	$(HOST_CC) $(HOST_FLAGS) tests/test_round.c $(ROUND_SOURCES) -o "$(HOST_BUILD)/test_round"
	"$(HOST_BUILD)/test_round"
	$(HOST_CC) $(HOST_FLAGS) tests/test_journal.c $(JOURNAL_SOURCES) -o "$(HOST_BUILD)/test_journal"
	"$(HOST_BUILD)/test_journal"

sanitize-product:
	mkdir -p "$(HOST_BUILD)"
	$(HOST_CC) $(HOST_FLAGS) -fsanitize=address,undefined tests/test_round.c $(ROUND_SOURCES) -o "$(HOST_BUILD)/sanitize_round"
	"$(HOST_BUILD)/sanitize_round"
	$(HOST_CC) $(HOST_FLAGS) -fsanitize=address,undefined tests/test_journal.c $(JOURNAL_SOURCES) -o "$(HOST_BUILD)/sanitize_journal"
	"$(HOST_BUILD)/sanitize_journal"

.PHONY: build-lab4
build-lab4: toolchain
	docker run --rm -v "$(CURDIR):/workspace" -w /workspace \
		--user "$(shell id -u):$(shell id -g)" $(IMAGE) \
		make -C firmware BUILD_DIR=build/lab4 PT_RUNTIME=4 all

.PHONY: build-lab5-port
build-lab5-port: toolchain
	docker run --rm -v "$(CURDIR):/workspace" -w /workspace \
		--user "$(shell id -u):$(shell id -g)" $(IMAGE) \
		make -C firmware BUILD_DIR=build/lab5-port PT_RUNTIME=5 PT_PORT_PROBE=1 all

.PHONY: build-lab5
build-lab5: toolchain
	docker run --rm -v "$(CURDIR):/workspace" -w /workspace \
		--user "$(shell id -u):$(shell id -g)" $(IMAGE) \
		make -C firmware BUILD_DIR=build/lab5 PT_RUNTIME=5 all
