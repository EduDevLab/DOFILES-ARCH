// ==============================================================================
// lyrics.cpp - Verified-HTTPS lyrics providers, art cache & palette extraction
// ==============================================================================

#include "lyrics.hpp"

namespace island {

bool is_lrc_credit_line(std::string_view line) {
    static const std::array<std::string_view, 19> prefixes = {
        "作词", "作曲", "编曲", "制作人", "混音", "母带", "录音",
        "吉他", "贝斯", "鼓", "键盘", "和声", "词", "曲",
        "监制", "统筹", "出品", "OP", "SP"
    };
    std::string s = hypr::trim(line);
    for (auto pref : prefixes) {
        if (s.size() > pref.size()) {
            bool match = true;
            for (size_t i = 0; i < pref.size(); ++i) {
                if (std::tolower(static_cast<unsigned char>(s[i])) != std::tolower(static_cast<unsigned char>(pref[i]))) {
                    match = false;
                    break;
                }
            }
            if (match) {
                std::string rest = hypr::trim(std::string_view(s).substr(pref.size()));
                if (rest.rfind(":", 0) == 0 || rest.rfind("：", 0) == 0) return true;
            }
        }
    }
    return false;
}

std::vector<std::pair<double, std::string>> parse_lrc(const std::string& lrc_text, bool strip_credits) {
    std::vector<std::pair<double, std::string>> out;
    static const std::regex ts_re(R"(\[(\d+):(\d+(?:\.\d+)?)\])");
    for (const auto& raw : hypr::split_lines(lrc_text)) {
        std::vector<double> times;
        for (std::sregex_iterator it(raw.begin(), raw.end(), ts_re), end; it != end; ++it) {
            try {
                double t = std::stoi((*it)[1].str()) * 60.0 + std::stod((*it)[2].str());
                times.push_back(t);
            } catch (...) {}
        }
        if (times.empty()) continue;
        std::string lyric = hypr::trim(std::regex_replace(raw, ts_re, ""));
        if (lyric.empty()) continue;
        if (strip_credits && is_lrc_credit_line(lyric)) continue;
        for (double t : times) {
            out.emplace_back(t, lyric);
        }
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    return out;
}

std::string clean_track_name(const std::string& title) {
    static const std::regex re1(R"(\s*[\(\[].*?(remaster|feat|ft\.|version|edit|live|deluxe|bonus).*?[\)\]])", std::regex::icase);
    static const std::regex re2(R"(\s*-\s*(remaster|live|radio edit|single version).*$)", std::regex::icase);
    std::string s = std::regex_replace(title, re1, "");
    s = hypr::trim(std::regex_replace(s, re2, ""));
    return s.empty() ? title : s;
}

// Strictly verified HTTPS GET (CURLOPT_SSL_VERIFYPEER = 1L, VERIFYHOST = 2L)
HttpResp https_get_verified(const std::string& url, long timeout_ms, const std::vector<std::string>& extra_headers) {
    HttpResp out;
    CURL* curl = curl_easy_init();
    if (!curl) {
        out.code = CURLE_FAILED_INIT;
        return out;
    }
    curl_slist* hdrs = nullptr;
    hdrs = curl_slist_append(hdrs, "User-Agent: HyprlandDynamicIsland/2.0 (https://github.com/EduDevLab/DOFILES-ARCH)");
    for (const auto& h : extra_headers) hdrs = curl_slist_append(hdrs, h.c_str());

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, localsend::curl_write_str_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &out.body);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, std::min<long>(timeout_ms, 3000L));
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeout_ms);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);

    out.code = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &out.status);
    curl_slist_free_all(hdrs);
    curl_easy_cleanup(curl);
    return out;
}

