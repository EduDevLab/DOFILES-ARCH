#pragma once
// ==============================================================================
// localsend_proto.hpp - Native C++20 LocalSend v2 Protocol Implementation
//
// Zero-overhead LAN discovery & direct transfer:
//   1. Passive UDP multicast listener explicitly bound to active LAN IP (avoids docker0)
//   2. Persistent peer cache (~/.cache/localsend_peers.json) + /proc/net/arp priority probe
//   3. Bounded 32-thread /24 non-blocking TCP + HTTPS/HTTP sweep with live callbacks
//   4. Streaming libcurl file & text upload + #XX / IP quick lookup
// ==============================================================================

#include "common.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <curl/curl.h>
#include <functional>
#include <iomanip>
#include <mutex>
#include <netinet/in.h>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <optional>
#include <poll.h>
#include <random>
#include <set>
#include <sys/socket.h>
#include <thread>
#include <unordered_map>

namespace localsend {

using json = nlohmann::json;
namespace fs = std::filesystem;

inline constexpr const char* MULTICAST_GROUP = "224.0.0.167";
inline constexpr int DEFAULT_PORT = 53317;

struct Peer {
    std::string ip;
    int port = DEFAULT_PORT;
    std::string protocol = "https";
    std::string alias;
    std::string deviceModel;
    std::string deviceType = "desktop";
    std::string fingerprint;
};

inline json peer_to_json(const Peer& p) {
    return json{
        {"ip", p.ip},
        {"port", p.port},
        {"protocol", p.protocol},
        {"alias", p.alias},
        {"deviceModel", p.deviceModel},
        {"deviceType", p.deviceType},
        {"fingerprint", p.fingerprint},
    };
}

inline std::optional<Peer> peer_from_json(const json& j, const std::string& fallback_ip = "", int fallback_port = DEFAULT_PORT, const std::string& fallback_proto = "https") {
    if (!j.is_object()) return std::nullopt;
    std::string alias = j.value("alias", "");
    std::string ip = j.value("ip", fallback_ip);
    if (alias.empty() || ip.empty()) return std::nullopt;
    Peer p;
    p.ip = ip;
    if (j.contains("port") && j["port"].is_number_integer()) {
        p.port = j["port"].get<int>();
    } else {
        p.port = fallback_port;
    }
    if (p.port <= 0) p.port = DEFAULT_PORT;
    p.protocol = j.value("protocol", fallback_proto);
    if (p.protocol != "http" && p.protocol != "https") p.protocol = fallback_proto;
    p.alias = alias;
    p.deviceModel = j.value("deviceModel", "");
    p.deviceType = j.value("deviceType", "desktop");
    p.fingerprint = j.value("fingerprint", "");
    return p;
}

inline fs::path peers_cache_file() {
    return hypr::xdg_cache_home() / "localsend_peers.json";
}

inline fs::path ls_prefs_file() {
    return fs::path(hypr::home_dir()) / ".local/share/org.localsend.localsend_app/shared_preferences.json";
}

inline std::mutex& cache_mutex() {
    static std::mutex m;
    return m;
}

inline std::string get_local_ip() {
    int sock = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return "127.0.0.1";

    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(80);
    ::inet_pton(AF_INET, "8.8.8.8", &dst.sin_addr);

    std::string ip = "127.0.0.1";
    if (::connect(sock, reinterpret_cast<sockaddr*>(&dst), sizeof(dst)) == 0) {
        sockaddr_in name{};
        socklen_t namelen = sizeof(name);
        if (::getsockname(sock, reinterpret_cast<sockaddr*>(&name), &namelen) == 0) {
            char buf[INET_ADDRSTRLEN]{};
            if (::inet_ntop(AF_INET, &name.sin_addr, buf, sizeof(buf))) {
                ip = buf;
            }
        }
    }
    ::close(sock);
    return ip;
}

inline std::string get_hostname_str() {
    char buf[256]{};
    if (::gethostname(buf, sizeof(buf) - 1) == 0 && buf[0] != '\0') {
        return std::string(buf);
    }
    return "archlinux";
}

inline std::string get_saved_alias() {
    fs::path pf = ls_prefs_file();
    std::error_code ec;
    if (fs::is_regular_file(pf, ec)) {
        try {
            auto j = json::parse(hypr::read_file_fast(pf));
            if (j.is_object() && j.contains("flutter.ls_alias") && j["flutter.ls_alias"].is_string()) {
                std::string a = hypr::trim(j["flutter.ls_alias"].get<std::string>());
                if (!a.empty()) return a;
            }
        } catch (...) {}
    }
    return get_hostname_str();
}

inline std::string digest_hex(const EVP_MD* md, std::string_view data) {
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (!ctx) return {};
    unsigned char hash[EVP_MAX_MD_SIZE]{};
    unsigned int len = 0;
    bool ok = EVP_DigestInit_ex(ctx, md, nullptr) == 1
           && EVP_DigestUpdate(ctx, data.data(), data.size()) == 1
           && EVP_DigestFinal_ex(ctx, hash, &len) == 1;
    EVP_MD_CTX_free(ctx);
    if (!ok) return {};
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (unsigned int i = 0; i < len; ++i) {
        oss << std::setw(2) << static_cast<int>(hash[i]);
    }
    return oss.str();
}

inline std::string sha256_hex(std::string_view data) {
    return digest_hex(EVP_sha256(), data);
}

inline std::string sha1_hex(std::string_view data) {
    return digest_hex(EVP_sha1(), data);
}

inline std::string sha256_file_hex(const fs::path& p) {
    std::error_code ec;
    auto sz = fs::file_size(p, ec);
    if (ec || sz > 120ULL * 1024ULL * 1024ULL) return {};
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};

    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (!ctx) return {};
    if (EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr) != 1) {
        EVP_MD_CTX_free(ctx);
        return {};
    }
    std::vector<char> buf(256 * 1024);
    while (ifs) {
        ifs.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        std::streamsize got = ifs.gcount();
        if (got > 0) {
            EVP_DigestUpdate(ctx, buf.data(), static_cast<size_t>(got));
        }
    }
    unsigned char hash[EVP_MAX_MD_SIZE]{};
    unsigned int len = 0;
    bool ok = EVP_DigestFinal_ex(ctx, hash, &len) == 1;
    EVP_MD_CTX_free(ctx);
    if (!ok) return {};

    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (unsigned int i = 0; i < len; ++i) {
        oss << std::setw(2) << static_cast<int>(hash[i]);
    }
    return oss.str();
}

