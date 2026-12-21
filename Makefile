CC      ?= cc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu11 -Wall -Wextra
LDLIBS  += -lz
PREFIX  ?= /usr/local

SRC := $(wildcard src/*.c)
OBJ := $(SRC:src/%.c=build/%.o)

all: gitgud

gitgud: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

build/%.o: src/%.c src/gitgud.h | build
	$(CC) $(CFLAGS) -c -o $@ $<

build:
	mkdir -p build

test: gitgud
	./tests/run.sh

install: gitgud
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 gitgud $(DESTDIR)$(PREFIX)/bin/gitgud

clean:
	rm -rf build gitgud

.PHONY: all test install clean
