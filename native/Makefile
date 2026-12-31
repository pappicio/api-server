# Host: make test
# Creator 5 MIPS: native/build-mipsel.sh
CC ?= cc
CFLAGS ?= -Os -Wall -Wextra -Werror -std=c99
LDFLAGS ?= -pthread -lcrypt -lm
SRC = src/main.c src/routes.c src/config.c src/moonraker.c src/sync.c src/dashboard.c src/plugins.c src/jobs.c src/inject.c src/bridge.c src/commands.c src/auth.c src/setup.c src/machine.c src/happypage.c src/happyscreen.c src/names.c src/json.c src/util.c
.PHONY: all host mipsel test clean
all: host
host: build/api-server-native
build/api-server-native: $(SRC) src/api.h
	mkdir -p build
	$(CC) $(CFLAGS) -DOC_API_TESTING $(SRC) -o $@ $(LDFLAGS)
mipsel:
	./build-mipsel.sh
test: host
	sh ./tests/test-host.sh && sh ./tests/test-jobs.sh && sh ./tests/test-commands.sh && sh ./tests/test-catalog.sh && python3 -B ./tests/test_machine.py
clean:
	rm -f build/api-server-native build/api-server-native-mipsel build/api-server-native-asan
