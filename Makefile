CXX ?= g++
PKG_CONFIG ?= pkg-config
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra
PKG_CFLAGS := $(shell $(PKG_CONFIG) --cflags gtk+-3.0)
PKG_LIBS := $(shell $(PKG_CONFIG) --libs gtk+-3.0)
LDLIBS := $(PKG_LIBS) -ldl -pthread

SRCS := $(wildcard src/*.cpp)
OBJS := $(patsubst src/%.cpp,build/obj/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)
TARGET := build/waybar-utils

TEST_CORE := build/test_core
TEST_CALENDAR := build/test_calendar_logic
TEST_BINS := $(TEST_CORE) $(TEST_CALENDAR)

PREFIX ?= $(HOME)/.local
DESTDIR ?=

all: $(TARGET)

build/obj/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(PKG_CFLAGS) -MMD -MP -c $< -o $@

$(TARGET): $(OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDLIBS)

$(TEST_CORE): tests/test_core.cpp build/obj/json.o build/obj/util.o build/obj/i18n.o
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(PKG_CFLAGS) -Isrc $^ -o $@ $(LDLIBS)

$(TEST_CALENDAR): tests/test_calendar_logic.cpp build/obj/json.o build/obj/util.o build/obj/i18n.o build/obj/ui.o
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(PKG_CFLAGS) -Isrc tests/test_calendar_logic.cpp build/obj/json.o build/obj/util.o build/obj/i18n.o build/obj/ui.o -o $@ $(LDLIBS)

test: $(TEST_BINS)
	./$(TEST_CORE)
	./$(TEST_CALENDAR)

install: $(TARGET)
	install -Dm755 $(TARGET) $(DESTDIR)$(PREFIX)/bin/waybar-utils

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/waybar-utils

clean:
	rm -rf build

-include $(DEPS)

.PHONY: all test install uninstall clean
