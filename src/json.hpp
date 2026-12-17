// Minimal JSON value used for waybar-utils config and Obsidian metadata.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace wu {

struct Json {
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<Json> array;
    std::map<std::string, Json> object;

    const Json* get(const std::string& key) const;
    std::string as_string(const std::string& fallback = "") const;
    double as_number(double fallback = 0.0) const;
    bool as_bool(bool fallback = false) const;
};

std::optional<Json> parse_json(const std::string& text);
std::string json_escape(const std::string& value);
std::string json_dump(const Json& value, int indent = 2);

}  // namespace wu
