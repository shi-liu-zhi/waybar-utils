#include "util.hpp"

#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <poll.h>
#include <signal.h>
#include <sstream>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "i18n.hpp"

namespace wu {

std::filesystem::path home_dir() {
    const char* home = std::getenv("HOME");
    if (home && *home) {
        return std::filesystem::path(home);
    }
    return std::filesystem::path("/");
}

std::filesystem::path config_dir() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    std::filesystem::path base;
    if (xdg && *xdg) {
        base = xdg;
    } else {
        base = home_dir() / ".config";
    }
    return base / APP_NAME;
}

std::filesystem::path config_write_file() {
    return config_dir() / "config";
}

std::filesystem::path config_read_file() {
    std::error_code ec;
    auto primary = config_write_file();
    if (std::filesystem::exists(primary, ec)) {
        return primary;
    }
    auto legacy = config_dir() / "config.json";
    if (std::filesystem::exists(legacy, ec)) {
        return legacy;
    }
    return primary;
}

Json load_config() {
    auto text = read_text_file(config_read_file());
    if (!text) {
        return Json{};
    }
    auto parsed = parse_json(*text);
    if (!parsed || parsed->type != Json::Type::Object) {
        return Json{};
    }
    return *parsed;
}

void save_config(const Json& config) {
    std::error_code ec;
    auto path = config_write_file();
    std::filesystem::create_directories(path.parent_path(), ec);
    auto tmp = path;
    tmp += ".tmp";
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) {
        return;
    }
    out << json_dump(config, 2) << "\n";
    out.close();
    if (!out) {
        std::filesystem::remove(tmp, ec);
        return;
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
    }
}

void apply_config_language() {
    Json config = load_config();
    std::string language = "en";
    if (const Json* value = config.get("language")) {
        language = value->as_string("en");
    }
    if (language.empty()) {
        language = "en";
    }
    set_language(language);
}

std::optional<std::string> which(const std::string& name) {
    if (name.empty()) {
        return std::nullopt;
    }
    auto is_executable = [](const std::filesystem::path& p) {
        struct stat st {};
        if (stat(p.c_str(), &st) != 0) {
            return false;
        }
        return S_ISREG(st.st_mode) && access(p.c_str(), X_OK) == 0;
    };
    if (name.find('/') != std::string::npos) {
        std::filesystem::path path(name);
        if (is_executable(path)) {
            return path.string();
        }
        return std::nullopt;
    }
    const char* path_env = std::getenv("PATH");
    if (!path_env) {
        return std::nullopt;
    }
    std::stringstream ss(path_env);
    std::string dir;
    while (std::getline(ss, dir, ':')) {
        if (dir.empty()) {
            continue;
        }
        std::filesystem::path candidate = std::filesystem::path(dir) / name;
        if (is_executable(candidate)) {
            return candidate.string();
        }
    }
    return std::nullopt;
}

bool debug_enabled() {
    static int flag = -1;
    if (flag < 0) {
        const char* env = std::getenv("WAYBAR_UTILS_DEBUG");
        flag = (env && *env && std::strcmp(env, "0") != 0) ? 1 : 0;
    }
    return flag == 1;
}

void debug_log(const char* fmt, ...) {
    if (!debug_enabled()) {
        return;
    }
    std::fprintf(stderr, "[wu-debug] ");
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fputc('\n', stderr);
}

void secure_wipe(std::string& value) {
    if (value.empty()) {
        return;
    }
    volatile char* data = value.data();
    for (size_t i = 0; i < value.size(); ++i) {
        data[i] = 0;
    }
    value.clear();
}