inline std::string random_hex(size_t n_chars) {
    static thread_local std::mt19937 rng{std::random_device{}()};
    static constexpr const char* hex_chars = "0123456789abcdef";
    std::uniform_int_distribution<int> dist(0, 15);
    std::string out;
    out.reserve(n_chars);
    for (size_t i = 0; i < n_chars; ++i) {
        out.push_back(hex_chars[dist(rng)]);
    }
    return out;
}

inline std::string url_encode(std::string_view value) {
    std::ostringstream escaped;
    escaped.fill('0');
    escaped << std::hex << std::uppercase;
    for (unsigned char c : value) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            escaped << static_cast<char>(c);
        } else {
            escaped << '%' << std::setw(2) << static_cast<int>(c);
        }
    }
    return escaped.str();
}

inline json local_device_info(const std::string& alias = "", int port = DEFAULT_PORT) {
    std::string host = alias.empty() ? get_saved_alias() : alias;
    std::string fp = sha256_hex("hypr-island-" + get_hostname_str());
    if (fp.size() > 32) fp.resize(32);
    return json{
        {"alias", host},
        {"version", "2.1"},
        {"deviceModel", "Arch Linux"},
        {"deviceType", "desktop"},
        {"fingerprint", fp},
        {"port", port},
        {"protocol", "https"},
        {"download", false},
    };
}

inline std::vector<Peer> load_cached_peers() {
    std::lock_guard<std::mutex> lk(cache_mutex());
    std::vector<Peer> out;
    fs::path cf = peers_cache_file();
    std::error_code ec;
    if (!fs::is_regular_file(cf, ec)) return out;
    try {
        auto j = json::parse(hypr::read_file_fast(cf));
        if (j.is_array()) {
            for (const auto& item : j) {
                if (auto p = peer_from_json(item)) {
                    out.push_back(*p);
                }
            }
        }
    } catch (...) {}
    return out;
}

