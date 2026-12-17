#pragma once
// ==============================================================================
// island_deps.hpp - Shared dependency includes for the Dynamic Island modules
// ==============================================================================

#include "../common.hpp"
#include "../localsend_proto.hpp"

#include <atomic>
#include <cairo.h>
#include <chrono>
#include <cmath>
#include <csignal>
#include <ctime>
#include <curl/curl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gdk/gdk.h>
#include <gdk/gdkkeysyms.h>
#include <glib-unix.h>
#include <gtk-layer-shell/gtk-layer-shell.h>
#include <gtk/gtk.h>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <pango/pango.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <regex>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <utility>

using json = nlohmann::json;
namespace fs = std::filesystem;
