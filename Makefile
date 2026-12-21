export PATH := $(HOME)/.local/share/mise/shims:$(PATH)

# a clone of https://github.com/MegaTheLEGEND/Open-UV5R-Mini
FIRMWARE ?= ../Open-UV5R-Mini
FW_SRC   := $(FIRMWARE)/src
RADIO    := $(addprefix $(FW_SRC)/radio/,fskrx.c ax25.c afsk.c)

.PHONY: test test-orders pack clean

test: build/sim
	./build/sim 100 100

test-orders: build/sim
	for o in 0 1 2 3; do ./build/sim 100 100 $$o || exit 1; done

build/sim: test/sim.c test/bk4819_fsk.h src/aprs_rx.c src/aprs_rx.h $(RADIO)
	mkdir -p build
	$(CC) -std=gnu11 -O2 -Wall -Wextra -Wno-misleading-indentation -DREMOTE_ENABLE=1 \
		-I$(FW_SRC) -Isrc -Itest test/sim.c src/aprs_rx.c $(RADIO) -lm -o $@

pack:
	node tools/pack.mjs $(FIRMWARE)

clean:
	rm -rf build