inline void save_cached_peer(const Peer& peer) {
    if (peer.ip.empty() || peer.alias.empty()) return;
    std::lock_guard<std::mutex> lk(cache_mutex());
    fs::path cf = peers_cache_file();
    std::unordered_map<std::string, Peer> by_ip;
    std::error_code ec;
    if (fs::is_regular_file(cf, ec)) {
        try {
            auto j = json::parse(hypr::read_file_fast(cf));
            if (j.is_array()) {
                for (const auto& item : j) {
                    if (auto ep = peer_from_json(item)) {
                        by_ip[ep->ip] = *ep;
                    }
                }
            }
        } catch (...) {}
    }
    by_ip[peer.ip] = peer;
    json arr = json::array();
    for (const auto& [_, p] : by_ip) {
        arr.push_back(peer_to_json(p));
    }
    hypr::write_file_atomic(cf, arr.dump(2));
}

// Zero-subprocess ARP table reader directly from /proc/net/arp
inline std::vector<std::string> get_arp_ips(const std::string& local_ip) {
    std::vector<std::string> ips;
    std::ifstream ifs("/proc/net/arp");
    if (!ifs) return ips;
    std::string line;
    bool first = true;
    while (std::getline(ifs, line)) {
        if (first) { first = false; continue; }
        std::istringstream iss(line);
        std::string ip, hw_type, flags;
        if (!(iss >> ip >> hw_type >> flags)) continue;
        if (flags == "0x0" || ip == local_ip || ip.find('.') == std::string::npos) continue;
        ips.push_back(ip);
    }
    return ips;
}

inline bool is_valid_ipv4(const std::string& s) {
    in_addr addr{};
    return ::inet_pton(AF_INET, s.c_str(), &addr) == 1;
}

inline std::optional<std::string> resolve_ip_or_hashtag(std::string_view raw, const std::string& local_ip_in = "") {
    std::string s = hypr::trim(raw);
    if (s.empty()) return std::nullopt;
    if (is_valid_ipv4(s)) return s;

    std::string num_part = s;
    if (!num_part.empty() && (num_part[0] == '#' || num_part[0] == '.')) {
        num_part.erase(0, 1);
    }
    if (!num_part.empty() && num_part.size() <= 3 &&
        std::all_of(num_part.begin(), num_part.end(), [](unsigned char c) { return std::isdigit(c); })) {
        int octet = std::stoi(num_part);
        if (octet >= 1 && octet <= 254) {
            std::string lip = local_ip_in.empty() ? get_local_ip() : local_ip_in;
            if (lip.rfind("127.", 0) != 0) {
                auto last_dot = lip.rfind('.');
                if (last_dot != std::string::npos) {
                    std::string cand = lip.substr(0, last_dot + 1) + std::to_string(octet);
                    if (is_valid_ipv4(cand)) return cand;
                }
            }
        }
    }
    return std::nullopt;
}

inline bool tcp_port_open(const std::string& ip, int port, int timeout_ms) {
    int sock = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (sock < 0) return false;

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (::inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1) {
        ::close(sock);
        return false;
    }

    int rc = ::connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    if (rc == 0) {
        ::close(sock);
        return true;
    }
    if (errno != EINPROGRESS) {
        ::close(sock);
        return false;
    }

    pollfd pfd{};
    pfd.fd = sock;
    pfd.events = POLLOUT;
    int prc = ::poll(&pfd, 1, timeout_ms);
    if (prc <= 0) {
        ::close(sock);
        return false;
    }
    int so_err = 0;
    socklen_t slen = sizeof(so_err);
    bool ok = (::getsockopt(sock, SOL_SOCKET, SO_ERROR, &so_err, &slen) == 0 && so_err == 0);
    ::close(sock);
    return ok;
}

inline size_t curl_write_str_cb(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t total = size * nmemb;
    auto* out = static_cast<std::string*>(userp);
    out->append(static_cast<const char*>(contents), total);
    return total;
}

