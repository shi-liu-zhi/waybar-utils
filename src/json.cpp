#include "json.hpp"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace wu {

const Json* Json::get(const std::string& key) const {
    if (type != Type::Object) {
        return nullptr;
    }
    auto it = object.find(key);
    return it == object.end() ? nullptr : &it->second;
}

std::string Json::as_string(const std::string& fallback) const {
    return type == Type::String ? string : fallback;
}

double Json::as_number(double fallback) const {
    if (type == Type::Number) {
        return number;
    }
    if (type == Type::String) {
        char* end = nullptr;
        double value = std::strtod(string.c_str(), &end);
        if (end != string.c_str()) {
            return value;
        }
    }
    return fallback;
}

bool Json::as_bool(bool fallback) const {
    if (type == Type::Bool) {
        return boolean;
    }
    if (type == Type::Number) {
        return number != 0.0;
    }
    return fallback;
}

namespace {

class Parser {
public:
    explicit Parser(const std::string& text) : text_(text) {}

    std::optional<Json> parse() {
        skip_ws();
        auto value = parse_value();
        if (!value) {
            return std::nullopt;
        }
        skip_ws();
        if (pos_ != text_.size()) {
            return std::nullopt;
        }
        return value;
    }

private:
    const std::string& text_;
    size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < text_.size() &&
               std::isspace(static_cast<unsigned char>(text_[pos_]))) {
            ++pos_;
        }
    }

    bool consume(char expected) {
        skip_ws();
        if (pos_ < text_.size() && text_[pos_] == expected) {
            ++pos_;
            return true;
        }
        return false;
    }

    std::optional<Json> parse_value() {
        skip_ws();
        if (pos_ >= text_.size()) {
            return std::nullopt;
        }
        char c = text_[pos_];
        if (c == '{') {
            return parse_object();
        }
        if (c == '[') {
            return parse_array();
        }
        if (c == '"') {
            return parse_string_value();
        }
        if (c == 't' && text_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            Json value;
            value.type = Json::Type::Bool;
            value.boolean = true;
            return value;
        }
        if (c == 'f' && text_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            Json value;
            value.type = Json::Type::Bool;
            value.boolean = false;
            return value;
        }
        if (c == 'n' && text_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            return Json{};
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return parse_number();
        }
        return std::nullopt;
    }

    std::optional<Json> parse_object() {
        Json value;
        value.type = Json::Type::Object;
        if (!consume('{')) {
            return std::nullopt;
        }
        skip_ws();
        if (pos_ < text_.size() && text_[pos_] == '}') {
            ++pos_;
            return value;
        }
        while (true) {
            skip_ws();
            auto key = parse_string();
            if (!key || !consume(':')) {
                return std::nullopt;
            }
            auto item = parse_value();
            if (!item) {
                return std::nullopt;
            }
            value.object[*key] = std::move(*item);
            skip_ws();
            if (consume(',')) {
                continue;
            }
            if (consume('}')) {
                return value;
            }
            return std::nullopt;
        }
    }

    std::optional<Json> parse_array() {
        Json value;
        value.type = Json::Type::Array;
        if (!consume('[')) {
            return std::nullopt;
        }
        skip_ws();
        if (pos_ < text_.size() && text_[pos_] == ']') {
            ++pos_;
            return value;
        }
        while (true) {
            auto item = parse_value();
            if (!item) {
                return std::nullopt;
            }
            value.array.push_back(std::move(*item));
            skip_ws();
            if (consume(',')) {
                continue;
            }
            if (consume(']')) {
                return value;
            }
            return std::nullopt;
        }
    }

    std::optional<Json> parse_string_value() {
        auto text = parse_string();
        if (!text) {
            return std::nullopt;
        }
        Json value;
        value.type = Json::Type::String;
        value.string = std::move(*text);
        return value;
    }

    static void append_utf8(std::string& out, unsigned int cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    static int hex_value(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    std::optional<std::string> parse_string() {
        skip_ws();
        if (pos_ >= text_.size() || text_[pos_] != '"') {
            return std::nullopt;
        }
        ++pos_;
        std::string out;
        while (pos_ < text_.size()) {
            char c = text_[pos_++];
            if (c == '"') {
                return out;
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos_ >= text_.size()) {
                return std::nullopt;
            }
            char esc = text_[pos_++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (pos_ + 4 > text_.size()) {
                        return std::nullopt;
                    }
                    unsigned int cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        int hv = hex_value(text_[pos_ + i]);
                        if (hv < 0) {
                            return std::nullopt;
                        }
                        cp = (cp << 4) | static_cast<unsigned int>(hv);
                    }
                    pos_ += 4;
                    // Combine UTF-16 surrogate pairs.
                    if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 6 <= text_.size() &&
                        text_[pos_] == '\\' && text_[pos_ + 1] == 'u') {
                        unsigned int low = 0;
                        bool ok = true;
                        for (int i = 0; i < 4; ++i) {
                            int hv = hex_value(text_[pos_ + 2 + i]);
                            if (hv < 0) {
                                ok = false;
                                break;
                            }
                            low = (low << 4) | static_cast<unsigned int>(hv);
                        }
                        if (ok && low >= 0xDC00 && low <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                            pos_ += 6;
                        }
                    }
                    append_utf8(out, cp);
                    break;
                }
                default:
                    return std::nullopt;
            }
        }
        return std::nullopt;
    }

    std::optional<Json> parse_number() {
        const char* start = text_.c_str() + pos_;
        char* end = nullptr;
        double value = std::strtod(start, &end);
        if (end == start) {
            return std::nullopt;
        }
        pos_ = static_cast<size_t>(end - text_.c_str());
        Json out;
        out.type = Json::Type::Number;
        out.number = value;
        return out;
    }
};