RunResult run(const std::vector<std::string>& cmd,
              double timeout_seconds,
              const std::string& stdin_data) {
    RunResult result;
    if (cmd.empty()) {
        result.err = "empty command";
        return result;
    }

    std::vector<char*> argv;
    argv.reserve(cmd.size() + 1);
    for (const auto& arg : cmd) {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);

    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    int in_pipe[2] = {-1, -1};
    bool use_stdin = !stdin_data.empty();
    if (pipe(out_pipe) != 0 || pipe(err_pipe) != 0 ||
        (use_stdin && pipe(in_pipe) != 0)) {
        result.err = std::strerror(errno);
        if (out_pipe[0] >= 0) { close(out_pipe[0]); close(out_pipe[1]); }
        if (err_pipe[0] >= 0) { close(err_pipe[0]); close(err_pipe[1]); }
        if (in_pipe[0] >= 0) { close(in_pipe[0]); close(in_pipe[1]); }
        return result;
    }

    pid_t pid = fork();
    if (pid < 0) {
        result.err = std::strerror(errno);
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);
        if (use_stdin) { close(in_pipe[0]); close(in_pipe[1]); }
        return result;
    }
    if (pid == 0) {
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        if (use_stdin) {
            dup2(in_pipe[0], STDIN_FILENO);
        }
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);
        if (use_stdin) { close(in_pipe[0]); close(in_pipe[1]); }
        execvp(argv[0], argv.data());
        const char* msg = "failed to execute command\n";
        ssize_t ignored = write(STDERR_FILENO, msg, std::strlen(msg));
        (void)ignored;
        _exit(127);
    }

    close(out_pipe[1]);
    close(err_pipe[1]);
    if (use_stdin) {
        close(in_pipe[0]);
        size_t written = 0;
        while (written < stdin_data.size()) {
            ssize_t n = write(in_pipe[1], stdin_data.data() + written,
                              stdin_data.size() - written);
            if (n < 0) {
                if (errno == EINTR) continue;
                break;
            }
            written += static_cast<size_t>(n);
        }
        close(in_pipe[1]);
    }
    fcntl(out_pipe[0], F_SETFL, fcntl(out_pipe[0], F_GETFL) | O_NONBLOCK);
    fcntl(err_pipe[0], F_SETFL, fcntl(err_pipe[0], F_GETFL) | O_NONBLOCK);

    using clock = std::chrono::steady_clock;
    auto deadline = clock::now() + std::chrono::milliseconds(
                                        static_cast<long long>(timeout_seconds * 1000.0));
    bool out_open = true;
    bool err_open = true;
    bool timed_out = false;
    char buffer[4096];

    auto drain = [&](int fd, bool& open, std::string& target) {
        while (open) {
            ssize_t n = read(fd, buffer, sizeof(buffer));
            if (n > 0) {
                target.append(buffer, static_cast<size_t>(n));
            } else if (n == 0) {
                open = false;
            } else {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }
                open = false;
            }
        }
    };

    while (out_open || err_open) {
        auto now = clock::now();
        if (now >= deadline) {
            timed_out = true;
            break;
        }
        int timeout_ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        if (timeout_ms < 0) timeout_ms = 0;

        struct pollfd fds[2];
        nfds_t count = 0;
        int out_idx = -1;
        int err_idx = -1;
        if (out_open) {
            out_idx = static_cast<int>(count);
            fds[count].fd = out_pipe[0];
            fds[count].events = POLLIN;
            fds[count].revents = 0;
            ++count;
        }
        if (err_open) {
            err_idx = static_cast<int>(count);
            fds[count].fd = err_pipe[0];
            fds[count].events = POLLIN;
            fds[count].revents = 0;
            ++count;
        }
        int rc = poll(fds, count, timeout_ms);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (rc == 0) {
            timed_out = true;
            break;
        }
        if (out_idx >= 0 && (fds[out_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
            drain(out_pipe[0], out_open, result.out);
        }
        if (err_idx >= 0 && (fds[err_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
            drain(err_pipe[0], err_open, result.err);
        }
    }

    if (timed_out) {
        kill(pid, SIGKILL);
    }
    close(out_pipe[0]);
    close(err_pipe[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (timed_out) {
        result.code = 124;
        if (result.err.empty()) {
            result.err = "timed out";
        }
    } else if (WIFEXITED(status)) {
        result.code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result.code = 128 + WTERMSIG(status);
    }
    return result;
}

std::string run_text(const std::vector<std::string>& cmd, double timeout_seconds) {
    auto result = run(cmd, timeout_seconds);
    if (result.code != 0) {
        return "";
    }
    return trim(result.out);
}

std::vector<std::string> split_terse(const std::string& line) {
    std::vector<std::string> parts;
    std::string buf;
    bool escaped = false;
    for (char c : line) {
        if (escaped) {
            buf.push_back(c);
            escaped = false;
        } else if (c == '\\') {
            escaped = true;
        } else if (c == ':') {
            parts.push_back(buf);
            buf.clear();
        } else {
            buf.push_back(c);
        }
    }
    parts.push_back(buf);
    return parts;
}

std::string human_bytes(double value) {
    static const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    int idx = 0;
    while (value >= 1024.0 && idx < 4) {
        value /= 1024.0;
        ++idx;
    }
    std::ostringstream oss;
    if (idx == 0) {
        oss << static_cast<long long>(value) << " " << units[idx];
    } else {
        oss.setf(std::ios::fixed);
        oss.precision(1);
        oss << value << " " << units[idx];
    }
    return oss.str();
}

std::string ltrim(const std::string& text) {
    size_t start = 0;
    while (start < text.size() && std::isspace(static_cast<unsigned char>(text[start]))) {
        ++start;
    }
    return text.substr(start);
}

std::string rtrim(const std::string& text) {
    size_t end = text.size();
    while (end > 0 && std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return text.substr(0, end);
}

std::string trim(const std::string& text) { return rtrim(ltrim(text)); }

std::string to_lower(std::string text) {
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

bool starts_with(const std::string& text, const std::string& prefix) {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

std::optional<std::string> read_text_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream oss;
    oss << in.rdbuf();
    return oss.str();
}

}  // namespace wu
