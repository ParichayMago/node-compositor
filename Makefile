CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags gtk+-3.0)
LDLIBS += $(shell pkg-config --libs gtk+-3.0) -lm

IMAGE ?= fixtures/still.png
GRAPH ?=

build/viewer: viewer/viewer.c
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)

.PHONY: run test clean

run: build/viewer
	build/viewer $(IMAGE) $(GRAPH)

test: build/viewer
	xvfb-run -a -s "-screen 0 1440x800x24" python3 tests/viewer_interaction.py

clean:
	rm -rf build