LyricsData fetch_lyrics_netease(const std::string& artist, const std::string& title, double duration, bool& had_ssl, bool& had_net) {
    LyricsData res;
    res.source = "netease";
    std::string primary_artist = hypr::trim(artist.substr(0, artist.find(',')));
    std::string clean_t = clean_track_name(title);
    std::string query = hypr::trim(primary_artist + " " + clean_t);
    if (query.empty()) query = title;

    std::vector<std::string> hdrs = {"Referer: https://music.163.com/"};
    auto sresp = https_get_verified(
        "https://music.163.com/api/search/get?type=1&limit=8&s=" + localsend::url_encode(query),
        6500, hdrs
    );
    if (sresp.code != CURLE_OK) {
        if (sresp.is_ssl_err()) had_ssl = true; else had_net = true;
        return res;
    }
    if (sresp.status != 200 || sresp.body.empty()) return res;

    try {
        auto sdata = json::parse(sresp.body);
        if (!sdata.contains("result") || !sdata["result"].is_object()) return res;
        auto songs = sdata["result"].value("songs", json::array());
        if (!songs.is_array() || songs.empty()) return res;

        auto to_low = [](std::string s) {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        };
        std::string t_low = to_low(clean_t);
        std::string a_low = to_low(primary_artist);

        struct Cand {
            int64_t id = 0;
            int neg_pts = 0;
            double dur_diff = 0.0;
        };
        std::vector<Cand> cands;
        for (const auto& song : songs) {
            if (!song.is_object() || !song.contains("id")) continue;
            int64_t sid = song["id"].is_number_integer() ? song["id"].get<int64_t>() : 0;
            if (sid <= 0) continue;
            std::string sname = to_low(song.value("name", ""));
            std::string sartists;
            if (song.contains("artists") && song["artists"].is_array()) {
                for (const auto& a : song["artists"]) {
                    if (a.is_object()) sartists += to_low(a.value("name", "")) + " ";
                }
            }
            int pts = 0;
            if (!t_low.empty() && (sname.find(t_low) != std::string::npos || t_low.find(sname) != std::string::npos)) pts += 2;
            if (!a_low.empty() && sartists.find(a_low) != std::string::npos) pts += 2;
            double sdur = song.value("duration", 0.0) / 1000.0;
            double ddiff = (duration > 1.0 && sdur > 1.0) ? std::abs(sdur - duration) : 0.0;
            cands.push_back({sid, -pts, ddiff});
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& x, const Cand& y) {
            if (x.neg_pts != y.neg_pts) return x.neg_pts < y.neg_pts;
            return x.dur_diff < y.dur_diff;
        });

        size_t limit = std::min<size_t>(3, cands.size());
        for (size_t i = 0; i < limit; ++i) {
            auto lresp = https_get_verified(
                "https://music.163.com/api/song/lyric?id=" + std::to_string(cands[i].id) + "&lv=1&kv=1&tv=-1",
                6500, hdrs
            );
            if (lresp.code != CURLE_OK || lresp.status != 200) continue;
            auto ldata = json::parse(lresp.body);
            if (ldata.value("nolyric", false)) {
                res.instrumental = true;
                return res;
            }
            std::string lrc_txt;
            if (ldata.contains("lrc") && ldata["lrc"].is_object()) {
                lrc_txt = hypr::trim(ldata["lrc"].value("lyric", ""));
            }
            if (lrc_txt.empty()) continue;
            if (lrc_txt.find("纯音乐") != std::string::npos && lrc_txt.size() < 100) {
                res.instrumental = true;
                return res;
            }
            auto parsed = parse_lrc(lrc_txt, true);
            if (!parsed.empty()) {
                res.synced = std::move(parsed);
                return res;
            }
            static const std::regex ts_re(R"(\[\d+:\d+(?:\.\d+)?\])");
            std::string plain = hypr::trim(std::regex_replace(lrc_txt, ts_re, ""));
            if (!plain.empty()) {
                res.plain = std::move(plain);
                return res;
            }
        }
    } catch (...) {}
    return res;
}