inline std::optional<Peer> probe_peer(
    const std::string& ip,
    int port = DEFAULT_PORT,
    const json* my_info_ptr = nullptr,
    int tcp_timeout_ms = 650
) {
    if (ip.empty() || !tcp_port_open(ip, port, tcp_timeout_ms)) {
        return std::nullopt;
    }

    json info = my_info_ptr ? *my_info_ptr : local_device_info("", port);
    std::string body = info.dump();

    for (const char* proto : {"https", "http"}) {
        CURL* curl = curl_easy_init();
        if (!curl) continue;

        std::string url = std::string(proto) + "://" + ip + ":" + std::to_string(port) + "/api/localsend/v2/register";
        std::string resp_body;
        curl_slist* hdrs = nullptr;
        hdrs = curl_slist_append(hdrs, "Content-Type: application/json");

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_str_cb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp_body);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 1000L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 1600L);
        // LocalSend v2 LAN peers use self-signed TLS certificates on port 53317 by specification
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

        CURLcode res = curl_easy_perform(curl);
        long http_code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
        curl_slist_free_all(hdrs);
        curl_easy_cleanup(curl);

        if (res == CURLE_OK && http_code == 200 && !resp_body.empty()) {
            try {
                auto data = json::parse(resp_body);
                if (auto peer = peer_from_json(data, ip, port, proto)) {
                    save_cached_peer(*peer);
                    return peer;
                }
            } catch (...) {}
        }
    }
    return std::nullopt;
}

inline void send_multicast_announce(const std::string& local_ip_in = "", int port = DEFAULT_PORT) {
    std::string lip = local_ip_in.empty() ? get_local_ip() : local_ip_in;
    if (lip.rfind("127.", 0) == 0) return;

    int sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) return;

    in_addr iface{};
    if (::inet_pton(AF_INET, lip.c_str(), &iface) == 1) {
        ::setsockopt(sock, IPPROTO_IP, IP_MULTICAST_IF, &iface, sizeof(iface));
    }
    int ttl = 4;
    ::setsockopt(sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));

    json msg = local_device_info("", port);
    msg["announce"] = true;
    std::string payload = msg.dump();

    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(static_cast<uint16_t>(port));
    ::inet_pton(AF_INET, MULTICAST_GROUP, &dst.sin_addr);

    ::sendto(sock, payload.data(), payload.size(), 0, reinterpret_cast<sockaddr*>(&dst), sizeof(dst));
    ::close(sock);
}

class MulticastListener {
public:
    using PeerCallback = std::function<void(const Peer&)>;

    MulticastListener(PeerCallback on_peer, std::atomic<bool>& stop_flag, int port = DEFAULT_PORT)
        : on_peer_(std::move(on_peer)), stop_flag_(stop_flag), port_(port), my_info_(local_device_info("", port)) {}

    void start() {
        std::thread([this]() { this->run(); }).detach();
    }

private:
    PeerCallback on_peer_;
    std::atomic<bool>& stop_flag_;
    int port_;
    json my_info_;

    void sleep_interruptible(int total_ms) {
        int waited = 0;
        while (!stop_flag_.load(std::memory_order_relaxed) && waited < total_ms) {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            waited += 150;
        }
    }

    void run() {
        std::string my_fp = my_info_.value("fingerprint", "");
        while (!stop_flag_.load(std::memory_order_relaxed)) {
            std::string local_ip = get_local_ip();
            if (local_ip.rfind("127.", 0) == 0) {
                sleep_interruptible(2500);
                continue;
            }

            int sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (sock < 0) {
                sleep_interruptible(4000);
                continue;
            }

            int one = 1;
            ::setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
            ::setsockopt(sock, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
            in_addr iface{};
            ::inet_pton(AF_INET, local_ip.c_str(), &iface);
            ::setsockopt(sock, IPPROTO_IP, IP_MULTICAST_IF, &iface, sizeof(iface));
            int ttl = 4;
            ::setsockopt(sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));

            sockaddr_in bind_addr{};
            bind_addr.sin_family = AF_INET;
            bind_addr.sin_port = htons(static_cast<uint16_t>(port_));
            bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);

            if (::bind(sock, reinterpret_cast<sockaddr*>(&bind_addr), sizeof(bind_addr)) != 0) {
                ::close(sock);
                sleep_interruptible(4500);
                continue;
            }

            ip_mreq mreq{};
            ::inet_pton(AF_INET, MULTICAST_GROUP, &mreq.imr_multiaddr);
            mreq.imr_interface = iface;
            if (::setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) != 0) {
                ::close(sock);
                sleep_interruptible(4500);
                continue;
            }

