// Command line entry point for waybar-utils.
#include <dlfcn.h>
#include <fcntl.h>
#include <gtk/gtk.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "i18n.hpp"
#include "panels.hpp"
#include "ui.hpp"
#include "util.hpp"

namespace fs = std::filesystem;

namespace {

using wu::tr;
using wu::fmt;

struct PackageManager {
    std::string name;
    std::string check;
    std::vector<std::string> packages;
    std::vector<std::string> install;
    std::vector<std::string> update;
};

const std::vector<PackageManager>& package_managers() {
    static const std::vector<PackageManager> managers = {
        {"apt",
         "apt-get",
         {"build-essential", "pkg-config", "libgtk-3-dev", "wireplumber",
          "pulseaudio-utils", "network-manager", "libgtk-layer-shell0"},
         {"apt-get", "install", "-y"},
         {"apt-get", "update"}},
        {"pacman",
         "pacman",
         {"base-devel", "pkgconf", "gtk3", "wireplumber", "networkmanager",
          "gtk-layer-shell", "libpulse"},
         {"pacman", "-S", "--needed", "--noconfirm"},
         {}},
        {"dnf",
         "dnf",
         {"gcc-c++", "pkgconf-pkg-config", "gtk3-devel", "wireplumber",
          "NetworkManager", "gtk-layer-shell"},
         {"dnf", "install", "-y"},
         {}},
        {"zypper",
         "zypper",
         {"gcc-c++", "pkg-config", "gtk3-devel", "wireplumber", "NetworkManager",
          "gtk-layer-shell"},
         {"zypper", "--non-interactive", "install"},
         {}},
        {"apk",
         "apk",
         {"build-base", "pkgconfig", "gtk+3.0-dev", "wireplumber", "networkmanager",
          "gtk-layer-shell"},
         {"apk", "add"},
         {}},
        {"xbps",
         "xbps-install",
         {"base-devel", "pkg-config", "gtk+3.0-devel", "wireplumber", "NetworkManager",
          "gtk-layer-shell"},
         {"xbps-install", "-y"},
         {}},
    };
    return managers;
}

std::string config_snippet() {
    std::ostringstream oss;
    oss << tr("Add on-click-right to the corresponding module in your waybar config (this tool never edits your config):")
        << "\n\n";
    oss << R"(    "pulseaudio": {
        ...,
        "on-click-right": "waybar-utils volume"
    },
    "network": {
        ...,
        "on-click-right": "waybar-utils network"
    },
    "cpu": {
        ...,
        "on-click-right": "waybar-utils cpu"
    },
    "clock": {
        ...,
        "on-click-right": "waybar-utils calendar"
    }
)";
    oss << "\n" << tr("You can also trigger it from a custom module:") << "\n";
    oss << R"(    "custom/volume-utils": {
        "format": "🔊",
        "tooltip": false,
        "on-click-right": "waybar-utils volume"
    }
)";
    return oss.str();
}

fs::path install_root() {
    const char* xdg = std::getenv("XDG_DATA_HOME");
    fs::path base;
    if (xdg && *xdg) {
        base = xdg;
    } else {
        base = wu::home_dir() / ".local" / "share";
    }
    return base / wu::APP_NAME;
}

fs::path bin_link() {
    return wu::home_dir() / ".local" / "bin" / wu::APP_NAME;
}

fs::path self_exe() {
    std::error_code ec;
    fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    if (!ec && !exe.empty()) {
        return exe;
    }
    return fs::absolute(fs::path("/proc/self/exe"), ec);
}

std::optional<size_t> detect_package_manager() {
    const auto& managers = package_managers();
    for (size_t i = 0; i < managers.size(); ++i) {
        if (wu::which(managers[i].check)) {
            return i;
        }
    }
    return std::nullopt;
}

bool path_within(const fs::path& child, const fs::path& parent) {
    std::error_code ec1;
    fs::path c = fs::weakly_canonical(child, ec1);
    if (ec1) c = child;
    std::error_code ec2;
    fs::path p = fs::weakly_canonical(parent, ec2);
    if (ec2) p = parent;
    fs::path it = c;
    while (true) {
        if (it == p) {
            return true;
        }
        fs::path next = it.parent_path();
        if (next == it || next.empty()) {
            break;
        }
        it = next;
    }
    return false;
}

std::vector<std::string> with_sudo(const std::vector<std::string>& cmd) {
    std::vector<std::string> full;
    if (geteuid() != 0) {
        full.push_back("sudo");
    }
    full.insert(full.end(), cmd.begin(), cmd.end());
    return full;
}

std::string join_cmd(const std::vector<std::string>& cmd) {
    std::string out;
    for (size_t i = 0; i < cmd.size(); ++i) {
        if (i > 0) out += " ";
        out += cmd[i];
    }
    return out;
}

