/*
 * wal-video.cpp - Ultra-lightweight Native Wayland Layer-Shell Media Wallpaper Daemon
 *
 * Architecture:
 *   - Pure Wayland client (wl_shm + zwlr_layer_shell_v1 + wp_viewporter):
 *     Zero GTK, zero Cairo, zero EGL/Mesa shader compiler overhead, zero subprocesses.
 *   - Direct in-process LibAV (libavformat + libavcodec + libswscale + libavutil):
 *     Decodes directly into mmap'd memfd wl_shm buffers with GPU scaling/cropping
 *     offloaded to the Wayland compositor via wp_viewporter.
 *   - Universal format support:
 *       * Video: mp4, mkv, webm, mov, avi, flv, wmv, m4v, ts, ogv, 3gp...
 *       * Animated & Static Images: webp (static & anim), gif, apng, avif, jxl,
 *         png, jpg, jpeg, bmp, svg, tiff, tga, ico, qoi...
 *       * Audio (real-time FFT spectrum + waveform visualizer + embedded cover art):
 *         mp3, flac, wav, ogg, opus, m4a, aac, wma, alac, aiff...
 *   - Zero-CPU static mode (frees decoder & trims heap after 1-frame files) and
 *     Zero-CPU occlusion pause via wl_surface_frame when covered by windows.
 */

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <wayland-client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <malloc.h>
#include <memory>
#include <poll.h>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

namespace {

// ============================================================================
// Minimal inline Wayland protocol bindings:
//   1. wlr-layer-shell-unstable-v1 (zwlr_layer_shell_v1, zwlr_layer_surface_v1)
//   2. viewporter (wp_viewporter, wp_viewport)
// ============================================================================

struct zwlr_layer_shell_v1;
struct zwlr_layer_surface_v1;
struct wp_viewporter;
struct wp_viewport;

extern const wl_interface zwlr_layer_shell_v1_interface;
extern const wl_interface zwlr_layer_surface_v1_interface;
extern const wl_interface wp_viewporter_interface;
extern const wl_interface wp_viewport_interface;

const wl_interface dummy_xdg_popup_interface = {
    "xdg_popup", 1, 0, nullptr, 0, nullptr
};

const wl_interface* layer_shell_types[] = {
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    &zwlr_layer_surface_v1_interface,
    &wl_surface_interface,
    &wl_output_interface,
    nullptr,
    nullptr,
    &dummy_xdg_popup_interface,
    &wp_viewport_interface,
    &wl_surface_interface,
};

const wl_message zwlr_layer_shell_v1_requests[] = {
    {"get_layer_surface", "no?ous", layer_shell_types + 4},
    {"destroy", "3", layer_shell_types + 0},
};

const wl_interface zwlr_layer_shell_v1_interface = {
    "zwlr_layer_shell_v1", 4, 2, zwlr_layer_shell_v1_requests, 0, nullptr
};

const wl_message zwlr_layer_surface_v1_requests[] = {
    {"set_size", "uu", layer_shell_types + 0},
    {"set_anchor", "u", layer_shell_types + 0},
    {"set_exclusive_zone", "i", layer_shell_types + 0},
    {"set_margin", "iiii", layer_shell_types + 0},
    {"set_keyboard_interactivity", "u", layer_shell_types + 0},
    {"get_popup", "o", layer_shell_types + 9},
    {"ack_configure", "u", layer_shell_types + 0},
    {"destroy", "", layer_shell_types + 0},
    {"set_layer", "2u", layer_shell_types + 0},
    {"set_exclusive_edge", "5u", layer_shell_types + 0},
};

const wl_message zwlr_layer_surface_v1_events[] = {
    {"configure", "uuu", layer_shell_types + 0},
    {"closed", "", layer_shell_types + 0},
};

const wl_interface zwlr_layer_surface_v1_interface = {
    "zwlr_layer_surface_v1", 4,
    10, zwlr_layer_surface_v1_requests,
    2, zwlr_layer_surface_v1_events
};

struct zwlr_layer_surface_v1_listener {
    void (*configure)(void* data, zwlr_layer_surface_v1* surface,
                      uint32_t serial, uint32_t width, uint32_t height);
    void (*closed)(void* data, zwlr_layer_surface_v1* surface);
};

constexpr uint32_t LAYER_BACKGROUND = 0;
constexpr uint32_t ANCHOR_ALL = 1u | 2u | 4u | 8u; // TOP | BOTTOM | LEFT | RIGHT

inline zwlr_layer_surface_v1* layer_shell_get_surface(
    zwlr_layer_shell_v1* shell, wl_surface* surface, wl_output* output,
    uint32_t layer, const char* ns) {
    auto* proxy = reinterpret_cast<wl_proxy*>(shell);
    wl_proxy* id = wl_proxy_marshal_flags(
        proxy, 0, &zwlr_layer_surface_v1_interface,
        wl_proxy_get_version(proxy), 0, nullptr, surface, output, layer, ns);
    return reinterpret_cast<zwlr_layer_surface_v1*>(id);
}

inline void layer_shell_destroy(zwlr_layer_shell_v1* shell) {
    auto* proxy = reinterpret_cast<wl_proxy*>(shell);
    if (wl_proxy_get_version(proxy) >= 3) {
        wl_proxy_marshal_flags(proxy, 1, nullptr, wl_proxy_get_version(proxy),
                               WL_MARSHAL_FLAG_DESTROY);
    } else {
        wl_proxy_destroy(proxy);
    }
}

inline void layer_surface_set_size(zwlr_layer_surface_v1* s, uint32_t w, uint32_t h) {
    auto* p = reinterpret_cast<wl_proxy*>(s);
    wl_proxy_marshal_flags(p, 0, nullptr, wl_proxy_get_version(p), 0, w, h);
}

inline void layer_surface_set_anchor(zwlr_layer_surface_v1* s, uint32_t anchor) {
    auto* p = reinterpret_cast<wl_proxy*>(s);
    wl_proxy_marshal_flags(p, 1, nullptr, wl_proxy_get_version(p), 0, anchor);
}

inline void layer_surface_set_exclusive_zone(zwlr_layer_surface_v1* s, int32_t zone) {
    auto* p = reinterpret_cast<wl_proxy*>(s);
    wl_proxy_marshal_flags(p, 2, nullptr, wl_proxy_get_version(p), 0, zone);
}

inline void layer_surface_set_keyboard_interactivity(zwlr_layer_surface_v1* s, uint32_t mode) {
    auto* p = reinterpret_cast<wl_proxy*>(s);
    wl_proxy_marshal_flags(p, 4, nullptr, wl_proxy_get_version(p), 0, mode);
}

inline void layer_surface_ack_configure(zwlr_layer_surface_v1* s, uint32_t serial) {
    auto* p = reinterpret_cast<wl_proxy*>(s);
    wl_proxy_marshal_flags(p, 6, nullptr, wl_proxy_get_version(p), 0, serial);
}

inline void layer_surface_destroy(zwlr_layer_surface_v1* s) {
    auto* p = reinterpret_cast<wl_proxy*>(s);
    wl_proxy_marshal_flags(p, 7, nullptr, wl_proxy_get_version(p), WL_MARSHAL_FLAG_DESTROY);
}

inline int layer_surface_add_listener(zwlr_layer_surface_v1* s,
                                      const zwlr_layer_surface_v1_listener* l, void* data) {
    return wl_proxy_add_listener(reinterpret_cast<wl_proxy*>(s),
                                 reinterpret_cast<void (**)(void)>(
                                     const_cast<zwlr_layer_surface_v1_listener*>(l)),
                                 data);
}

// --- wp_viewporter ---

const wl_message wp_viewporter_requests[] = {
    {"destroy", "", layer_shell_types + 0},
    {"get_viewport", "no", layer_shell_types + 10},
};

const wl_interface wp_viewporter_interface = {
    "wp_viewporter", 1, 2, wp_viewporter_requests, 0, nullptr
};

const wl_message wp_viewport_requests[] = {
    {"destroy", "", layer_shell_types + 0},
    {"set_source", "ffff", layer_shell_types + 0},
    {"set_destination", "ii", layer_shell_types + 0},
};

const wl_interface wp_viewport_interface = {
    "wp_viewport", 1, 3, wp_viewport_requests, 0, nullptr
};

inline void viewporter_destroy(wp_viewporter* vp) {
    auto* p = reinterpret_cast<wl_proxy*>(vp);
    wl_proxy_marshal_flags(p, 0, nullptr, wl_proxy_get_version(p), WL_MARSHAL_FLAG_DESTROY);
}

inline wp_viewport* viewporter_get_viewport(wp_viewporter* vp, wl_surface* surface) {
    auto* p = reinterpret_cast<wl_proxy*>(vp);
    wl_proxy* id = wl_proxy_marshal_flags(
        p, 1, &wp_viewport_interface, wl_proxy_get_version(p), 0, nullptr, surface);
    return reinterpret_cast<wp_viewport*>(id);
}

inline void viewport_destroy(wp_viewport* vp) {
    auto* p = reinterpret_cast<wl_proxy*>(vp);
    wl_proxy_marshal_flags(p, 0, nullptr, wl_proxy_get_version(p), WL_MARSHAL_FLAG_DESTROY);
}

inline void viewport_set_source(wp_viewport* vp, wl_fixed_t x, wl_fixed_t y,
                                wl_fixed_t w, wl_fixed_t h) {
    auto* p = reinterpret_cast<wl_proxy*>(vp);
    wl_proxy_marshal_flags(p, 1, nullptr, wl_proxy_get_version(p), 0, x, y, w, h);
}

inline void viewport_set_destination(wp_viewport* vp, int32_t w, int32_t h) {
    auto* p = reinterpret_cast<wl_proxy*>(vp);
    wl_proxy_marshal_flags(p, 2, nullptr, wl_proxy_get_version(p), 0, w, h);
}

// ============================================================================
// Utilities & Signal Handling
// ============================================================================

volatile std::sig_atomic_t g_stop = 0;

void on_signal(int) {
    g_stop = 1;
}

int64_t monotonic_ns() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1'000'000'000LL + ts.tv_nsec;
}