            sockaddr_in mcast_dst{};
            mcast_dst.sin_family = AF_INET;
            mcast_dst.sin_port = htons(static_cast<uint16_t>(port_));
            ::inet_pton(AF_INET, MULTICAST_GROUP, &mcast_dst.sin_addr);

            // Initial multicast announce so open LocalSend peers respond immediately
            {
                json ann = my_info_;
                ann["announce"] = true;
                std::string s = ann.dump();
                ::sendto(sock, s.data(), s.size(), 0, reinterpret_cast<sockaddr*>(&mcast_dst), sizeof(mcast_dst));
            }

            char buf[4096];
            while (!stop_flag_.load(std::memory_order_relaxed)) {
                pollfd pfd{};
                pfd.fd = sock;
                pfd.events = POLLIN;
                int prc = ::poll(&pfd, 1, 600);
                if (prc == 0) continue;
                if (prc < 0) {
                    if (errno == EINTR) continue;
                    break;
                }

                sockaddr_in src{};
                socklen_t srclen = sizeof(src);
                ssize_t n = ::recvfrom(sock, buf, sizeof(buf) - 1, 0, reinterpret_cast<sockaddr*>(&src), &srclen);
                if (n <= 0) break;
                buf[n] = '\0';

                char ip_buf[INET_ADDRSTRLEN]{};
                if (!::inet_ntop(AF_INET, &src.sin_addr, ip_buf, sizeof(ip_buf))) continue;
                std::string ip(ip_buf);
                if (ip == local_ip) continue;

                try {
                    auto msg = json::parse(std::string_view(buf, static_cast<size_t>(n)));
                    if (!msg.is_object()) continue;
                    if (!my_fp.empty() && msg.value("fingerprint", "") == my_fp) continue;
                    auto peer = peer_from_json(msg, ip, port_, "https");
                    if (!peer) continue;

                    save_cached_peer(*peer);
                    if (on_peer_) on_peer_(*peer);

                    bool asked_ann = (msg.contains("announce") && msg["announce"].is_boolean() && msg["announce"].get<bool>())
                                  || (msg.contains("announcement") && msg["announcement"].is_boolean() && msg["announcement"].get<bool>());
                    if (asked_ann) {
                        json reply = my_info_;
                        reply["announce"] = false;
                        std::string rs = reply.dump();
                        ::sendto(sock, rs.data(), rs.size(), 0, reinterpret_cast<sockaddr*>(&mcast_dst), sizeof(mcast_dst));
                    }
                } catch (...) {}
            }
            ::close(sock);
        }
    }
};

