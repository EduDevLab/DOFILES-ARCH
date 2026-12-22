# ==============================================================================
# Native C++20 Build System for Hyprland Dotfiles Scripts
# - wal-video: Pure Wayland (wl_shm + layer-shell + viewporter) + In-process LibAV
# - All desktop tools & Dynamic Island compile to stripped native C++20 binaries
# ==============================================================================

CXX      ?= g++
CXXFLAGS ?= -std=c++20 -O3 -flto -DNDEBUG -s -Wall -Wextra -Wno-unused-parameter -pthread

PKG_CONFIG ?= pkg-config

WAYLAND_AV_CFLAGS := $(shell $(PKG_CONFIG) --cflags wayland-client libavformat libavcodec libswscale libavutil)
WAYLAND_AV_LIBS   := $(shell $(PKG_CONFIG) --libs wayland-client libavformat libavcodec libswscale libavutil)
GTK_LAYER_CFLAGS  := $(shell $(PKG_CONFIG) --cflags gtk-layer-shell-0 gtk+-3.0)
GTK_LAYER_LIBS    := $(shell $(PKG_CONFIG) --libs gtk-layer-shell-0 gtk+-3.0)
CURL_SSL_CFLAGS   := $(shell $(PKG_CONFIG) --cflags libcurl openssl)
CURL_SSL_LIBS     := $(shell $(PKG_CONFIG) --libs libcurl openssl)

CPP_BINS := keybinds pomodoro hypr-displays palette_gen dotfiles-settings power-mode island
ALL_BINS := wal-video $(CPP_BINS)

.PHONY: all clean

all: $(ALL_BINS)

# Ultra-lightweight native Wayland + LibAV media wallpaper daemon (C++20)
wal-video: wal-video.cpp
	$(CXX) $(CXXFLAGS) $< -o $@ $(WAYLAND_AV_CFLAGS) $(WAYLAND_AV_LIBS) -lm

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

power-mode: src/power-mode.cpp src/common.hpp
	$(CXX) $(CXXFLAGS) $< -o $@

ISLAND_SRCS := $(wildcard src/island/*.cpp)
ISLAND_HDRS := $(wildcard src/island/*.hpp)

island: $(ISLAND_SRCS) $(ISLAND_HDRS) src/common.hpp src/localsend_proto.hpp
	$(CXX) $(CXXFLAGS) -Isrc/island $(ISLAND_SRCS) -o $@ $(GTK_LAYER_CFLAGS) $(CURL_SSL_CFLAGS) $(GTK_LAYER_LIBS) $(CURL_SSL_LIBS)

clean:
	rm -f $(ALL_BINS)
