CC      ?= cc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=c99 -D_FILE_OFFSET_BITS=64 -D_DEFAULT_SOURCE -Wall -Wextra
PREFIX  ?= /usr/local

SRC = src/main.c src/cue.c src/info.c src/cdtext.c src/ecc.c src/md5.c
OBJ = $(SRC:.c=.o)

openddp: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(LDFLAGS)

src/%.o: src/%.c src/openddp.h src/cdtext.h src/ecc.h src/md5.h
	$(CC) $(CFLAGS) -c -o $@ $<

test: openddp
	sh tests/run.sh

install: openddp
	install -D -m 755 openddp $(DESTDIR)$(PREFIX)/bin/openddp

clean:
	rm -f $(OBJ) openddp
	rm -rf tests/out

.PHONY: test install clean