inline std::vector<Peer> discover_devices(
    std::atomic<bool>& stop_flag,
    std::function<void(const Peer&)> on_found = nullptr,
    int port = DEFAULT_PORT
) {
    std::string local_ip = get_local_ip();
    json my_info = local_device_info("", port);
    send_multicast_announce(local_ip, port);

    struct Target {
        std::string ip;
        int timeout_ms;
    };
    std::vector<Target> targets;
    std::set<std::string> seen{local_ip};

    for (const auto& cp : load_cached_peers()) {
        if (seen.insert(cp.ip).second) {
            targets.push_back({cp.ip, 750});
        }
    }
    for (const auto& aip : get_arp_ips(local_ip)) {
        if (seen.insert(aip).second) {
            targets.push_back({aip, 750});
        }
    }

    if (local_ip.rfind("127.", 0) != 0) {
        auto last_dot = local_ip.rfind('.');
        if (last_dot != std::string::npos) {
            std::string prefix = local_ip.substr(0, last_dot + 1);
            for (int i = 1; i <= 254; ++i) {
                std::string cand = prefix + std::to_string(i);
                if (seen.insert(cand).second) {
                    targets.push_back({std::move(cand), 500});
                }
            }
        }
    }

    std::mutex peers_mtx;
    std::unordered_map<std::string, Peer> peers;
    std::atomic<size_t> next_idx{0};

    const size_t n_workers = std::min<size_t>(32, std::max<size_t>(1, targets.size()));
    std::vector<std::thread> workers;
    workers.reserve(n_workers);

    for (size_t w = 0; w < n_workers; ++w) {
        workers.emplace_back([&]() {
            while (!stop_flag.load(std::memory_order_relaxed)) {
                size_t idx = next_idx.fetch_add(1, std::memory_order_relaxed);
                if (idx >= targets.size()) break;
                const auto& tgt = targets[idx];
                auto res = probe_peer(tgt.ip, port, &my_info, tgt.timeout_ms);
                if (res) {
                    bool inserted = false;
                    {
                        std::lock_guard<std::mutex> lk(peers_mtx);
                        if (peers.find(res->ip) == peers.end()) {
                            peers.emplace(res->ip, *res);
                            inserted = true;
                        }
                    }
                    if (inserted && on_found) {
                        on_found(*res);
                    }
                }
            }
        });
    }
    for (auto& th : workers) {
        if (th.joinable()) th.join();
    }

    std::vector<Peer> sorted_peers;
    sorted_peers.reserve(peers.size());
    for (auto& [_, p] : peers) sorted_peers.push_back(std::move(p));
    std::sort(sorted_peers.begin(), sorted_peers.end(), [](const Peer& a, const Peer& b) {
        std::string al = a.alias, bl = b.alias;
        std::transform(al.begin(), al.end(), al.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::transform(bl.begin(), bl.end(), bl.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (al != bl) return al < bl;
        return a.ip < b.ip;
    });
    return sorted_peers;
}

inline std::string guess_mime_type(const fs::path& p) {
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    static const std::unordered_map<std::string, std::string> kMap = {
        {".txt", "text/plain"}, {".md", "text/markdown"}, {".json", "application/json"},
        {".pdf", "application/pdf"}, {".zip", "application/zip"}, {".tar", "application/x-tar"},
        {".gz", "application/gzip"}, {".png", "image/png"}, {".jpg", "image/jpeg"},
        {".jpeg", "image/jpeg"}, {".webp", "image/webp"}, {".gif", "image/gif"},
        {".svg", "image/svg+xml"}, {".mp4", "video/mp4"}, {".mkv", "video/x-matroska"},
        {".webm", "video/webm"}, {".mp3", "audio/mpeg"}, {".flac", "audio/flac"},
        {".wav", "audio/wav"}, {".ogg", "audio/ogg"}, {".apk", "application/vnd.android.package-archive"},
    };
    auto it = kMap.find(ext);
    return it != kMap.end() ? it->second : "application/octet-stream";
}

struct PrepareResult {
    long status = 0;
    json data = json::object();
    std::string error;
};

inline PrepareResult prepare_upload(const Peer& peer, const json& files_meta, const std::string& pin = "") {
    PrepareResult out;
    CURL* curl = curl_easy_init();
    if (!curl) {
        out.error = "curl_easy_init failed";
        return out;
    }

    json payload_j = {
        {"info", local_device_info()},
        {"files", files_meta},
    };
    std::string payload = payload_j.dump();
    std::string url = peer.protocol + "://" + peer.ip + ":" + std::to_string(peer.port) + "/api/localsend/v2/prepare-upload";
    if (!pin.empty()) {
        url += "?pin=" + url_encode(pin);
    }

    std::string resp_body;
    curl_slist* hdrs = nullptr;
    hdrs = curl_slist_append(hdrs, "Content-Type: application/json");

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(payload.size()));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_str_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp_body);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 45L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

    CURLcode res = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &out.status);
    curl_slist_free_all(hdrs);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK) {
        out.error = curl_easy_strerror(res);
        return out;
    }
    if (!resp_body.empty()) {
        try {
            out.data = json::parse(resp_body);
        } catch (...) {}
    }
    return out;
}

struct StreamUploadCtx {
    std::ifstream* ifs = nullptr;
    const char* mem_buf = nullptr;
    size_t mem_len = 0;
    size_t mem_off = 0;
    std::function<void(size_t)> on_chunk;
};

inline size_t curl_stream_read_cb(char* buffer, size_t size, size_t nitems, void* userdata) {
    size_t max_bytes = size * nitems;
    auto* ctx = static_cast<StreamUploadCtx*>(userdata);
    if (ctx->ifs) {
        ctx->ifs->read(buffer, static_cast<std::streamsize>(max_bytes));
        std::streamsize got = ctx->ifs->gcount();
        if (got > 0) {
            if (ctx->on_chunk) ctx->on_chunk(static_cast<size_t>(got));
            return static_cast<size_t>(got);
        }
        return 0;
    }
    if (ctx->mem_buf && ctx->mem_off < ctx->mem_len) {
        size_t n = std::min(max_bytes, ctx->mem_len - ctx->mem_off);
        std::memcpy(buffer, ctx->mem_buf + ctx->mem_off, n);
        ctx->mem_off += n;
        if (ctx->on_chunk) ctx->on_chunk(n);
        return n;
    }
    return 0;
}

