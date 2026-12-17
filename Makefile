CXX ?= g++
PKG_CONFIG ?= pkg-config
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra
PKG_CFLAGS := $(shell $(PKG_CONFIG) --cflags gtk+-3.0)
PKG_LIBS := $(shell $(PKG_CONFIG) --libs gtk+-3.0)
LDLIBS := $(PKG_LIBS) -ldl

SRCS := $(wildcard src/*.cpp)
OBJS := $(patsubst src/%.cpp,build/obj/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)
TARGET := build/waybar-utils

PREFIX ?= $(HOME)/.local
DESTDIR ?=

all: $(TARGET)

build/obj/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(PKG_CFLAGS) -MMD -MP -c $< -o $@

$(TARGET): $(OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDLIBS)

install: $(TARGET)
	install -Dm755 $(TARGET) $(DESTDIR)$(PREFIX)/bin/waybar-utils

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/waybar-utils

clean:
	rm -rf build

-include $(DEPS)

.PHONY: all install uninstall clean
