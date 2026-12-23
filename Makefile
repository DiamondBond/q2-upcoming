# Upcoming for the Shanling Q2. `make` builds the card app into dist/.upcoming/ and
# dist/upcoming.zip (needs the Q2 sysroot and rootfs, see README). `make check` runs the host checks under
# ASan and UBSan.
SYSROOT ?= $(HOME)/.cache/q2/sysroot
ROOTFS ?= $(lastword $(sort $(wildcard $(HOME)/git/q2/q2-pod/dist/release-*/build/rootfs.squashfs)))
SQLITE_H ?= /usr/include/sqlite3.h
TAGLIB_H ?= /usr/include/taglib/tag_c.h
DEVLIBDIR = build/rootfs/usr/lib
DEVLIBS = libsqlite3.so.0 libtag_c.so.2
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

$(DEVLIBS:%=$(DEVLIBDIR)/%) &:
	@test -f "$(ROOTFS)" || { echo "Set ROOTFS to a Q2 Pod build's rootfs.squashfs"; exit 1; }
	unsquashfs -q -f -d build/rootfs "$(ROOTFS)" usr/lib/libsqlite3.so.0 usr/lib/libsqlite3.so.0.8.6 \
	    usr/lib/libtag_c.so.2 usr/lib/libtag_c.so.2.0.1 >/dev/null

build/q2/sqlite3.h: $(SQLITE_H)
	@mkdir -p build/q2
	cp $< $@
build/q2/taglib/tag_c.h: $(TAGLIB_H)
	@mkdir -p $(@D)
	cp $< $@
build/q2/upcoming.o: build/q2/sqlite3.h build/q2/taglib/tag_c.h
build/q2/%.o: src/%.c VERSION
	@mkdir -p build/q2
	$(CC_Q2) $(CFLAGS) -Ibuild/q2 -c $< -o $@
# The Q2's SQLite has no SONAME. Link by name so the loader never gets a build path.
$(DIST)/q2-upcoming: build/q2/upcoming.o build/q2/crt-q2.o $(DEVLIBS:%=$(DEVLIBDIR)/%)
	@mkdir -p $(DIST)
	ld.lld $(LDFLAGS_Q2) -o $@ $(filter %.o,$^) $(SYSROOT)/lib/libc.so.6 -L$(DEVLIBDIR) $(DEVLIBS:%=-l:%) \
	    --no-as-needed $(SYSROOT)/lib/ld-linux-mipsn8.so.1
$(FILES:%=$(DIST)/%): $(DIST)/%: %
	@mkdir -p $(DIST)
	cp $< $@
dist/upcoming.zip: $(DIST)/q2-upcoming $(FILES:%=$(DIST)/%)
	chmod 755 $(DIST)/run $(DIST)/q2-upcoming
	cd dist && rm -f upcoming.zip && zip -qX upcoming.zip .upcoming/q2-upcoming $(FILES:%=.upcoming/%)
	@ls -l $@

build/host/check: tests/check.c src/upcoming.c VERSION
	@mkdir -p build/host
	cc $(HOST_CFLAGS) -o $@ tests/check.c -lsqlite3 -ltag_c
check: build/host/check
	sh -n run
	./build/host/check

clean:
	rm -rf build dist
.PHONY: all check clean
