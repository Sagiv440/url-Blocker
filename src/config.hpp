#pragma once
#include <fstream>
#include <string>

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