LyricsData fetch_lyrics(const std::string& artist, const std::string& title, const std::string& album, double duration, bool force) {
    std::error_code ec;
    fs::create_directories(lyrics_cache_dir(), ec);

    std::string key_in = artist + "|" + title;
    std::transform(key_in.begin(), key_in.end(), key_in.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    fs::path cache_file = lyrics_cache_dir() / (localsend::sha1_hex(key_in) + ".json");

    if (!force && fs::is_regular_file(cache_file, ec)) {
        try {
            auto j = json::parse(hypr::read_file_fast(cache_file));
            if (j.is_object()) {
                LyricsData cached;
                cached.instrumental = j.value("instrumental", false);
                cached.plain        = j.value("plain", "");
                cached.source       = j.value("source", "");
                if (j.contains("synced") && j["synced"].is_array()) {
                    for (const auto& item : j["synced"]) {
                        if (item.is_array() && item.size() >= 2 && item[0].is_number() && item[1].is_string()) {
                            cached.synced.emplace_back(item[0].get<double>(), item[1].get<std::string>());
                        }
                    }
                }
                if (!cached.synced.empty() || !cached.plain.empty() || cached.instrumental) {
                    return cached;
                }
            }
        } catch (...) {}
    }

    LyricsData res;
    bool had_ssl_err = false;
    bool had_net_err = false;
    bool lrclib_blocked = false;

    auto apply_lrclib_obj = [&](const json& obj) {
        if (!obj.is_object()) return;
        if (obj.value("instrumental", false)) {
            res.instrumental = true;
            res.source = "lrclib";
        } else if (obj.contains("syncedLyrics") && obj["syncedLyrics"].is_string() && !obj["syncedLyrics"].get<std::string>().empty()) {
            res.synced = parse_lrc(obj["syncedLyrics"].get<std::string>());
            res.source = "lrclib";
        } else if (obj.contains("plainLyrics") && obj["plainLyrics"].is_string() && !obj["plainLyrics"].get<std::string>().empty()) {
            res.plain = obj["plainLyrics"].get<std::string>();
            res.source = "lrclib";
        }
    };

    // 1. LRCLIB exact lookup
    {
        std::string url = "https://lrclib.net/api/get?artist_name=" + localsend::url_encode(artist)
                        + "&track_name=" + localsend::url_encode(title);
        if (!album.empty()) url += "&album_name=" + localsend::url_encode(album);
        if (duration > 1.0) url += "&duration=" + std::to_string(static_cast<int>(std::round(duration)));
        auto r = https_get_verified(url, 4500);
        if (r.code != CURLE_OK) {
            if (r.is_ssl_err()) { had_ssl_err = true; lrclib_blocked = true; }
            else had_net_err = true;
        } else if (r.status == 200 && !r.body.empty()) {
            try { apply_lrclib_obj(json::parse(r.body)); } catch (...) {}
        }
    }

    // 2. LRCLIB search fallback (skipped immediately if firewall blocks LRCLIB TLS)
    if (!lrclib_blocked && res.synced.empty() && res.plain.empty() && !res.instrumental) {
        std::string primary_artist = hypr::trim(artist.substr(0, artist.find(',')));
        std::string q = primary_artist + " " + clean_track_name(title);
        auto r = https_get_verified("https://lrclib.net/api/search?q=" + localsend::url_encode(q), 4500);
        if (r.code != CURLE_OK) {
            if (r.is_ssl_err()) had_ssl_err = true; else had_net_err = true;
        } else if (r.status == 200 && !r.body.empty()) {
            try {
                auto items = json::parse(r.body);
                if (items.is_array() && !items.empty()) {
                    const json* best = nullptr;
                    double best_diff = 1e9;
                    for (const auto& it : items) {
                        if (it.is_object() && it.contains("syncedLyrics") && it["syncedLyrics"].is_string() && !it["syncedLyrics"].get<std::string>().empty()) {
                            double d = (duration > 1.0) ? std::abs(it.value("duration", 0.0) - duration) : 0.0;
                            if (!best || d < best_diff) { best = &it; best_diff = d; }
                        }
                    }
                    apply_lrclib_obj(best ? *best : items[0]);
                }
            } catch (...) {}
        }
    }

    // 3. NetEase Cloud Music fallback (verified HTTPS synced LRC)
    if (res.synced.empty() && res.plain.empty() && !res.instrumental) {
        auto ne = fetch_lyrics_netease(artist, title, duration, had_ssl_err, had_net_err);
        if (!ne.synced.empty() || !ne.plain.empty() || ne.instrumental) {
            res = std::move(ne);
        }
    }

    // 4. Lyrics.ovh plain lyrics fallback
    if (res.synced.empty() && res.plain.empty() && !res.instrumental) {
        std::string primary_artist = hypr::trim(artist.substr(0, artist.find(',')));
        std::string url = "https://api.lyrics.ovh/v1/" + localsend::url_encode(primary_artist)
                        + "/" + localsend::url_encode(clean_track_name(title));
        auto r = https_get_verified(url, 4000);
        if (r.code != CURLE_OK) {
            if (r.is_ssl_err()) had_ssl_err = true; else had_net_err = true;
        } else if (r.status == 200 && !r.body.empty()) {
            try {
                auto j = json::parse(r.body);
                std::string lyr = hypr::trim(j.value("lyrics", ""));
                if (!lyr.empty()) {
                    res.plain = std::move(lyr);
                    res.source = "lyrics.ovh";
                }
            } catch (...) {}
        }
    }

    if (!res.synced.empty() || !res.plain.empty() || res.instrumental) {
        json j_sync = json::array();
        for (const auto& [ts, txt] : res.synced) j_sync.push_back(json::array({ts, txt}));
        json out_j = {
            {"synced", std::move(j_sync)},
            {"plain", res.plain},
            {"instrumental", res.instrumental},
            {"source", res.source},
            {"error", ""},
        };
        hypr::write_file_atomic(cache_file, out_j.dump());
    } else if (had_ssl_err) {
        res.error = "ssl";
    } else if (had_net_err) {
        res.error = "network";
    }
    return res;
}

std::string fetch_art_file(const std::string& art_url) {
    if (art_url.empty()) return {};
    if (art_url.rfind("file://", 0) == 0) {
        std::string local = url_decode(std::string_view(art_url).substr(7));
        std::error_code ec;
        return fs::is_regular_file(local, ec) ? local : "";
    }
    if (art_url.rfind("http://", 0) != 0 && art_url.rfind("https://", 0) != 0) return {};

    std::error_code ec;
    fs::create_directories(art_cache_dir(), ec);
    fs::path target = art_cache_dir() / (localsend::sha1_hex(art_url) + ".img");
    if (fs::is_regular_file(target, ec) && fs::file_size(target, ec) > 0) {
        return target.string();
    }
    auto resp = https_get_verified(art_url, 4500);
    if (resp.code == CURLE_OK && resp.status == 200 && !resp.body.empty()) {
        if (hypr::write_file_atomic(target, resp.body)) {
            return target.string();
        }
    }
    return {};
}

void rgb_to_hsv(double r, double g, double b, double& h, double& s, double& v) {
    double mx = std::max({r, g, b});
    double mn = std::min({r, g, b});
    v = mx;
    double d = mx - mn;
    s = (mx <= 0.0) ? 0.0 : (d / mx);
    if (d <= 1e-6) {
        h = 0.0;
        return;
    }
    if (mx == r)      h = std::fmod((g - b) / d + 6.0, 6.0) / 6.0;
    else if (mx == g) h = ((b - r) / d + 2.0) / 6.0;
    else              h = ((r - g) / d + 4.0) / 6.0;
}

std::string hsv_to_hex(double h, double s, double v) {
    h = h - std::floor(h);
    s = std::clamp(s, 0.0, 1.0);
    v = std::clamp(v, 0.0, 1.0);
    double c = v * s;
    double x = c * (1.0 - std::abs(std::fmod(h * 6.0, 2.0) - 1.0));
    double m = v - c;
    double r = 0, g = 0, b = 0;
    int sector = static_cast<int>(h * 6.0) % 6;
    switch (sector) {
        case 0: r = c; g = x; b = 0; break;
        case 1: r = x; g = c; b = 0; break;
        case 2: r = 0; g = c; b = x; break;
        case 3: r = 0; g = x; b = c; break;
        case 4: r = x; g = 0; b = c; break;
        default:r = c; g = 0; b = x; break;
    }
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X",
                  static_cast<int>(std::round((r + m) * 255.0)),
                  static_cast<int>(std::round((g + m) * 255.0)),
                  static_cast<int>(std::round((b + m) * 255.0)));
    return buf;
}

