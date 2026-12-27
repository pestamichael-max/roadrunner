# SPDX-License-Identifier: Apache-2.0
# Makefile -- builds, tests and installs Roadrunner.  Requires GNU make, a
# C++17 compiler and, for `make check' alone, Python 3.

CXX ?= g++
CXXFLAGS ?= -O2 -g
WARNINGS = -Wall -Wextra -Wpedantic -Wshadow
PYTHON ?= python3
INSTALL ?= install
prefix ?= /usr/local
bindir ?= $(prefix)/bin

OBJECTS = src/main.o src/export.o src/kernel.o src/sha256.o

.PHONY: all check check-sanitized install uninstall clean

all: roadrunner

roadrunner: $(OBJECTS)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ $(OBJECTS)

src/%.o: src/%.cc src/export.hh src/kernel.hh src/sha256.hh
	$(CXX) -std=c++17 $(WARNINGS) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<

check: roadrunner
	$(PYTHON) tests/check.py ./roadrunner

# The same tests, with undefined behaviour and bad accesses made fatal.
check-sanitized:
	$(CXX) -std=c++17 $(WARNINGS) -O1 -g -fsanitize=address,undefined \
	  -fno-sanitize-recover=all -o roadrunner-sanitized src/*.cc
	ulimit -s 65536 && $(PYTHON) tests/check.py ./roadrunner-sanitized

install: roadrunner
	$(INSTALL) -d $(DESTDIR)$(bindir)
	$(INSTALL) -m 755 roadrunner $(DESTDIR)$(bindir)/roadrunner

uninstall:
	rm -f $(DESTDIR)$(bindir)/roadrunner

clean:
	rm -f roadrunner roadrunner-sanitized $(OBJECTS)