int run_inherit(const std::vector<std::string>& cmd) {
    std::vector<char*> argv;
    argv.reserve(cmd.size() + 1);
    for (const auto& arg : cmd) {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    pid_t pid = fork();
    if (pid < 0) {
        return 127;
    }
    if (pid == 0) {
        execvp(argv[0], argv.data());
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return 1;
}

int cmd_deps(bool install) {
    auto pm_opt = detect_package_manager();
    if (!pm_opt) {
        std::cerr << tr("No supported package manager detected (apt/pacman/dnf/zypper/apk/xbps).")
                  << "\n";
        return 1;
    }
    const auto& pm = package_managers()[*pm_opt];
    std::vector<std::string> cmd = pm.install;
    cmd.insert(cmd.end(), pm.packages.begin(), pm.packages.end());
    std::cout << fmt(tr("Package manager: {}"), pm.name) << "\n";
    std::cout << tr("Suggested packages:") << "\n";
    for (const auto& pkg : pm.packages) {
        std::cout << "  - " << pkg << "\n";
    }
    if (!install) {
        std::cout << tr("Install command:") << "\n";
        std::cout << "  " << join_cmd(with_sudo(cmd)) << "\n";
        return 0;
    }
    if (geteuid() != 0 && !wu::which("sudo")) {
        std::cerr << tr("Installing dependencies requires root privileges, but sudo was not found.")
                  << "\n";
        return 1;
    }
    if (!pm.update.empty()) {
        auto update_cmd = with_sudo(pm.update);
        std::cout << fmt(tr("Executing: {}"), join_cmd(update_cmd)) << "\n";
        run_inherit(update_cmd);
    }
    auto full_cmd = with_sudo(cmd);
    std::cout << fmt(tr("Executing: {}"), join_cmd(full_cmd)) << "\n";
    return run_inherit(full_cmd);
}

int cmd_install(bool deps) {
    fs::path target = install_root();
    fs::path target_bin = target / "bin" / wu::APP_NAME;
    std::error_code ec;
    fs::create_directories(target_bin.parent_path(), ec);
    fs::path self = self_exe();
    std::error_code ec_self;
    fs::path self_canon = fs::weakly_canonical(self, ec_self);
    std::error_code ec_target;
    fs::path target_canon = fs::weakly_canonical(target_bin, ec_target);
    if (ec_self || ec_target || self_canon != target_canon) {
        fs::path tmp_bin = target / "bin" / (std::string(wu::APP_NAME) + ".new");
        std::error_code tmp_ec;
        fs::remove(tmp_bin, tmp_ec);
        fs::copy_file(self, tmp_bin, fs::copy_options::overwrite_existing, ec);
        if (!ec) {
            if (chmod(tmp_bin.c_str(), 0755) != 0) {
                ec = std::error_code(errno, std::generic_category());
            }
        }
        if (!ec) {
            fs::rename(tmp_bin, target_bin, ec);
        }
        if (ec) {
            std::error_code cleanup_ec;
            fs::remove(tmp_bin, cleanup_ec);
            std::cerr << "failed to install " << target_bin << ": " << ec.message() << "\n";
            return 1;
        }
    } else {
        if (chmod(target_bin.c_str(), 0755) != 0) {
            std::cerr << "failed to chmod " << target_bin << ": " << std::strerror(errno) << "\n";
            return 1;
        }
    }
    // Clean up files left behind by the legacy Python implementation.
    fs::path legacy_lib = target / "lib";
    if (fs::exists(legacy_lib, ec)) {
        fs::remove_all(legacy_lib, ec);
    }

    fs::path link = bin_link();
    fs::create_directories(link.parent_path(), ec);
    bool link_ok = true;
    std::error_code st_ec;
    fs::file_status status = fs::symlink_status(link, st_ec);
    if (fs::exists(status) || fs::is_symlink(status)) {
        bool ours = false;
        if (fs::is_symlink(status)) {
            ours = path_within(link, target);
        } else {
            ours = path_within(link, target);
        }
        if (ours) {
            fs::remove(link, ec);
            if (ec) {
                std::cerr << "failed to remove " << link << ": " << ec.message() << "\n";
                link_ok = false;
            }
        } else {
            std::cerr << fmt(tr("Warning: {} already exists and is not a link created by this tool; not overwriting."),
                             link.string())
                      << "\n";
            link_ok = false;
        }
    }
    if (link_ok) {
        fs::create_symlink(target_bin, link, ec);
        if (ec) {
            std::cerr << "failed to create link " << link << ": " << ec.message() << "\n";
            link_ok = false;
        }
    }
    std::cout << fmt(tr("Installed to {}"), target.string()) << "\n";
    if (link_ok) {
        std::cout << fmt(tr("Command link: {}"), link.string()) << "\n";
        const char* path_env = std::getenv("PATH");
        bool found = false;
        if (path_env) {
            std::stringstream ss(path_env);
            std::string piece;
            while (std::getline(ss, piece, ':')) {
                if (piece == link.parent_path().string()) {
                    found = true;
                    break;
                }
            }
        }
        if (!found) {
            std::cout << fmt(tr("Hint: make sure {} is in your PATH."), link.parent_path().string())
                      << "\n";
        }
    }
    std::cout << "\n" << config_snippet() << "\n";
    if (deps) {
        return cmd_deps(true);
    }
    return 0;
}

int cmd_uninstall(bool keep_config) {
    fs::path target = install_root();
    fs::path link = bin_link();
    bool removed_any = false;
    std::error_code ec;
    fs::file_status status = fs::symlink_status(link, ec);
    if (fs::is_symlink(status)) {
        if (path_within(link, target)) {
            fs::remove(link, ec);
            if (!ec) {
                std::cout << fmt(tr("Removed command link: {}"), link.string()) << "\n";
                removed_any = true;
            }
        } else {
            std::cerr << fmt(tr("Skipped {}: it does not point to {}"), link.string(), target.string())
                      << "\n";
        }
    } else if (fs::exists(status)) {
        std::cerr << fmt(tr("Skipped {}: not a symlink."), link.string()) << "\n";
    }
    if (fs::exists(target, ec)) {
        fs::remove_all(target, ec);
        if (!ec) {
            std::cout << fmt(tr("Removed install directory: {}"), target.string()) << "\n";
            removed_any = true;
        }
    }
    fs::path cfg = wu::config_dir();
    if (!keep_config && fs::exists(cfg, ec)) {
        fs::remove_all(cfg, ec);
        if (!ec) {
            std::cout << fmt(tr("Removed config directory: {}"), cfg.string()) << "\n";
        }
    }
    if (!removed_any) {
        std::cout << tr("No existing waybar-utils installation found.") << "\n";
    }
    return 0;
}

bool layer_shell_available() {
    void* handle = dlopen("libgtk-layer-shell.so.0", RTLD_LAZY);
    if (!handle) {
        handle = dlopen("libgtk-layer-shell.so", RTLD_LAZY);
    }
    if (!handle) {
        return false;
    }
    dlclose(handle);
    return true;
}

int cmd_doctor() {
    struct Check {
        std::string name;
        bool ok;
        std::string note;
    };
    std::vector<Check> checks;
    checks.push_back({tr("wpctl (WirePlumber/PipeWire volume)"), bool(wu::which("wpctl")),
                      tr("volume backend (either wpctl or pactl)")});
    checks.push_back({tr("pactl (PulseAudio volume)"), bool(wu::which("pactl")),
                      tr("volume backend (either wpctl or pactl)")});
    checks.push_back({tr("nmcli (NetworkManager networking)"), bool(wu::which("nmcli")),
                      tr("network panel")});
    checks.push_back({tr("ps (process list)"), bool(wu::which("ps")),
                      tr("CPU panel process stats")});
    checks.push_back({tr("gtk-layer-shell (anchored popup panels, recommended)"),
                      layer_shell_available(), tr("anchors popups to the bottom-right corner")});

    std::cout << tr("waybar-utils environment check:") << "\n";
    for (const auto& check : checks) {
        std::cout << "  [" << (check.ok ? "✓" : "✗") << "] " << check.name << "  — "
                  << check.note << "\n";
    }
    auto pm = detect_package_manager();
    if (pm) {
        std::cout << fmt(tr("Detected package manager: {}"), package_managers()[*pm].name) << "\n";
    } else {
        std::cout << fmt(tr("Detected package manager: {}"), tr("Unknown")) << "\n";
    }
    bool audio_ok = checks[0].ok || checks[1].ok;
    bool nm_ok = checks[2].ok;
    bool ps_ok = checks[3].ok;
    bool ok_all = audio_ok && nm_ok && ps_ok;
    if (!ok_all) {
        std::cout << tr("Hint: run `waybar-utils deps` to see install commands for missing dependencies.")
                  << "\n";
    } else {
        std::cout << tr("All checks passed.") << "\n";
    }
    return ok_all ? 0 : 1;
}

// Returns a kept-open lock fd, -1 if another instance was closed, or -2 if
// locking is unavailable (proceed without a lock).
int acquire_instance(const std::string& kind) {
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    std::string dir = (runtime && *runtime) ? runtime : "/tmp";
    fs::path lock_path = fs::path(dir) / ("waybar-utils-" + kind + ".lock");
    int fd = open(lock_path.c_str(), O_RDWR | O_CREAT, 0600);
    if (fd < 0) {
        return -2;
    }
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        char buf[64] = {0};
        lseek(fd, 0, SEEK_SET);
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        if (n > 0) {
            buf[n] = '\0';
            std::string text = wu::trim(buf);
            bool digits = !text.empty() &&
                          std::all_of(text.begin(), text.end(), [](char c) {
                              return c >= '0' && c <= '9';
                          });
            if (digits) {
                long pid = std::strtol(text.c_str(), nullptr, 10);
                if (pid > 0) {
                    kill(static_cast<pid_t>(pid), SIGTERM);
                }
            }
        }
        close(fd);
        return -1;
    }
    if (ftruncate(fd, 0) == 0) {
        std::string pid_text = std::to_string(getpid());
        lseek(fd, 0, SEEK_SET);
        ssize_t ignored = write(fd, pid_text.data(), pid_text.size());
        (void)ignored;
    }
    return fd;
}

int cmd_gui(const std::string& kind) {
    int lock_fd = acquire_instance(kind);
    if (lock_fd == -1) {
        return 0;
    }
    if (!gtk_init_check(nullptr, nullptr)) {
        std::cerr << tr("Unable to initialize GTK (is a display available?)") << "\n";
        if (lock_fd >= 0) close(lock_fd);
        return 1;
    }
    if (std::getenv("WAYBAR_UTILS_DEBUG")) {
        GdkDisplay* display = gdk_display_get_default();
        std::fprintf(stderr, "[wu-debug] gdk display: %s (%s)\n",
                     display ? G_OBJECT_TYPE_NAME(display) : "null",
                     display ? gdk_display_get_name(display) : "-");
    }
    int result = 2;
    if (kind == "volume") {
        result = wu::run_volume();
    } else if (kind == "network") {
        result = wu::run_network();
    } else if (kind == "cpu") {
        result = wu::run_cpu();
    } else if (kind == "calendar") {
        result = wu::run_calendar();
    }
    if (lock_fd >= 0) close(lock_fd);
    return result;
}

void print_help() {
    std::cout << fmt(tr("Usage: {} [command] [options]"), wu::APP_NAME) << "\n\n";
    std::cout << tr("A small collection of utilities for waybar") << "\n\n";
    std::cout << tr("Commands:") << "\n";
    std::cout << "  volume      " << tr("Open the volume and audio device popup") << "\n";
    std::cout << "  network     " << tr("Open the Wi-Fi / Ethernet popup") << "\n";
    std::cout << "  cpu         " << tr("Open CPU / memory / process details") << "\n";
    std::cout << "  calendar    " << tr("Open calendar and Obsidian Tasks editor") << "\n";
    std::cout << "  install     " << tr("Install to the user directory and optionally install dependencies") << "\n";
    std::cout << "  uninstall   " << tr("Uninstall this tool (does not touch waybar/sway config)") << "\n";
    std::cout << "  deps        " << tr("Show dependencies and install commands") << "\n";
    std::cout << "  doctor      " << tr("Check runtime environment and dependencies") << "\n";
    std::cout << "  config      " << tr("Print the waybar integration example") << "\n\n";
    std::cout << tr("Options:") << "\n";
    std::cout << tr("  -h, --help     Show this help message and exit") << "\n";
    std::cout << "  install --deps        " << tr("Also install dependencies with the system package manager") << "\n";
    std::cout << "  uninstall --keep-config  " << tr("Keep ~/.config/waybar-utils") << "\n";
    std::cout << "  deps --install        " << tr("Install dependencies with the system package manager") << "\n";
}

}  // namespace

