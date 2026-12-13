#pragma once
// ==============================================================================
// common.hpp - Shared zero-overhead POSIX / C++20 utilities for Hyprland tools
// ==============================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace hypr {

namespace fs = std::filesystem;

inline std::string home_dir() {
    if (const char* h = std::getenv("HOME"); h && *h) return h;
    return "/home/batman";
}

inline fs::path xdg_config_home() {
    if (const char* c = std::getenv("XDG_CONFIG_HOME"); c && *c) return fs::path(c);
    return fs::path(home_dir()) / ".config";
}

inline fs::path xdg_cache_home() {
    if (const char* c = std::getenv("XDG_CACHE_HOME"); c && *c) return fs::path(c);
    return fs::path(home_dir()) / ".cache";
}

inline fs::path self_dir() {
    char buf[4096];
    ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        return fs::path(buf).parent_path();
    }
    return xdg_config_home() / "hypr" / "scripts";
}

inline std::string trim(std::string_view sv) {
    size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b]))) ++b;
    size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
    return std::string(sv.substr(b, e - b));
}

inline std::vector<std::string> split_lines(const std::string& s) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t nl = s.find('\n', pos);
        if (nl == std::string::npos) {
            if (pos < s.size()) {
                std::string line = s.substr(pos);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                out.push_back(std::move(line));
            }
            break;
        }
        std::string line = s.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(std::move(line));
        pos = nl + 1;
    }
    return out;
}

inline std::string read_file_fast(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

inline bool write_file_atomic(const fs::path& p, std::string_view content) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += ".tmp." + std::to_string(::getpid());
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!ofs.good()) {
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, p, ec);
    if (ec) {
        std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        fs::remove(tmp, ec);
        return ofs.good();
    }
    return true;
}

inline bool write_file_direct(const fs::path& p, std::string_view content) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    return ofs.good();
}

inline std::string which_bin(std::string_view name) {
    if (name.find('/') != std::string_view::npos) {
        return ::access(std::string(name).c_str(), X_OK) == 0 ? std::string(name) : "";
    }
    const char* path_env = std::getenv("PATH");
    if (!path_env) return {};
    std::string p_str(path_env);
    size_t start = 0;
    while (start <= p_str.size()) {
        size_t colon = p_str.find(':', start);
        std::string dir = (colon == std::string::npos) ? p_str.substr(start) : p_str.substr(start, colon - start);
        if (!dir.empty()) {
            fs::path cand = fs::path(dir) / name;
            if (::access(cand.c_str(), X_OK) == 0) return cand.string();
        }
        if (colon == std::string::npos) break;
        start = colon + 1;
    }
    return {};
}

inline bool has_bin(std::string_view name) {
    return !which_bin(name).empty();
}

struct CmdResult {
    int code = -1;
    std::string out;
};

// Direct fork/execvp capture with optional stdin data (zero shell injection, fast!)
inline CmdResult run_cmd(const std::vector<std::string>& args, std::string_view input = {}, bool capture_out = true) {
    CmdResult res;
    if (args.empty()) return res;

    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    if (!input.empty() && ::pipe(in_pipe) != 0) return res;
    if (capture_out && ::pipe(out_pipe) != 0) {
        if (in_pipe[0] != -1) { ::close(in_pipe[0]); ::close(in_pipe[1]); }
        return res;
    }

    pid_t pid = ::fork();
    if (pid < 0) {
        if (in_pipe[0] != -1) { ::close(in_pipe[0]); ::close(in_pipe[1]); }
        if (out_pipe[0] != -1) { ::close(out_pipe[0]); ::close(out_pipe[1]); }
        return res;
    }
    if (pid == 0) {
        int devnull = ::open("/dev/null", O_RDWR);
        if (!input.empty()) {
            ::dup2(in_pipe[0], STDIN_FILENO);
            ::close(in_pipe[0]);
            ::close(in_pipe[1]);
        } else if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
        }
        if (capture_out) {
            ::dup2(out_pipe[1], STDOUT_FILENO);
            ::close(out_pipe[0]);
            ::close(out_pipe[1]);
        } else if (devnull >= 0) {
            ::dup2(devnull, STDOUT_FILENO);
        }
        if (devnull >= 0) {
            ::dup2(devnull, STDERR_FILENO);
            ::close(devnull);
        }
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& s : args) argv.push_back(const_cast<char*>(s.c_str()));
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        _exit(127);
    }

    if (!input.empty()) {
        ::close(in_pipe[0]);
        const char* ptr = input.data();
        size_t rem = input.size();
        while (rem > 0) {
            ssize_t w = ::write(in_pipe[1], ptr, rem);
            if (w <= 0) break;
            ptr += w;
            rem -= static_cast<size_t>(w);
        }
        ::close(in_pipe[1]);
    }
    if (capture_out) {
        ::close(out_pipe[1]);
        char buf[4096];
        ssize_t n;
        while ((n = ::read(out_pipe[0], buf, sizeof(buf))) > 0) {
            res.out.append(buf, static_cast<size_t>(n));
        }
        ::close(out_pipe[0]);
    }
    int status = 0;
    if (::waitpid(pid, &status, 0) > 0) {
        res.code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
    return res;
}

// Spawn double-forked detached daemon/command (never leaves zombies!)
inline void spawn_detached(const std::vector<std::string>& args) {
    if (args.empty()) return;
    pid_t pid = ::fork();
    if (pid < 0) return;
    if (pid == 0) {
        ::setsid();
        pid_t pid2 = ::fork();
        if (pid2 < 0) _exit(1);
        if (pid2 > 0) _exit(0);
        int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
            ::dup2(devnull, STDOUT_FILENO);
            ::dup2(devnull, STDERR_FILENO);
            if (devnull > 2) ::close(devnull);
        }
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& s : args) argv.push_back(const_cast<char*>(s.c_str()));
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        _exit(127);
    }
    int st = 0;
    ::waitpid(pid, &st, 0);
}

inline void spawn_shell_detached(const std::string& sh_cmd) {
    spawn_detached({"/bin/sh", "-c", sh_cmd});
}

inline std::string fuzzel_pick(const std::string& prompt, const std::vector<std::string>& options, int width = 58, int lines = -1) {
    if (!has_bin("fuzzel") || options.empty()) return {};
    int n_lines = (lines < 0) ? std::min<int>(static_cast<int>(options.size()), 14) : lines;
    std::string joined;
    for (size_t i = 0; i < options.size(); ++i) {
        if (i > 0) joined.push_back('\n');
        joined += options[i];
    }
    auto res = run_cmd({
        "fuzzel", "--dmenu",
        "--prompt=" + prompt,
        "--width=" + std::to_string(width),
        "--lines=" + std::to_string(n_lines),
    }, joined, true);
    return trim(res.out);
}

inline std::string fuzzel_input(const std::string& prompt, int width = 44) {
    if (!has_bin("fuzzel")) return {};
    auto res = run_cmd({
        "fuzzel", "--dmenu",
        "--prompt=" + prompt,
        "--width=" + std::to_string(width),
        "--lines=0",
    }, "", true);
    return trim(res.out);
}

} // namespace hypr