inline std::pair<long, std::string> upload_stream(
    const Peer& peer,
    const std::string& session_id,
    const std::string& file_id,
    const std::string& token,
    StreamUploadCtx& stream_ctx,
    curl_off_t total_size
) {
    CURL* curl = curl_easy_init();
    if (!curl) return {0, "curl_easy_init failed"};

    std::string url = peer.protocol + "://" + peer.ip + ":" + std::to_string(peer.port)
                    + "/api/localsend/v2/upload?sessionId=" + url_encode(session_id)
                    + "&fileId=" + url_encode(file_id)
                    + "&token=" + url_encode(token);

    std::string resp_body;
    curl_slist* hdrs = nullptr;
    hdrs = curl_slist_append(hdrs, "Content-Type: application/octet-stream");
    hdrs = curl_slist_append(hdrs, "Expect:");

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, total_size);
    curl_easy_setopt(curl, CURLOPT_READFUNCTION, curl_stream_read_cb);
    curl_easy_setopt(curl, CURLOPT_READDATA, &stream_ctx);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_str_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp_body);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 300L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

    CURLcode res = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(hdrs);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK) {
        return {0, curl_easy_strerror(res)};
    }
    return {status, ""};
}

inline std::pair<bool, std::string> send_text(const Peer& peer, const std::string& text, const std::string& lang = "es") {
    std::string fid = "txt-" + random_hex(8);
    json files_meta = {
        {fid, {
            {"id", fid},
            {"fileName", "message.txt"},
            {"size", text.size()},
            {"fileType", "text/plain"},
            {"preview", text},
        }}
    };

    auto prep = prepare_upload(peer, files_meta);
    if (!prep.error.empty()) {
        return {false, (lang == "es" ? "Error de conexión: " : "Connection error: ") + prep.error};
    }
    if (prep.status == 204) {
        return {true, (lang == "es" ? "✓ Texto enviado a " : "✓ Text sent to ") + peer.alias};
    }
    if (prep.status == 403) return {false, lang == "es" ? "Rechazado por el dispositivo" : "Rejected by device"};
    if (prep.status == 401) return {false, lang == "es" ? "El dispositivo requiere PIN" : "Device requires PIN"};
    if (prep.status == 409) return {false, lang == "es" ? "Dispositivo ocupado" : "Device is busy"};
    if (prep.status != 200) return {false, "HTTP " + std::to_string(prep.status)};

    std::string session_id = prep.data.value("sessionId", "");
    std::string tok;
    if (prep.data.contains("files") && prep.data["files"].is_object()) {
        tok = prep.data["files"].value(fid, "");
    }
    if (tok.empty()) {
        return {true, (lang == "es" ? "✓ Texto enviado a " : "✓ Text sent to ") + peer.alias};
    }

    StreamUploadCtx sctx;
    sctx.mem_buf = text.data();
    sctx.mem_len = text.size();
    auto [up_st, up_err] = upload_stream(peer, session_id, fid, tok, sctx, static_cast<curl_off_t>(text.size()));
    if (!up_err.empty()) return {false, up_err};
    if (up_st == 200) {
        return {true, (lang == "es" ? "✓ Texto enviado a " : "✓ Text sent to ") + peer.alias};
    }
    return {false, "Upload HTTP " + std::to_string(up_st)};
}

