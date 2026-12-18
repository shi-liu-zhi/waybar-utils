// Shared helpers for waybar-utils.
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "json.hpp"

namespace wu {

inline constexpr const char* APP_NAME = "waybar-utils";

struct RunResult {
    int code = 127;
    std::string out;
    std::string err;
};

std::filesystem::path home_dir();
std::filesystem::path config_dir();
// Canonical write path: ~/.config/waybar-utils/config
std::filesystem::path config_write_file();
// Read path: prefers the canonical file, falls back to legacy config.json.
std::filesystem::path config_read_file();

Json load_config();
void save_config(const Json& config);
// Reads "language" from config and applies it to i18n.
void apply_config_language();

RunResult run(const std::vector<std::string>& cmd,
              double timeout_seconds = 5.0,
              const std::string& stdin_data = "");
std::string run_text(const std::vector<std::string>& cmd, double timeout_seconds = 5.0);

bool debug_enabled();
void debug_log(const char* fmt, ...);
void secure_wipe(std::string& value);

std::optional<std::string> which(const std::string& name);
std::vector<std::string> split_terse(const std::string& line);
std::string human_bytes(double value);

std::string trim(const std::string& text);
std::string ltrim(const std::string& text);
std::string rtrim(const std::string& text);
std::string to_lower(std::string text);
bool starts_with(const std::string& text, const std::string& prefix);

std::optional<std::string> read_text_file(const std::filesystem::path& path);

}  // namespace wu