int main(int argc, char** argv) {
    g_set_prgname(wu::APP_NAME);
    wu::apply_config_language();

    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        args.emplace_back(argv[i]);
    }
    if (args.empty()) {
        print_help();
        return 0;
    }
    std::string command = args[0];
    if (command == "-h" || command == "--help") {
        print_help();
        return 0;
    }

    bool opt_deps = false;
    bool opt_keep_config = false;
    bool opt_install = false;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "--deps") {
            opt_deps = true;
        } else if (arg == "--keep-config") {
            opt_keep_config = true;
        } else if (arg == "--install") {
            opt_install = true;
        } else if (arg == "-h" || arg == "--help") {
            print_help();
            return 0;
        } else {
            std::cerr << fmt(tr("Unknown command: {}"), arg) << "\n";
            return 2;
        }
    }

    if (command == "volume" || command == "network" || command == "cpu" ||
        command == "calendar") {
        return cmd_gui(command);
    }
    if (command == "install") {
        return cmd_install(opt_deps);
    }
    if (command == "uninstall") {
        return cmd_uninstall(opt_keep_config);
    }
    if (command == "deps") {
        return cmd_deps(opt_install);
    }
    if (command == "doctor") {
        return cmd_doctor();
    }
    if (command == "config") {
        std::cout << config_snippet() << "\n";
        return 0;
    }
    std::cerr << fmt(tr("Unknown command: {}"), command) << "\n";
    print_help();
    return 2;
}