inline std::pair<bool, std::string> send_files(
    const Peer& peer,
    const std::vector<std::string>& file_paths,
    std::function<void(double, const std::string&)> on_progress = nullptr,
    const std::string& lang = "es"
) {
    std::vector<fs::path> valid_paths;
    std::error_code ec;
    for (const auto& p_str : file_paths) {
        fs::path p(p_str);
        if (fs::is_regular_file(p, ec)) {
            valid_paths.push_back(p);
        } else if (fs::is_directory(p, ec)) {
            std::vector<fs::path> sub_files;
            for (auto it = fs::recursive_directory_iterator(p, ec); !ec && it != fs::recursive_directory_iterator(); ++it) {
                if (it->is_regular_file(ec)) sub_files.push_back(it->path());
            }
            std::sort(sub_files.begin(), sub_files.end());
            valid_paths.insert(valid_paths.end(), sub_files.begin(), sub_files.end());
        }
    }

    if (valid_paths.empty()) {
        return {false, lang == "es" ? "No hay archivos válidos para enviar" : "No valid files to send"};
    }

    json files_meta = json::object();
    std::unordered_map<std::string, fs::path> id_to_path;
    std::vector<std::string> ordered_ids;
    uint64_t total_bytes = 0;

    for (size_t idx = 0; idx < valid_paths.size(); ++idx) {
        const auto& path = valid_paths[idx];
        std::string fid = "f" + std::to_string(idx) + "-" + random_hex(6);
        uint64_t sz = fs::file_size(path, ec);
        if (ec) sz = 0;
        total_bytes += sz;
        json meta = {
            {"id", fid},
            {"fileName", path.filename().string()},
            {"size", sz},
            {"fileType", guess_mime_type(path)},
        };
        std::string digest = sha256_file_hex(path);
        if (!digest.empty()) meta["sha256"] = digest;
        files_meta[fid] = std::move(meta);
        id_to_path[fid] = path;
        ordered_ids.push_back(fid);
    }

    if (on_progress) {
        on_progress(0.0, lang == "es" ? "Esperando aceptación..." : "Waiting for acceptance...");
    }

    auto prep = prepare_upload(peer, files_meta);
    if (!prep.error.empty()) {
        return {false, (lang == "es" ? "Error de conexión: " : "Connection error: ") + prep.error};
    }
    if (prep.status == 204) {
        return {true, (lang == "es" ? "✓ Enviado a " : "✓ Sent to ") + peer.alias};
    }
    if (prep.status == 403) return {false, lang == "es" ? "Rechazado por el dispositivo" : "Rejected by device"};
    if (prep.status == 401) return {false, lang == "es" ? "El dispositivo requiere PIN" : "Device requires PIN"};
    if (prep.status == 409) return {false, lang == "es" ? "Dispositivo ocupado" : "Device is busy"};
    if (prep.status != 200) return {false, "HTTP " + std::to_string(prep.status)};

    std::string session_id = prep.data.value("sessionId", "");
    if (!prep.data.contains("files") || !prep.data["files"].is_object()) {
        return {true, (lang == "es" ? "✓ Enviado a " : "✓ Sent to ") + peer.alias};
    }
    const auto& tokens = prep.data["files"];
    uint64_t sent_bytes = 0;
    size_t sent_count = 0;

    for (const auto& fid : ordered_ids) {
        if (!tokens.contains(fid) || !tokens[fid].is_string()) continue;
        std::string tok = tokens[fid].get<std::string>();
        if (tok.empty()) continue;

        const auto& path = id_to_path[fid];
        uint64_t fsize = fs::file_size(path, ec);
        if (ec) fsize = 0;
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) {
            return {false, "Error abriendo " + path.filename().string()};
        }
        std::string fname = path.filename().string();
        StreamUploadCtx sctx;
        sctx.ifs = &ifs;
        sctx.on_chunk = [&](size_t n) {
            sent_bytes += n;
            if (on_progress && total_bytes > 0) {
                double frac = std::min(1.0, static_cast<double>(sent_bytes) / static_cast<double>(total_bytes));
                on_progress(frac, fname);
            }
        };

        auto [up_st, up_err] = upload_stream(peer, session_id, fid, tok, sctx, static_cast<curl_off_t>(fsize));
        if (!up_err.empty()) {
            return {false, "Error subiendo " + fname + ": " + up_err};
        }
        if (up_st != 200) {
            return {false, "Error subiendo " + fname + " (HTTP " + std::to_string(up_st) + ")"};
        }
        ++sent_count;
    }

    if (on_progress) on_progress(1.0, "");
    if (lang == "es") {
        return {true, "✓ " + std::to_string(sent_count) + " archivo(s) enviado(s) a " + peer.alias};
    }
    return {true, "✓ Sent " + std::to_string(sent_count) + " file(s) to " + peer.alias};
}

} // namespace localsend
