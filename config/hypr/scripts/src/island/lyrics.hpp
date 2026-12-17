#pragma once
// ==============================================================================
// lyrics.hpp - Multi-provider HTTPS lyrics fetch, art cache & palette extraction
// ==============================================================================

#include "core.hpp"

namespace island {

struct LyricsData {
    std::vector<std::pair<double, std::string>> synced;
    std::string plain;
    bool instrumental = false;
    std::string source;
    std::string error;
};

bool is_lrc_credit_line(std::string_view line);
std::vector<std::pair<double, std::string>> parse_lrc(const std::string& lrc_text, bool strip_credits = false);
std::string clean_track_name(const std::string& title);

struct HttpResp {
    CURLcode code = CURLE_OK;
    long status = 0;
    std::string body;

    bool is_ssl_err() const {
        return code == CURLE_SSL_CONNECT_ERROR
            || code == CURLE_PEER_FAILED_VERIFICATION
            || code == CURLE_SSL_CERTPROBLEM
            || code == CURLE_SSL_CACERT_BADFILE;
    }
};

HttpResp https_get_verified(const std::string& url, long timeout_ms = 4500, const std::vector<std::string>& extra_headers = {});
LyricsData fetch_lyrics_netease(const std::string& artist, const std::string& title, double duration, bool& had_ssl, bool& had_net);
LyricsData fetch_lyrics(const std::string& artist, const std::string& title, const std::string& album, double duration, bool force = false);
std::string fetch_art_file(const std::string& art_url);

void rgb_to_hsv(double r, double g, double b, double& h, double& s, double& v);
std::string hsv_to_hex(double h, double s, double v);
std::optional<Palette> extract_art_palette(GdkPixbuf* pix, const Palette& base);

} // namespace island
