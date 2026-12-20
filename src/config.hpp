#pragma once
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

// Minimal "key = value" settings file; '#' starts a comment.
// Returns the value of `key`, or an empty string if the file or key is missing.
inline std::string config_value(const std::string& path, const std::string& key) {
    const auto trim = [](const std::string& s) -> std::string {
        const auto start = s.find_first_not_of(" \t\r\n");
        if (start == std::string::npos) return "";
        return s.substr(start, s.find_last_not_of(" \t\r\n") - start + 1);
    };

    std::ifstream f(path);
    std::string line, value;
    while (std::getline(f, line)) {
        const auto hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        if (trim(line.substr(0, eq)) == key) value = trim(line.substr(eq + 1));
    }
    return value;
}

// True for "a.b.c.d" or "a.b.c.d:port". Rejects this computer's own DNS port
// (127.x.x.x:53), because lookups would be sent back to url-block forever.
inline bool valid_upstream(const std::string& addr) {
    size_t pos = 0;
    const auto number = [&](int max) -> int {
        const size_t start = pos;
        int n = 0;
        while (pos < addr.size() && addr[pos] >= '0' && addr[pos] <= '9' && n <= max)
            n = n * 10 + (addr[pos++] - '0');
        return (pos == start || n > max) ? -1 : n;
    };

    int first = 0;
    for (int i = 0; i < 4; i++) {
        if (i > 0 && (pos >= addr.size() || addr[pos++] != '.')) return false;
        const int octet = number(255);
        if (octet < 0) return false;
        if (i == 0) first = octet;
    }
    int port = 53;
    if (pos < addr.size()) {
        if (addr[pos++] != ':') return false;
        port = number(65535);
        if (port < 1) return false;
    }
    return pos == addr.size() && first != 0 && !(first == 127 && port == 53);
}

// Reports when a file was modified since the last check.
class FileWatcher {
public:
    explicit FileWatcher(std::string path) : path_(std::move(path)) { changed(); }

    bool changed() {
        std::error_code ec;
        const auto mtime = std::filesystem::last_write_time(path_, ec);
        if (ec || mtime == mtime_) return false;
        mtime_ = mtime;
        return true;
    }

private:
    std::string path_;
    std::filesystem::file_time_type mtime_{};
};