// ============================================================================
// Shared Memory Buffer Slot (lazy memfd allocation)
// ============================================================================

struct ShmBuffer {
    wl_buffer* buffer = nullptr;
    uint8_t* data = nullptr;
    size_t size = 0;
    int width = 0;
    int height = 0;
    int stride = 0;
    int busy_count = 0;

    void destroy() {
        if (buffer) {
            wl_buffer_destroy(buffer);
            buffer = nullptr;
        }
        if (data && size > 0) {
            munmap(data, size);
            data = nullptr;
            size = 0;
        }
        width = height = stride = busy_count = 0;
    }

    ~ShmBuffer() { destroy(); }
};

void on_buffer_release(void* data, wl_buffer*) {
    auto* buf = static_cast<ShmBuffer*>(data);
    if (buf->busy_count > 0) {
        --buf->busy_count;
    }
}

const wl_buffer_listener kBufferListener = {on_buffer_release};

bool ensure_shm_buffer(wl_shm* shm, ShmBuffer& slot, int w, int h) {
    if (slot.buffer && slot.width == w && slot.height == h) {
        return true;
    }
    slot.destroy();

    const int stride = w * 4;
    const size_t bytes = static_cast<size_t>(stride) * static_cast<size_t>(h);

    int fd = memfd_create("wal-video-shm", MFD_CLOEXEC);
    if (fd < 0) return false;

    if (ftruncate(fd, static_cast<off_t>(bytes)) != 0) {
        close(fd);
        return false;
    }

    void* ptr = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) {
        close(fd);
        return false;
    }

    wl_shm_pool* pool = wl_shm_create_pool(shm, fd, static_cast<int32_t>(bytes));
    close(fd);
    if (!pool) {
        munmap(ptr, bytes);
        return false;
    }

    wl_buffer* buf = wl_shm_pool_create_buffer(
        pool, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    if (!buf) {
        munmap(ptr, bytes);
        return false;
    }

    slot.buffer = buf;
    slot.data = static_cast<uint8_t*>(ptr);
    slot.size = bytes;
    slot.width = w;
    slot.height = h;
    slot.stride = stride;
    slot.busy_count = 0;
    wl_buffer_add_listener(buf, &kBufferListener, &slot);
    return true;
}

// ============================================================================
// Audio Spectrum & Waveform Visualizer (Zero extra dependencies, pure C++20)
// ============================================================================

struct AudioVisualizer {
    static constexpr int kW = 640;
    static constexpr int kH = 360;
    static constexpr int kFftN = 512;
    static constexpr int kBands = 44;

    std::vector<uint32_t> backdrop;          // Pre-rendered dark / blurred cover-art canvas
    std::array<float, kFftN> ring{};         // Rolling mono PCM window
    int ring_pos = 0;
    std::array<float, kBands> smooth_bars{}; // Smoothed spectrum magnitudes
    std::array<float, kBands> peak_bars{};   // Falling peak caps
    float phase = 0.0f;

