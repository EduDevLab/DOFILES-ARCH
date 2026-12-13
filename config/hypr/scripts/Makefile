# ==============================================================================
# Native C / C++20 Build System for Hyprland Dotfiles Scripts
# - wal-video stays in pure C (wal-video.c)
# - All desktop tools & Dynamic Island compile to stripped native C++20 binaries
# ==============================================================================

CC       ?= gcc
CXX      ?= g++
CFLAGS   ?= -O2 -DNDEBUG -s -Wall -Wextra
CXXFLAGS ?= -std=c++20 -O3 -flto -DNDEBUG -s -Wall -Wextra -Wno-unused-parameter -pthread

PKG_CONFIG ?= pkg-config

GTK_LAYER_CFLAGS := $(shell $(PKG_CONFIG) --cflags gtk-layer-shell-0 gtk+-3.0)
GTK_LAYER_LIBS   := $(shell $(PKG_CONFIG) --libs gtk-layer-shell-0 gtk+-3.0)
CURL_SSL_CFLAGS  := $(shell $(PKG_CONFIG) --cflags libcurl openssl)
CURL_SSL_LIBS    := $(shell $(PKG_CONFIG) --libs libcurl openssl)

CPP_BINS := keybinds pomodoro hypr-displays palette_gen dotfiles-settings island
ALL_BINS := wal-video $(CPP_BINS)

.PHONY: all clean

all: $(ALL_BINS)

# Wallpaper video daemon (pure C - preserved as requested)
wal-video: wal-video.c
	$(CC) $(CFLAGS) $< -o $@ $(GTK_LAYER_CFLAGS) $(GTK_LAYER_LIBS)

keybinds: src/keybinds.cpp src/common.hpp
	$(CXX) $(CXXFLAGS) $< -o $@

pomodoro: src/pomodoro.cpp src/common.hpp
	$(CXX) $(CXXFLAGS) $< -o $@

hypr-displays: src/hypr-displays.cpp src/common.hpp src/monitors.hpp
	$(CXX) $(CXXFLAGS) $< -o $@

palette_gen: src/palette_gen.cpp src/common.hpp
	$(CXX) $(CXXFLAGS) $< -o $@

dotfiles-settings: src/dotfiles-settings.cpp src/common.hpp src/monitors.hpp
	$(CXX) $(CXXFLAGS) $< -o $@

island: src/island.cpp src/common.hpp src/localsend_proto.hpp
	$(CXX) $(CXXFLAGS) $< -o $@ $(GTK_LAYER_CFLAGS) $(CURL_SSL_CFLAGS) $(GTK_LAYER_LIBS) $(CURL_SSL_LIBS)

clean:
	rm -f $(ALL_BINS)
