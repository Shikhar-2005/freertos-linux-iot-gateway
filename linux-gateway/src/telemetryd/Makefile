# Built by Buildroot with the cross-compiler in $(CC); also builds natively with plain `make`.
CFLAGS ?= -O2
CFLAGS += -Wall -Wextra
LDLIBS += -lmosquitto -lsqlite3

telemetryd: telemetryd.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $< $(LDLIBS)

clean:
	rm -f telemetryd

.PHONY: clean