void dump_into(const Json& value, std::string& out, int indent, int depth) {
    auto newline_indent = [&](int level) {
        out.push_back('\n');
        out.append(static_cast<size_t>(level * indent), ' ');
    };
    switch (value.type) {
        case Json::Type::Null:
            out += "null";
            break;
        case Json::Type::Bool:
            out += value.boolean ? "true" : "false";
            break;
        case Json::Type::Number: {
            std::ostringstream oss;
            oss << value.number;
            out += oss.str();
            break;
        }
        case Json::Type::String:
            out.push_back('"');
            out += json_escape(value.string);
            out.push_back('"');
            break;
        case Json::Type::Array:
            if (value.array.empty()) {
                out += "[]";
                break;
            }
            out.push_back('[');
            for (size_t i = 0; i < value.array.size(); ++i) {
                if (indent > 0) newline_indent(depth + 1);
                dump_into(value.array[i], out, indent, depth + 1);
                if (i + 1 < value.array.size()) out.push_back(',');
            }
            if (indent > 0) newline_indent(depth);
            out.push_back(']');
            break;
        case Json::Type::Object:
            if (value.object.empty()) {
                out += "{}";
                break;
            }
            out.push_back('{');
            {
                bool first = true;
                for (const auto& [key, item] : value.object) {
                    if (!first) out.push_back(',');
                    first = false;
                    if (indent > 0) newline_indent(depth + 1);
                    out.push_back('"');
                    out += json_escape(key);
                    out += indent > 0 ? "\": " : "\":";
                    dump_into(item, out, indent, depth + 1);
                }
            }
            if (indent > 0) newline_indent(depth);
            out.push_back('}');
            break;
    }
}

}  // namespace

std::optional<Json> parse_json(const std::string& text) {
    Parser parser(text);
    return parser.parse();
}

std::string json_escape(const std::string& value) {
    std::string out;
    out.reserve(value.size() + 8);
    for (unsigned char c : value) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    static const char* hex = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(hex[(c >> 4) & 0xF]);
                    out.push_back(hex[c & 0xF]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

std::string json_dump(const Json& value, int indent) {
    std::string out;
    dump_into(value, out, indent, 0);
    return out;
}

}  // namespace wu