    void init_default_backdrop() {
        backdrop.resize(static_cast<size_t>(kW) * kH);
        const float cx = kW * 0.5f;
        const float cy = kH * 0.52f;
        const float inv_max_r = 1.0f / std::hypot(cx, cy);
        for (int y = 0; y < kH; ++y) {
            for (int x = 0; x < kW; ++x) {
                float d = std::clamp(std::hypot(x - cx, y - cy) * inv_max_r, 0.0f, 1.0f);
                float v = 1.0f - d * d * 0.72f;
                uint32_t r = static_cast<uint32_t>(18.0f * v);
                uint32_t g = static_cast<uint32_t>(22.0f * v);
                uint32_t b = static_cast<uint32_t>(32.0f * v);
                backdrop[static_cast<size_t>(y) * kW + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        }
    }

    void init_cover_backdrop(const AVFrame* pic) {
        if (!pic || pic->width <= 0 || pic->height <= 0) {
            init_default_backdrop();
            return;
        }
        backdrop.resize(static_cast<size_t>(kW) * kH);

        // Aspect-fill crop source cover art into kW x kH, then box-blur + darken
        SwsContext* sws = sws_getContext(
            pic->width, pic->height, static_cast<AVPixelFormat>(pic->format),
            kW, kH, AV_PIX_FMT_BGR0, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws) {
            init_default_backdrop();
            return;
        }
        uint8_t* dst_data[4] = {reinterpret_cast<uint8_t*>(backdrop.data()), nullptr, nullptr, nullptr};
        int dst_linesize[4] = {kW * 4, 0, 0, 0};
        sws_scale(sws, pic->data, pic->linesize, 0, pic->height, dst_data, dst_linesize);
        sws_freeContext(sws);

        // Fast 2-pass separable box blur (radius 10) + 38% brightness vignette
        std::vector<uint32_t> tmp(backdrop.size());
        constexpr int R = 10;
        for (int pass = 0; pass < 2; ++pass) {
            for (int y = 0; y < kH; ++y) {
                const uint32_t* row = &backdrop[static_cast<size_t>(y) * kW];
                uint32_t* out = &tmp[static_cast<size_t>(y) * kW];
                for (int x = 0; x < kW; ++x) {
                    int x0 = std::max(0, x - R), x1 = std::min(kW - 1, x + R);
                    uint32_t sr = 0, sg = 0, sb = 0, cnt = static_cast<uint32_t>(x1 - x0 + 1);
                    for (int xi = x0; xi <= x1; ++xi) {
                        uint32_t c = row[xi];
                        sr += (c >> 16) & 0xFFu;
                        sg += (c >> 8) & 0xFFu;
                        sb += c & 0xFFu;
                    }
                    out[x] = (sr / cnt) << 16 | (sg / cnt) << 8 | (sb / cnt);
                }
            }
            for (int x = 0; x < kW; ++x) {
                for (int y = 0; y < kH; ++y) {
                    int y0 = std::max(0, y - R), y1 = std::min(kH - 1, y + R);
                    uint32_t sr = 0, sg = 0, sb = 0, cnt = static_cast<uint32_t>(y1 - y0 + 1);
                    for (int yi = y0; yi <= y1; ++yi) {
                        uint32_t c = tmp[static_cast<size_t>(yi) * kW + x];
                        sr += (c >> 16) & 0xFFu;
                        sg += (c >> 8) & 0xFFu;
                        sb += c & 0xFFu;
                    }
                    backdrop[static_cast<size_t>(y) * kW + x] =
                        0xFF000000u | ((sr / cnt) << 16) | ((sg / cnt) << 8) | (sb / cnt);
                }
            }
        }

        const float cx = kW * 0.5f, cy = kH * 0.5f;
        const float inv_r = 1.0f / std::hypot(cx, cy);
        for (int y = 0; y < kH; ++y) {
            for (int x = 0; x < kW; ++x) {
                float d = std::hypot(x - cx, y - cy) * inv_r;
                float dim = 0.36f * (1.0f - 0.45f * d * d);
                uint32_t c = backdrop[static_cast<size_t>(y) * kW + x];
                uint32_t r = static_cast<uint32_t>(((c >> 16) & 0xFFu) * dim);
                uint32_t g = static_cast<uint32_t>(((c >> 8) & 0xFFu) * dim);
                uint32_t b = static_cast<uint32_t>((c & 0xFFu) * dim);
                backdrop[static_cast<size_t>(y) * kW + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        }
    }

    void push_audio_frame(const AVFrame* frame) {
        if (!frame || frame->nb_samples <= 0) return;
        const int ch = std::max(1, frame->ch_layout.nb_channels);
        const auto fmt = static_cast<AVSampleFormat>(frame->format);
        const bool planar = av_sample_fmt_is_planar(fmt) != 0;
        const AVSampleFormat packed_fmt = av_get_packed_sample_fmt(fmt);
        const int n = frame->nb_samples;

        // Downsample push step if block is huge so latest samples dominate
        const int step = std::max(1, n / kFftN);
        for (int i = 0; i < n; i += step) {
            float sum = 0.0f;
            const int cmax = std::min(ch, 2);
            for (int c = 0; c < cmax; ++c) {
                const uint8_t* p = planar ? frame->extended_data[c] : frame->data[0];
                if (!p) continue;
                const int idx = planar ? i : (i * ch + c);
                float v = 0.0f;
                switch (packed_fmt) {
                    case AV_SAMPLE_FMT_FLT:
                        v = reinterpret_cast<const float*>(p)[idx];
                        break;
                    case AV_SAMPLE_FMT_DBL:
                        v = static_cast<float>(reinterpret_cast<const double*>(p)[idx]);
                        break;
                    case AV_SAMPLE_FMT_S16:
                        v = reinterpret_cast<const int16_t*>(p)[idx] * (1.0f / 32768.0f);
                        break;
                    case AV_SAMPLE_FMT_S32:
                        v = reinterpret_cast<const int32_t*>(p)[idx] * (1.0f / 2147483648.0f);
                        break;
                    case AV_SAMPLE_FMT_U8:
                        v = (static_cast<int>(p[idx]) - 128) * (1.0f / 128.0f);
                        break;
                    default:
                        break;
                }
                sum += v;
            }
            ring[ring_pos] = std::clamp(sum / static_cast<float>(cmax), -1.0f, 1.0f);
            ring_pos = (ring_pos + 1) & (kFftN - 1);
        }
    }

    static void fft512(std::array<float, kFftN>& re, std::array<float, kFftN>& im) {
        for (int i = 1, j = 0; i < kFftN; ++i) {
            int bit = kFftN >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) {
                std::swap(re[i], re[j]);
                std::swap(im[i], im[j]);
            }
        }
        constexpr float kPi = 3.14159265358979323846f;
        for (int len = 2; len <= kFftN; len <<= 1) {
            const float ang = -2.0f * kPi / static_cast<float>(len);
            const float wlen_r = std::cos(ang);
            const float wlen_i = std::sin(ang);
            for (int i = 0; i < kFftN; i += len) {
                float wr = 1.0f, wi = 0.0f;
                const int half = len >> 1;
                for (int j = 0; j < half; ++j) {
                    const float ur = re[i + j], ui = im[i + j];
                    const float vr = re[i + j + half] * wr - im[i + j + half] * wi;
                    const float vi = re[i + j + half] * wi + im[i + j + half] * wr;
                    re[i + j] = ur + vr;
                    im[i + j] = ui + vi;
                    re[i + j + half] = ur - vr;
                    im[i + j + half] = ui - vi;
                    const float nwr = wr * wlen_r - wi * wlen_i;
                    wi = wr * wlen_i + wi * wlen_r;
                    wr = nwr;
                }
            }
        }
    }

    static inline void blend_px(uint32_t& dst, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
        const uint32_t inv = 256u - a;
        const uint32_t dr = (dst >> 16) & 0xFFu;
        const uint32_t dg = (dst >> 8) & 0xFFu;
        const uint32_t db = dst & 0xFFu;
        dst = 0xFF000000u |
              (((dr * inv + r * a) >> 8) << 16) |
              (((dg * inv + g * a) >> 8) << 8) |
              ((db * inv + b * a) >> 8);
    }

    void render(uint32_t* out) {
        if (backdrop.size() != static_cast<size_t>(kW) * kH) {
            init_default_backdrop();
        }
        std::memcpy(out, backdrop.data(), backdrop.size() * sizeof(uint32_t));

        std::array<float, kFftN> re{};
        std::array<float, kFftN> im{};
        constexpr float kTwoPi = 6.28318530717958647692f;
        for (int i = 0; i < kFftN; ++i) {
            float w = 0.5f * (1.0f - std::cos(kTwoPi * i / (kFftN - 1)));
            re[i] = ring[(ring_pos + i) & (kFftN - 1)] * w;
        }
        fft512(re, im);

        // Logarithmic frequency bins -> kBands smoothed bars
        const int max_bin = (kFftN / 2) - 1;
        for (int b = 0; b < kBands; ++b) {
            float t0 = static_cast<float>(b) / kBands;
            float t1 = static_cast<float>(b + 1) / kBands;
            int k0 = std::clamp(static_cast<int>(std::pow(max_bin, t0)), 1, max_bin);
            int k1 = std::clamp(static_cast<int>(std::pow(max_bin, t1)), k0, max_bin);

            float mag = 0.0f;
            for (int k = k0; k <= k1; ++k) {
                mag = std::max(mag, std::hypot(re[k], im[k]));
            }
            // Perceptual log scaling
            float norm = std::clamp(std::log1p(mag * 0.45f) * 0.34f, 0.0f, 1.0f);
            float alpha = (norm > smooth_bars[b]) ? 0.48f : 0.16f;
            smooth_bars[b] += (norm - smooth_bars[b]) * alpha;
            peak_bars[b] = std::max(smooth_bars[b], peak_bars[b] - 0.015f);
        }

        phase += 0.03f;

        // Draw symmetric mirrored spectrum bars around center baseline
        const int total_w = kBands * 10;
        const int start_x = (kW - total_w) / 2;
        const int base_y = static_cast<int>(kH * 0.72f);
        const int max_bar_h = static_cast<int>(kH * 0.44f);

        for (int b = 0; b < kBands; ++b) {
            const float t = static_cast<float>(b) / std::max(1, kBands - 1);
            // Soft cyan-blue (#89b4fa) -> lavender-violet (#cba6f7) gradient
            const uint32_t cr = static_cast<uint32_t>(137 + (203 - 137) * t);
            const uint32_t cg = static_cast<uint32_t>(180 + (166 - 180) * t);
            const uint32_t cb = static_cast<uint32_t>(250 + (247 - 250) * t);

            const int bh = std::max(3, static_cast<int>(smooth_bars[b] * max_bar_h));
            const int x0 = start_x + b * 10 + 1;
            const int x1 = std::min(kW - 1, x0 + 6);

            // Main upward bar
            const int y_top = std::max(0, base_y - bh);
            for (int y = y_top; y <= base_y; ++y) {
                float v = 1.0f - 0.35f * static_cast<float>(base_y - y) / std::max(1, bh);
                uint32_t a = static_cast<uint32_t>(215.0f * v);
                uint32_t* row = &out[static_cast<size_t>(y) * kW];
                for (int x = x0; x <= x1; ++x) {
                    blend_px(row[x], cr, cg, cb, a);
                }
            }

            // Subtle reflection below baseline
            const int refl_h = std::max(1, bh / 3);
            const int y_bot = std::min(kH - 1, base_y + refl_h);
            for (int y = base_y + 1; y <= y_bot; ++y) {
                float fade = 1.0f - static_cast<float>(y - base_y) / (refl_h + 1);
                uint32_t a = static_cast<uint32_t>(68.0f * fade * fade);
                uint32_t* row = &out[static_cast<size_t>(y) * kW];
                for (int x = x0; x <= x1; ++x) {
                    blend_px(row[x], cr, cg, cb, a);
                }
            }

            // Floating peak cap
            const int py = std::clamp(base_y - static_cast<int>(peak_bars[b] * max_bar_h) - 2, 0, kH - 2);
            for (int dy = 0; dy < 2; ++dy) {
                uint32_t* row = &out[static_cast<size_t>(py + dy) * kW];
                for (int x = x0; x <= x1; ++x) {
                    blend_px(row[x], 235, 242, 255, 210);
                }
            }
        }

        // Smooth upper waveform ribbon
        const float wave_cy = kH * 0.24f;
        const float wave_amp = kH * 0.11f;
        int prev_y = static_cast<int>(wave_cy);
        for (int x = 48; x < kW - 48; ++x) {
            int sidx = ((x - 48) * kFftN) / (kW - 96);
            float sample = ring[(ring_pos + sidx) & (kFftN - 1)];
            int wy = std::clamp(static_cast<int>(wave_cy + sample * wave_amp), 4, kH - 5);
            if (x == 48) prev_y = wy;
            int y0 = std::min(prev_y, wy), y1 = std::max(prev_y, wy);
            for (int y = y0; y <= y1; ++y) {
                blend_px(out[static_cast<size_t>(y) * kW + x], 166, 218, 255, 195);
                if (y > 0) blend_px(out[static_cast<size_t>(y - 1) * kW + x], 137, 180, 250, 75);
                if (y + 1 < kH) blend_px(out[static_cast<size_t>(y + 1) * kW + x], 137, 180, 250, 75);
            }
            prev_y = wy;
        }
    }
};

// ============================================================================
// In-Process LibAV Media Decoder (Video, Animated Images, Static Images, Audio)
// ============================================================================

enum class StreamMode {
    None,
    Visual,
    Audio
};

struct MediaDecoder {
    std::string path;
    int max_fps = 30;

    AVFormatContext* fmt = nullptr;
    AVCodecContext* codec = nullptr;
    SwsContext* sws = nullptr;
    AVPacket* pkt = nullptr;
    AVFrame* frame = nullptr;
    AVFrame* prefetched = nullptr;
    bool has_prefetched = false;

    StreamMode mode = StreamMode::None;
    int stream_idx = -1;
    int pic_stream_idx = -1;
    AVRational time_base{1, 30};
    double default_frame_sec = 1.0 / 30.0;

    int src_w = 0;
    int src_h = 0;
    int sws_src_w = 0;
    int sws_src_h = 0;
    int sws_src_fmt = -1;
    int sws_dst_w = 0;
    int sws_dst_h = 0;
    bool src_has_alpha = false;

    uint64_t frames_in_pass = 0;
    bool is_static_single_frame = false;
    bool eof_draining = false;
    double last_pts_sec = -1.0;

    std::unique_ptr<AudioVisualizer> audio_vis;

    ~MediaDecoder() { close_all(); }

    void close_all() {
        if (sws) {
            sws_freeContext(sws);
            sws = nullptr;
        }
        if (frame) av_frame_free(&frame);
        if (prefetched) av_frame_free(&prefetched);
        has_prefetched = false;
        if (pkt) av_packet_free(&pkt);
        if (codec) avcodec_free_context(&codec);
        if (fmt) avformat_close_input(&fmt);
        sws_src_w = sws_src_h = sws_dst_w = sws_dst_h = 0;
        sws_src_fmt = -1;
        eof_draining = false;
    }

    bool open(const std::string& file_path, int target_max_fps) {
        close_all();
        path = file_path;
        max_fps = std::clamp(target_max_fps, 1, 240);
        frames_in_pass = 0;
        is_static_single_frame = false;
        last_pts_sec = -1.0;

        if (avformat_open_input(&fmt, path.c_str(), nullptr, nullptr) < 0) {
            return false;
        }
        if (avformat_find_stream_info(fmt, nullptr) < 0) {
            close_all();
            return false;
        }

        int vid_idx = -1;
        int aud_idx = -1;
        pic_stream_idx = -1;

        for (unsigned i = 0; i < fmt->nb_streams; ++i) {
            AVStream* st = fmt->streams[i];
            if (!st || !st->codecpar) continue;
            if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                if (st->disposition & AV_DISPOSITION_ATTACHED_PIC) {
                    if (pic_stream_idx < 0) pic_stream_idx = static_cast<int>(i);
                } else if (vid_idx < 0) {
                    vid_idx = static_cast<int>(i);
                }
            } else if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && aud_idx < 0) {
                aud_idx = static_cast<int>(i);
            }
        }

        if (vid_idx >= 0) {
            mode = StreamMode::Visual;
            stream_idx = vid_idx;
        } else if (aud_idx >= 0) {
            mode = StreamMode::Audio;
            stream_idx = aud_idx;
        } else if (pic_stream_idx >= 0) {
            // File ONLY contains an attached picture
            mode = StreamMode::Visual;
            stream_idx = pic_stream_idx;
        } else {
            close_all();
            return false;
        }

        // Discard unused streams at demuxer level to save CPU and I/O
        for (unsigned i = 0; i < fmt->nb_streams; ++i) {
            const int idx = static_cast<int>(i);
            if (idx != stream_idx && idx != pic_stream_idx) {
                fmt->streams[i]->discard = AVDISCARD_ALL;
            }
        }

        AVStream* st = fmt->streams[stream_idx];
        const AVCodec* dec = avcodec_find_decoder(st->codecpar->codec_id);
        if (!dec) {
            close_all();
            return false;
        }

        codec = avcodec_alloc_context3(dec);
        if (!codec) {
            close_all();
            return false;
        }
        if (avcodec_parameters_to_context(codec, st->codecpar) < 0) {
            close_all();
            return false;
        }

        // Keep thread count small (1-2 threads) to minimize RSS and context-switch overhead
        codec->thread_count = (st->codecpar->width > 1920) ? 2 : 1;

        if (avcodec_open2(codec, dec, nullptr) < 0) {
            close_all();
            return false;
        }

        pkt = av_packet_alloc();
        frame = av_frame_alloc();
        prefetched = av_frame_alloc();
        has_prefetched = false;
        if (!pkt || !frame || !prefetched) {
            close_all();
            return false;
        }

        time_base = st->time_base;

        if (mode == StreamMode::Visual) {
            src_w = std::max(1, codec->width);
            src_h = std::max(1, codec->height);

            AVRational fr = av_guess_frame_rate(fmt, st, nullptr);
            if (fr.num > 0 && fr.den > 0) {
                double fps = av_q2d(fr);
                if (fps >= 1.0 && fps <= 240.0) {
                    default_frame_sec = 1.0 / std::min(fps, static_cast<double>(max_fps));
                }
            } else {
                default_frame_sec = 1.0 / std::min(30, max_fps);
            }
        } else {
            // Audio visualizer mode
            src_w = AudioVisualizer::kW;
            src_h = AudioVisualizer::kH;
            default_frame_sec = 1.0 / std::min(24, max_fps);
            if (!audio_vis) {
                audio_vis = std::make_unique<AudioVisualizer>();
                decode_embedded_cover_art();
            }
            if (pic_stream_idx >= 0 && pic_stream_idx != stream_idx) {
                fmt->streams[pic_stream_idx]->discard = AVDISCARD_ALL;
            }
        }

        return true;
    }

    void decode_embedded_cover_art() {
        if (!audio_vis) return;
        if (pic_stream_idx < 0 || !fmt) {
            audio_vis->init_default_backdrop();
            return;
        }
        AVStream* pst = fmt->streams[pic_stream_idx];
        if (pst->attached_pic.size <= 0 || !pst->attached_pic.data) {
            audio_vis->init_default_backdrop();
            return;
        }
        const AVCodec* pdec = avcodec_find_decoder(pst->codecpar->codec_id);
        if (!pdec) {
            audio_vis->init_default_backdrop();
            return;
        }
        AVCodecContext* pctx = avcodec_alloc_context3(pdec);
        if (!pctx || avcodec_parameters_to_context(pctx, pst->codecpar) < 0 ||
            avcodec_open2(pctx, pdec, nullptr) < 0) {
            if (pctx) avcodec_free_context(&pctx);
            audio_vis->init_default_backdrop();
            return;
        }
        AVFrame* pfrm = av_frame_alloc();
        bool ok = false;
        if (pfrm && avcodec_send_packet(pctx, &pst->attached_pic) >= 0) {
            avcodec_send_packet(pctx, nullptr);
            if (avcodec_receive_frame(pctx, pfrm) >= 0) {
                audio_vis->init_cover_backdrop(pfrm);
                ok = true;
            }
        }
        if (pfrm) av_frame_free(&pfrm);
        avcodec_free_context(&pctx);
        if (!ok) audio_vis->init_default_backdrop();
    }

    bool rewind_or_reopen() {
        frames_in_pass = 0;
        eof_draining = false;
        last_pts_sec = -1.0;

        if (fmt && codec) {
            if (av_seek_frame(fmt, stream_idx, 0, AVSEEK_FLAG_BACKWARD) >= 0) {
                avcodec_flush_buffers(codec);
                return true;
            }
        }
        // Fallback for non-seekable demuxers (e.g. webp_anim, piped streams)
        return open(path, max_fps);
    }

    // Receive next raw AVFrame from stream_idx, handling EOF & looping
    bool next_raw_frame(bool& looped_out) {
        looped_out = false;
        if (has_prefetched) {
            av_frame_unref(frame);
            av_frame_move_ref(frame, prefetched);
            has_prefetched = false;
            return true;
        }
        for (int attempt = 0; attempt < 3; ++attempt) {
            while (true) {
                int r = avcodec_receive_frame(codec, frame);
                if (r == 0) {
                    return true;
                }
                if (r == AVERROR_EOF) {
                    // Completed a pass!
                    if (mode == StreamMode::Visual && frames_in_pass == 1 && attempt == 0) {
                        is_static_single_frame = true;
                        return false;
                    }
                    looped_out = true;
                    if (!rewind_or_reopen()) return false;
                    break; // retry outer loop on rewound/reopened stream
                }
                if (r != AVERROR(EAGAIN)) {
                    return false;
                }

                if (eof_draining) {
                    avcodec_send_packet(codec, nullptr);
                    continue;
                }

                int pr = av_read_frame(fmt, pkt);
                if (pr < 0) {
                    eof_draining = true;
                    avcodec_send_packet(codec, nullptr);
                    continue;
                }

                if (pkt->stream_index == stream_idx) {
                    avcodec_send_packet(codec, pkt);
                }
                av_packet_unref(pkt);
            }

            // If seek succeeded in API return code, verify it actually yields packets;
            // if attempt==1 immediately hit EOF again with 0 frames (webp_anim quirk),
            // force a clean reopen on attempt==2.
            if (attempt == 1 && frames_in_pass == 0) {
                if (!open(path, max_fps)) return false;
            }
        }
        return false;
    }

    // Decode next displayable frame into `dst_buf` (XRGB8888, size dst_w x dst_h)
    // and return the delay (in seconds) until the FOLLOWING frame.
    bool render_next_frame(uint8_t* dst_buf, int dst_w, int dst_h, double& out_delay_sec) {
        out_delay_sec = default_frame_sec;
        if (!fmt || !codec) return false;

        if (mode == StreamMode::Audio) {
            const double slice_target = 1.0 / std::min(24, max_fps);
            double accumulated = 0.0;
            bool got_any = false;
            while (accumulated < slice_target) {
                bool looped = false;
                if (!next_raw_frame(looped)) break;
                got_any = true;
                ++frames_in_pass;
                audio_vis->push_audio_frame(frame);
                const int sr = std::max(8000, codec->sample_rate);
                accumulated += static_cast<double>(frame->nb_samples) / static_cast<double>(sr);
                av_frame_unref(frame);
            }
            if (!got_any) return false;
            audio_vis->render(reinterpret_cast<uint32_t*>(dst_buf));
            out_delay_sec = slice_target;
            return true;
        }

        // Visual mode (video, animated gif/webp/avif/apng, or static image)
        const double min_interval = 1.0 / static_cast<double>(max_fps);
        bool have_candidate = false;
        double candidate_delay = default_frame_sec;

        while (true) {
            bool looped = false;
            if (!next_raw_frame(looped)) {
                return false;
            }
            if (looped) {
                last_pts_sec = -1.0;
            }

            ++frames_in_pass;
            src_w = std::max(1, frame->width);
            src_h = std::max(1, frame->height);

            double pts_sec = -1.0;
            int64_t ts = frame->best_effort_timestamp;
            if (ts != AV_NOPTS_VALUE && time_base.den > 0) {
                pts_sec = static_cast<double>(ts) * av_q2d(time_base);
            }

            double dur_sec = 0.0;
            if (frame->duration > 0 && time_base.den > 0) {
                dur_sec = static_cast<double>(frame->duration) * av_q2d(time_base);
            }

            // Skip intermediate frames if source framerate exceeds max_fps (saves sws_scale + compositor work!)
            if (last_pts_sec >= 0.0 && pts_sec > last_pts_sec) {
                const double delta = pts_sec - last_pts_sec;
                if (delta < min_interval * 0.82 && frames_in_pass > 1) {
                    av_frame_unref(frame);
                    continue;
                }
                candidate_delay = std::clamp(delta, min_interval, 2.0);
                last_pts_sec = pts_sec;
            } else {
                if (pts_sec >= 0.0) last_pts_sec = pts_sec;
                if (dur_sec >= 0.005 && dur_sec <= 2.0) {
                    candidate_delay = std::max(dur_sec, min_interval);
                } else {
                    candidate_delay = std::max(default_frame_sec, min_interval);
                }
            }

            have_candidate = true;
            break;
        }

        if (!have_candidate) return false;

        // Fast-path: if YUVA420P has a fully opaque alpha plane (e.g. opaque animated WebP),
        // alias to YUV420P so libswscale uses its AVX2 SIMD YUV->BGR0 converter and skips alpha blending!
        AVPixelFormat eff_fmt = static_cast<AVPixelFormat>(frame->format);
        if (eff_fmt == AV_PIX_FMT_YUVA420P && frame->data[3]) {
            bool all_opaque = true;
            for (int y = 0; y < frame->height && all_opaque; ++y) {
                const uint8_t* row = frame->data[3] + static_cast<ptrdiff_t>(y) * frame->linesize[3];
                int x = 0;
                for (; x + 8 <= frame->width; x += 8) {
                    uint64_t w64 = 0;
                    std::memcpy(&w64, row + x, sizeof(w64));
                    if (w64 != ~uint64_t{0}) {
                        all_opaque = false;
                        break;
                    }
                }
                for (; x < frame->width && all_opaque; ++x) {
                    if (row[x] != 0xFFu) all_opaque = false;
                }
            }
            if (all_opaque) {
                eff_fmt = AV_PIX_FMT_YUV420P;
            }
        }

        // Convert AVFrame directly into mmap'd wl_shm XRGB8888 buffer (ZERO intermediate copy)
        if (!sws || sws_src_w != frame->width || sws_src_h != frame->height ||
            sws_src_fmt != static_cast<int>(eff_fmt) || sws_dst_w != dst_w || sws_dst_h != dst_h) {
            if (sws) sws_freeContext(sws);
            const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(eff_fmt);
            src_has_alpha = desc && ((desc->flags & AV_PIX_FMT_FLAG_ALPHA) != 0);
            const AVPixelFormat out_fmt = src_has_alpha ? AV_PIX_FMT_BGRA : AV_PIX_FMT_BGR0;
            sws = sws_getContext(
                frame->width, frame->height, eff_fmt,
                dst_w, dst_h, out_fmt, SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
            sws_src_w = frame->width;
            sws_src_h = frame->height;
            sws_src_fmt = static_cast<int>(eff_fmt);
            sws_dst_w = dst_w;
            sws_dst_h = dst_h;
        }

        if (!sws) {
            av_frame_unref(frame);
            return false;
        }

        uint8_t* dst_planes[4] = {dst_buf, nullptr, nullptr, nullptr};
        int dst_strides[4] = {dst_w * 4, 0, 0, 0};
        sws_scale(sws, frame->data, frame->linesize, 0, frame->height, dst_planes, dst_strides);
        av_frame_unref(frame);

        // Composite alpha-channel images (SVG, transparent PNG/WebP/GIF) cleanly over dark slate (#111318)
        if (src_has_alpha) {
            auto* px = reinterpret_cast<uint32_t*>(dst_buf);
            const size_t total = static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h);
            constexpr uint32_t bg_r = 0x11, bg_g = 0x13, bg_b = 0x18;
            for (size_t i = 0; i < total; ++i) {
                const uint32_t c = px[i];
                const uint32_t a = c >> 24;
                if (a == 255u) {
                    px[i] = c | 0xFF000000u;
                } else if (a == 0u) {
                    px[i] = 0xFF000000u | (bg_r << 16) | (bg_g << 8) | bg_b;
                } else {
                    const uint32_t inv = 255u - a;
                    const uint32_t r = ((((c >> 16) & 0xFFu) * a + bg_r * inv) / 255u);
                    const uint32_t g = ((((c >> 8) & 0xFFu) * a + bg_g * inv) / 255u);
                    const uint32_t b = (((c & 0xFFu) * a + bg_b * inv) / 255u);
                    px[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
                }
            }
        }

        out_delay_sec = candidate_delay;
        return true;
    }

    // Check immediately after frame 1 whether the file has only 1 frame (static image)
    void probe_if_single_frame() {
        if (mode != StreamMode::Visual || frames_in_pass != 1 || is_static_single_frame) {
            return;
        }
        // Peek ahead: try to read packets until either a second frame arrives or EOF hits
        while (true) {
            int r = avcodec_receive_frame(codec, prefetched);
            if (r == 0) {
                // Multi-frame confirmed! Keep frame 2 stashed so zero re-decode is needed!
                has_prefetched = true;
                return;
            }
            if (r == AVERROR_EOF) {
                is_static_single_frame = true;
                return;
            }
            if (r != AVERROR(EAGAIN)) {
                is_static_single_frame = true;
                return;
            }
            if (eof_draining) {
                avcodec_send_packet(codec, nullptr);
                continue;
            }
            int pr = av_read_frame(fmt, pkt);
            if (pr < 0) {
                eof_draining = true;
                avcodec_send_packet(codec, nullptr);
                continue;
            }
            if (pkt->stream_index == stream_idx) {
                avcodec_send_packet(codec, pkt);
            }
            av_packet_unref(pkt);
        }
    }
};

// ============================================================================
// Wayland Per-Monitor Layer Surface State & Global App Context
// ============================================================================

struct App;

struct LayerOutput {
    App* app = nullptr;
    uint32_t global_name = 0;
    wl_output* output = nullptr;
    wl_surface* surface = nullptr;
    zwlr_layer_surface_v1* layer_surface = nullptr;
    wp_viewport* viewport = nullptr;
    wl_callback* frame_cb = nullptr;

    int width = 1920;
    int height = 1080;
    bool configured = false;
    bool needs_present = false;
    bool waiting_frame = false;
    bool closed = false;

    ~LayerOutput() {
        if (frame_cb) wl_callback_destroy(frame_cb);
        if (viewport) viewport_destroy(viewport);
        if (layer_surface) layer_surface_destroy(layer_surface);
        if (surface) wl_surface_destroy(surface);
        if (output) wl_output_destroy(output);
    }
};

struct App {
    wl_display* display = nullptr;
    wl_registry* registry = nullptr;
    wl_compositor* compositor = nullptr;
    wl_shm* shm = nullptr;
    zwlr_layer_shell_v1* layer_shell = nullptr;
    wp_viewporter* viewporter = nullptr;

    std::vector<std::unique_ptr<LayerOutput>> outputs;
    std::array<ShmBuffer, 3> pool;
    int active_slot = -1;

    MediaDecoder decoder;
    bool static_mode = false;
    bool paused_by_occlusion = false;

    void compute_target_buffer_size(int& out_w, int& out_h) const {
        int max_out_w = 1920;
        int max_out_h = 1080;
        bool any = false;
        for (const auto& o : outputs) {
            if (o->configured) {
                if (!any) {
                    max_out_w = o->width;
                    max_out_h = o->height;
                    any = true;
                } else {
                    max_out_w = std::max(max_out_w, o->width);
                    max_out_h = std::max(max_out_h, o->height);
                }
            }
        }

        const int sw = std::max(2, decoder.src_w);
        const int sh = std::max(2, decoder.src_h);

        if (!viewporter) {
            out_w = max_out_w;
            out_h = max_out_h;
            return;
        }

        // Never upscale in CPU when wp_viewporter is available!
        // Only downscale if source exceeds maximum monitor dimensions (e.g. 4K video on 1080p screen).
        if (sw <= max_out_w && sh <= max_out_h) {
            out_w = sw;
            out_h = sh;
        } else {
            const double scale = std::min(
                static_cast<double>(max_out_w) / static_cast<double>(sw),
                static_cast<double>(max_out_h) / static_cast<double>(sh));
            out_w = std::max(2, static_cast<int>(sw * scale) & ~1);
            out_h = std::max(2, static_cast<int>(sh * scale) & ~1);
        }
    }

    int acquire_free_slot(int w, int h) {
        for (int i = 0; i < static_cast<int>(pool.size()); ++i) {
            if (pool[i].busy_count == 0 && i != active_slot) {
                if (ensure_shm_buffer(shm, pool[i], w, h)) {
                    return i;
                }
            }
        }
        // Fallback if only active_slot is free
        if (active_slot >= 0 && pool[active_slot].busy_count == 0) {
            if (ensure_shm_buffer(shm, pool[active_slot], w, h)) {
                return active_slot;
            }
        }
        return -1;
    }

    void present_slot_to_output(LayerOutput& out, int slot_idx, bool track_frame_cb);
};

void on_frame_done(void* data, wl_callback* cb, uint32_t) {
    auto* out = static_cast<LayerOutput*>(data);
    if (out->frame_cb == cb) {
        out->frame_cb = nullptr;
    }
    wl_callback_destroy(cb);
    out->waiting_frame = false;
}

const wl_callback_listener kFrameListener = {on_frame_done};

void App::present_slot_to_output(LayerOutput& out, int slot_idx, bool track_frame_cb) {
    if (!out.configured || out.closed || slot_idx < 0) return;
    ShmBuffer& buf = pool[slot_idx];
    if (!buf.buffer) return;

    // Aspect-fill (object-fit: cover) subpixel crop via wp_viewport
    if (out.viewport) {
        const int32_t bw_fx = buf.width * 256;
        const int32_t bh_fx = buf.height * 256;
        int32_t cx_fx = 0, cy_fx = 0, cw_fx = bw_fx, ch_fx = bh_fx;

        if (static_cast<int64_t>(buf.width) * out.height >
            static_cast<int64_t>(out.width) * buf.height) {
            // Buffer wider than monitor -> crop horizontally
            cw_fx = std::clamp<int32_t>(
                static_cast<int32_t>((static_cast<int64_t>(bh_fx) * out.width) / out.height),
                256, bw_fx);
            cx_fx = (bw_fx - cw_fx) / 2;
        } else {
            // Buffer taller/equal -> crop vertically
            ch_fx = std::clamp<int32_t>(
                static_cast<int32_t>((static_cast<int64_t>(bw_fx) * out.height) / out.width),
                256, bh_fx);
            cy_fx = (bh_fx - ch_fx) / 2;
        }

        viewport_set_source(out.viewport, cx_fx, cy_fx, cw_fx, ch_fx);
        viewport_set_destination(out.viewport, out.width, out.height);
    }

    if (track_frame_cb && !out.frame_cb) {
        out.frame_cb = wl_surface_frame(out.surface);
        wl_callback_add_listener(out.frame_cb, &kFrameListener, &out);
        out.waiting_frame = true;
    }

    ++buf.busy_count;
    wl_surface_attach(out.surface, buf.buffer, 0, 0);
    wl_surface_damage_buffer(out.surface, 0, 0, buf.width, buf.height);
    wl_surface_commit(out.surface);
    out.needs_present = false;
}

void on_layer_configure(void* data, zwlr_layer_surface_v1* surface,
                        uint32_t serial, uint32_t width, uint32_t height) {
    auto* out = static_cast<LayerOutput*>(data);
    layer_surface_ack_configure(surface, serial);

    if (width > 0) out->width = static_cast<int>(width);
    if (height > 0) out->height = static_cast<int>(height);

    // Mark entire background surface opaque so Hyprland skips blending behind it
    // and pauses frame callbacks when occluded by fullscreen/maximized windows.
    if (out->app && out->app->compositor) {
        wl_region* opaque = wl_compositor_create_region(out->app->compositor);
        wl_region_add(opaque, 0, 0, out->width, out->height);
        wl_surface_set_opaque_region(out->surface, opaque);
        wl_region_destroy(opaque);
    }

    out->configured = true;
    out->needs_present = true;

    // If we already have a decoded frame (e.g. static wallpaper or hotplugged monitor), present immediately
    if (out->app && out->app->active_slot >= 0) {
        out->app->present_slot_to_output(*out, out->app->active_slot, !out->app->static_mode);
    }
}

void on_layer_closed(void* data, zwlr_layer_surface_v1*) {
    auto* out = static_cast<LayerOutput*>(data);
    out->closed = true;
}

const zwlr_layer_surface_v1_listener kLayerSurfaceListener = {
    on_layer_configure,
    on_layer_closed,
};

void setup_output_surface(App& app, LayerOutput& out) {
    if (!app.compositor || !app.layer_shell || out.surface) return;

    out.surface = wl_compositor_create_surface(app.compositor);

    // Empty input region: never wake up on desktop mouse movements
    wl_region* empty_input = wl_compositor_create_region(app.compositor);
    wl_surface_set_input_region(out.surface, empty_input);
    wl_region_destroy(empty_input);

    if (app.viewporter) {
        out.viewport = viewporter_get_viewport(app.viewporter, out.surface);
    }

    out.layer_surface = layer_shell_get_surface(
        app.layer_shell, out.surface, out.output, LAYER_BACKGROUND, "wal-video");
    layer_surface_set_size(out.layer_surface, 0, 0);
    layer_surface_set_anchor(out.layer_surface, ANCHOR_ALL);
    layer_surface_set_exclusive_zone(out.layer_surface, -1);
    layer_surface_set_keyboard_interactivity(out.layer_surface, 0);
    layer_surface_add_listener(out.layer_surface, &kLayerSurfaceListener, &out);

    wl_surface_commit(out.surface);
}

void on_registry_global(void* data, wl_registry* reg, uint32_t name,
                        const char* iface, uint32_t version) {
    auto* app = static_cast<App*>(data);
    if (std::strcmp(iface, wl_compositor_interface.name) == 0) {
        app->compositor = static_cast<wl_compositor*>(
            wl_registry_bind(reg, name, &wl_compositor_interface, std::min(version, 4u)));
    } else if (std::strcmp(iface, wl_shm_interface.name) == 0) {
        app->shm = static_cast<wl_shm*>(
            wl_registry_bind(reg, name, &wl_shm_interface, 1u));
    } else if (std::strcmp(iface, zwlr_layer_shell_v1_interface.name) == 0) {
        app->layer_shell = static_cast<zwlr_layer_shell_v1*>(
            wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, std::min(version, 4u)));
    } else if (std::strcmp(iface, wp_viewporter_interface.name) == 0) {
        app->viewporter = static_cast<wp_viewporter*>(
            wl_registry_bind(reg, name, &wp_viewporter_interface, 1u));
    } else if (std::strcmp(iface, wl_output_interface.name) == 0) {
        auto out = std::make_unique<LayerOutput>();
        out->app = app;
        out->global_name = name;
        out->output = static_cast<wl_output*>(
            wl_registry_bind(reg, name, &wl_output_interface, std::min(version, 3u)));
        LayerOutput* raw = out.get();
        app->outputs.push_back(std::move(out));
        if (app->compositor && app->layer_shell) {
            setup_output_surface(*app, *raw);
        }
    }
}

void on_registry_remove(void* data, wl_registry*, uint32_t name) {
    auto* app = static_cast<App*>(data);
    std::erase_if(app->outputs, [name](const std::unique_ptr<LayerOutput>& o) {
        return o->global_name == name;
    });
}

const wl_registry_listener kRegistryListener = {
    on_registry_global,
    on_registry_remove,
};

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "Usage: %s <media_file> [max_fps]\n", argv[0]);
        return 1;
    }

    const std::string media_path = argv[1];
    int max_fps = 30;
    if (argc >= 3) {
        int parsed = std::atoi(argv[2]);
        if (parsed >= 1 && parsed <= 240) {
            max_fps = parsed;
        }
    }

    struct sigaction sa{};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    av_log_set_level(AV_LOG_QUIET);

    App app;
    if (!app.decoder.open(media_path, max_fps)) {
        std::fprintf(stderr, "wal-video: failed to open media '%s'\n", media_path.c_str());
        return 1;
    }

    app.display = wl_display_connect(nullptr);
    if (!app.display) {
        std::fprintf(stderr, "wal-video: failed to connect to Wayland display\n");
        return 1;
    }

    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &kRegistryListener, &app);
    wl_display_roundtrip(app.display);

    if (!app.compositor || !app.shm || !app.layer_shell) {
        std::fprintf(stderr, "wal-video: compositor missing required Wayland globals\n");
        wl_display_disconnect(app.display);
        return 1;
    }

    // Fallback if compositor exposed 0 wl_outputs yet: create a default output-less layer surface
    if (app.outputs.empty()) {
        auto out = std::make_unique<LayerOutput>();
        out->app = &app;
        app.outputs.push_back(std::move(out));
    }

    for (auto& out : app.outputs) {
        setup_output_surface(app, *out);
    }
    wl_display_roundtrip(app.display);

    const int wl_fd = wl_display_get_fd(app.display);
    int64_t next_deadline_ns = monotonic_ns();
    bool first_frame_rendered = false;

    while (!g_stop) {
        // Remove any closed outputs
        std::erase_if(app.outputs, [](const std::unique_ptr<LayerOutput>& o) {
            return o->closed;
        });

        bool any_configured = false;
        bool any_ready_for_frame = false;
        for (const auto& o : app.outputs) {
            if (o->configured) {
                any_configured = true;
                if (!o->waiting_frame || o->needs_present) {
                    any_ready_for_frame = true;
                }
            }
        }

        int timeout_ms = -1;

        if (!app.static_mode && any_configured) {
            const int64_t now = monotonic_ns();
            if (now >= next_deadline_ns) {
                if (!any_ready_for_frame) {
                    // Frame deadline arrived AND compositor still hasn't fired wl_surface_frame ->
                    // wallpaper is occluded by windows; sleep at 0.00% CPU until frame callback fires!
                    app.paused_by_occlusion = true;
                    timeout_ms = -1;
                } else {
                    if (app.paused_by_occlusion) {
                        app.paused_by_occlusion = false;
                        next_deadline_ns = now;
                    }

                    int target_w = 0, target_h = 0;
                    app.compute_target_buffer_size(target_w, target_h);

                    int slot = app.acquire_free_slot(target_w, target_h);
                    if (slot >= 0) {
                        double delay_sec = 1.0 / 30.0;
                        if (app.decoder.render_next_frame(
                                app.pool[slot].data, target_w, target_h, delay_sec)) {
                            app.active_slot = slot;

                            if (!first_frame_rendered) {
                                first_frame_rendered = true;
                                app.decoder.probe_if_single_frame();
                                if (app.decoder.is_static_single_frame) {
                                    // Static image (1 frame): free entire LibAV decoder & trim heap!
                                    app.static_mode = true;
                                    app.decoder.close_all();
                                    malloc_trim(0);
                                }
                            }

                            for (auto& o : app.outputs) {
                                if (o->configured && (!o->waiting_frame || o->needs_present)) {
                                    app.present_slot_to_output(*o, slot, !app.static_mode);
                                }
                            }

                            const int64_t step_ns =
                                static_cast<int64_t>(delay_sec * 1'000'000'000.0);
                            next_deadline_ns += step_ns;
                            const int64_t after_render = monotonic_ns();
                            if (next_deadline_ns < after_render) {
                                next_deadline_ns = after_render + std::min<int64_t>(step_ns, 4'000'000LL);
                            }
                        } else if (app.decoder.is_static_single_frame && app.active_slot >= 0) {
                            app.static_mode = true;
                            app.decoder.close_all();
                            malloc_trim(0);
                        } else {
                            // Unrecoverable decode error -> sleep instead of spinning
                            next_deadline_ns = monotonic_ns() + 500'000'000LL;
                        }
                    } else {
                        // All buffers temporarily held by compositor; wait for wl_buffer.release
                        timeout_ms = 16;
                    }
                }
            }

            if (!app.static_mode && !app.paused_by_occlusion && timeout_ms < 0) {
                const int64_t rem_ns = next_deadline_ns - monotonic_ns();
                timeout_ms = (rem_ns <= 0) ? 0 : static_cast<int>((rem_ns + 999'999LL) / 1'000'000LL);
            }
        }

        while (wl_display_prepare_read(app.display) != 0) {
            if (wl_display_dispatch_pending(app.display) < 0) {
                g_stop = 1;
                break;
            }
        }
        if (g_stop) break;

        if (wl_display_flush(app.display) < 0) {
            wl_display_cancel_read(app.display);
            break;
        }

        pollfd pfd{wl_fd, POLLIN, 0};
        int pr = poll(&pfd, 1, timeout_ms);
        if (pr > 0 && (pfd.revents & POLLIN)) {
            if (wl_display_read_events(app.display) < 0) break;
            if (wl_display_dispatch_pending(app.display) < 0) break;
        } else {
            wl_display_cancel_read(app.display);
            if (pr > 0 && (pfd.revents & (POLLERR | POLLHUP))) break;
        }
    }

    app.decoder.close_all();
    app.outputs.clear();
    for (auto& slot : app.pool) {
        slot.destroy();
    }
    if (app.viewporter) viewporter_destroy(app.viewporter);
    if (app.layer_shell) layer_shell_destroy(app.layer_shell);
    if (app.shm) wl_shm_destroy(app.shm);
    if (app.compositor) wl_compositor_destroy(app.compositor);
    if (app.registry) wl_registry_destroy(app.registry);
    if (app.display) wl_display_disconnect(app.display);
    return 0;
}
