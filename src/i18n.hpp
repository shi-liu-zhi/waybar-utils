// Translation helpers. English strings are the source keys; non-English
// translations live in a lookup table in i18n.cpp.
#pragma once

#include <sstream>
#include <string>

namespace wu {

// Language names accepted: "en" (default), "zh", "zh_CN", "zh-CN", ...
void set_language(const std::string& lang);
std::string current_language();
std::string tr(const std::string& english);

template <typename T>
std::string to_text(const T& value) {
    std::ostringstream oss;
    oss << value;
    return oss.str();
}

inline std::string to_text(const std::string& value) { return value; }
inline std::string to_text(const char* value) { return value ? std::string(value) : std::string(); }
inline std::string to_text(bool value) { return value ? "true" : "false"; }

// Replaces sequential "{}" placeholders in a (possibly translated) format string.
template <typename... Args>
std::string fmt(const std::string& pattern, const Args&... args) {
    std::string out = pattern;
    size_t search_from = 0;
    auto replace_one = [&](const std::string& value) {
        size_t pos = out.find("{}", search_from);
        if (pos == std::string::npos) {
            return;
        }
        out.replace(pos, 2, value);
        search_from = pos + value.size();
    };
    (replace_one(to_text(args)), ...);
    return out;
}

}  // namespace wu
