# QEmacs s7 Scheme bridge plugin
#
# Build:   make -C plugins/s7            (or: make s7-plugin)
# Install: make -C plugins/s7 install    (or: make install-s7-plugin)
#
# vendor/s7.o is cached separately so that touching a glue file only
# rebuilds that file (well under 2s).

QEMACS_PATH = ../..

TARGET      = s7bridge.so
VENDOR_OBJ  = vendor/s7.o
OBJS        = qe_s7.o qe_s7_cmd.o qe_s7_prim.o qe_s7_hooks.o qe_s7_repl.o

CC          ?= cc
# vendored s7.c is a single 4.2MB translation unit: -O1 builds it twice as
# fast as -O2 (`make S7_OPT=-O1`).
S7_OPT      ?= -O2
CFLAGS      = -O2 -Wall -Wextra -Wno-unused-parameter -fPIC -DQE_MODULE \
              -I$(QEMACS_PATH) -Ivendor -I.
S7_CFLAGS   = $(S7_OPT) -fPIC -DWITH_MAIN=0 -DWITH_GMP=0 \
              -DDISABLE_DEPRECATED=1
LDFLAGS     = -shared
LIBS        = -lm -ldl

all: $(TARGET)

$(VENDOR_OBJ): vendor/s7.c vendor/s7.h
	$(CC) $(S7_CFLAGS) -c -o $@ $<

%.o: %.c qe_s7_internal.h $(QEMACS_PATH)/qe.h
	$(CC) $(CFLAGS) -c -o $@ $<

$(TARGET): $(OBJS) $(VENDOR_OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(VENDOR_OBJ) $(LIBS)

install: $(TARGET)
	install -d $(HOME)/.qe
	install -s -m 644 $(TARGET) $(HOME)/.qe/$(TARGET)
	install -m 644 lib/qe-core.scm $(HOME)/.qe/qe-core.scm

clean:
	rm -f $(OBJS) $(TARGET)

distclean: clean
	rm -f $(VENDOR_OBJ)

.PHONY: all install clean distclean
