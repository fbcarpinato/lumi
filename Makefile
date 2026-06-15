CC ?= cc
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

TARGET := lumi
SRC := lumi.c

CPPFLAGS ?=
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -pedantic
LDFLAGS ?=
LDLIBS ?= -pthread

.PHONY: all clean install uninstall test check format

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SRC) -o $(TARGET) $(LDFLAGS) $(LDLIBS)

test check: $(TARGET)
	sh tests/smoke.sh ./$(TARGET)

install: $(TARGET)
	install -d "$(DESTDIR)$(BINDIR)"
	install -m 755 $(TARGET) "$(DESTDIR)$(BINDIR)/lumi"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/lumi"

clean:
	rm -f $(TARGET)

format:
	clang-format -i $(SRC)