std::optional<Palette> extract_art_palette(GdkPixbuf* pix, const Palette& base) {
    if (!pix) return std::nullopt;
    GdkPixbuf* small = gdk_pixbuf_scale_simple(pix, 24, 24, GDK_INTERP_NEAREST);
    if (!small) return std::nullopt;

    const guchar* pixels = gdk_pixbuf_get_pixels(small);
    int n_ch = gdk_pixbuf_get_n_channels(small);
    int stride = gdk_pixbuf_get_rowstride(small);
    int w = gdk_pixbuf_get_width(small);
    int h = gdk_pixbuf_get_height(small);

    struct Bucket { double weight = 0, h_sin = 0, h_cos = 0, s_sum = 0; };
    std::array<Bucket, 12> buckets{};

    for (int y = 0; y < h; ++y) {
        const guchar* row = pixels + y * stride;
        for (int x = 0; x < w; ++x) {
            const guchar* px = row + x * n_ch;
            double hue = 0, sat = 0, val = 0;
            rgb_to_hsv(px[0] / 255.0, px[1] / 255.0, px[2] / 255.0, hue, sat, val);
            if (val < 0.18 || sat < 0.20) continue;
            double wt = std::pow(sat, 3.0) * std::pow(val, 1.3);
            int idx = static_cast<int>(hue * 12.0) % 12;
            double rad = hue * 2.0 * M_PI;
            buckets[idx].weight += wt;
            buckets[idx].h_sin  += std::sin(rad) * wt;
            buckets[idx].h_cos  += std::cos(rad) * wt;
            buckets[idx].s_sum  += sat * wt;
        }
    }
    g_object_unref(small);

    const auto* best = &buckets[0];
    for (const auto& b : buckets) {
        if (b.weight > best->weight) best = &b;
    }

    Palette sp = base;
    if (best->weight <= 0.01) {
        sp.primary      = "#E2E8F0";
        sp.secondary    = "#94A3B8";
        sp.bg           = "#0B0D10";
        sp.bg_alt       = "#13171C";
        sp.bg_highlight = "#222933";
        return sp;
    }

    double avg_hue = std::atan2(best->h_sin, best->h_cos) / (2.0 * M_PI);
    if (avg_hue < 0.0) avg_hue += 1.0;
    double avg_sat = best->s_sum / best->weight;
    double vivid_s = std::clamp(avg_sat * 1.15, 0.75, 0.96);

    sp.primary      = hsv_to_hex(avg_hue, vivid_s, 1.0);
    sp.secondary    = hsv_to_hex(avg_hue, vivid_s * 0.90, 0.64);
    sp.bg           = hsv_to_hex(avg_hue, 0.55 * vivid_s, 0.06);
    sp.bg_alt       = hsv_to_hex(avg_hue, 0.55 * vivid_s, 0.11);
    sp.bg_highlight = hsv_to_hex(avg_hue, 0.58 * vivid_s, 0.20);
    return sp;
}

} // namespace island
