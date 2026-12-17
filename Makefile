# Upcoming for the Shanling Q2. `make` builds the card app into dist/.upcoming/ and
# dist/upcoming.zip (needs the Q2 sysroot, see README); `make check` runs the host checks under
# ASan and UBSan.
SYSROOT ?= $(HOME)/.cache/q2/sysroot
VERSION := $(shell cat VERSION)
CC_Q2 = clang -D_GNU_SOURCE --target=mipsel-linux-gnu --sysroot=$(SYSROOT) -march=mips32r2 -mabi=32 -mfp64 -mnan=2008 -mabs=2008
CFLAGS = -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -fno-strict-aliasing -DVERSION='"$(VERSION)"'
LDFLAGS_Q2 = -m elf32ltsmip -e __start --dynamic-linker /lib/ld-linux-mipsn8.so.1 --image-base=0x400000 -z noexecstack \
             --hash-style=sysv --build-id=none -s
HOST_CFLAGS = -std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter -D_GNU_SOURCE -fsanitize=address,undefined \
              -fno-sanitize-recover=all -DVERSION='"$(VERSION)"'
DIST = dist/.upcoming
FILES = q2app run pane.png

all: dist/upcoming.zip

build/q2/%.o: src/%.c VERSION
	@mkdir -p build/q2
	$(CC_Q2) $(CFLAGS) -c $< -o $@
$(DIST)/q2-upcoming: build/q2/upcoming.o build/q2/crt-q2.o
	@mkdir -p $(DIST)
	ld.lld $(LDFLAGS_Q2) -o $@ $^ $(SYSROOT)/lib/libc.so.6 --no-as-needed $(SYSROOT)/lib/ld-linux-mipsn8.so.1
$(FILES:%=$(DIST)/%): $(DIST)/%: %
	@mkdir -p $(DIST)
	cp $< $@
dist/upcoming.zip: $(DIST)/q2-upcoming $(FILES:%=$(DIST)/%)
	chmod 755 $(DIST)/run $(DIST)/q2-upcoming
	cd dist && rm -f upcoming.zip && zip -qX upcoming.zip .upcoming/q2-upcoming $(FILES:%=.upcoming/%)
	@ls -l $@

build/host/check: tests/check.c src/upcoming.c VERSION
	@mkdir -p build/host
	cc $(HOST_CFLAGS) -o $@ tests/check.c
check: build/host/check
	sh -n run
	./build/host/check

clean:
	rm -rf build dist
.PHONY: all check clean
