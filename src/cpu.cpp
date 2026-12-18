// Detailed CPU / memory / temperature popup.
#include <gtk/gtk.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <sys/utsname.h>
#include <thread>
#include <utility>
#include <vector>

#include "i18n.hpp"
#include "panels.hpp"
#include "ui.hpp"
#include "util.hpp"

namespace wu {

namespace {

std::map<std::string, std::pair<long long, long long>> read_cpu_times() {
    std::map<std::string, std::pair<long long, long long>> result;
    std::ifstream in("/proc/stat");
    if (!in) {
        return result;
    }
    std::string line;
    while (std::getline(in, line)) {
        if (!starts_with(line, "cpu")) {
            continue;
        }
        std::istringstream iss(line);
        std::string name;
        iss >> name;
        if (name != "cpu") {
            std::string suffix = name.substr(3);
            if (suffix.empty() ||
                !std::all_of(suffix.begin(), suffix.end(), [](char c) {
                    return c >= '0' && c <= '9';
                })) {
                continue;
            }
        }
        std::vector<long long> values;
        long long v = 0;
        while (iss >> v) {
            values.push_back(v);
        }
        if (values.size() < 4) {
            continue;
        }
        long long idle = values[3] + (values.size() > 4 ? values[4] : 0);
        long long total = 0;
        for (size_t i = 0; i < values.size(); ++i) {
            // guest/guest_nice are already counted in user/nice.
            if (i == 8 || i == 9) {
                continue;
            }
            total += values[i];
        }
        result[name] = {total, idle};
    }
    return result;
}

double cpu_percent(const std::pair<long long, long long>& prev,
                   const std::pair<long long, long long>& cur) {
    long long dt = cur.first - prev.first;
    long long di = cur.second - prev.second;
    if (dt <= 0) {
        return 0.0;
    }
    double value = static_cast<double>(dt - di) * 100.0 / static_cast<double>(dt);
    return std::max(0.0, std::min(100.0, value));
}

std::string cpu_model() {
    std::ifstream in("/proc/cpuinfo");
    if (in) {
        std::string line;
        while (std::getline(in, line)) {
            std::string lower = to_lower(line);
            if ((starts_with(lower, "model name") || starts_with(lower, "hardware")) &&
                line.find(':') != std::string::npos) {
                return trim(line.substr(line.find(':') + 1));
            }
        }
    }
    struct utsname uts {};
    if (uname(&uts) == 0 && uts.machine[0]) {
        return uts.machine;
    }
    return "CPU";
}

long long parse_long(const std::string& text, long long fallback = 0) {
    try {
        size_t pos = 0;
        long long value = std::stoll(text, &pos);
        return pos > 0 ? value : fallback;
    } catch (...) {
        return fallback;
    }
}

std::map<std::string, long long> read_meminfo() {
    std::map<std::string, long long> data;
    std::ifstream in("/proc/meminfo");
    if (!in) {
        return data;
    }
    std::string line;
    while (std::getline(in, line)) {
        size_t pos = line.find(':');
        if (pos == std::string::npos) {
            continue;
        }
        std::string key = line.substr(0, pos);
        std::istringstream iss(line.substr(pos + 1));
        std::string first;
        if (iss >> first) {
            data[key] = parse_long(first) * 1024;
        }
    }
    return data;
}

std::vector<std::pair<std::string, double>> read_temperatures() {
    std::vector<std::pair<std::string, double>> temps;
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<fs::path> hwmons;
    if (fs::is_directory("/sys/class/hwmon", ec)) {
        for (const auto& entry : fs::directory_iterator("/sys/class/hwmon", ec)) {
            std::string name = entry.path().filename().string();
            if (starts_with(name, "hwmon")) {
                hwmons.push_back(entry.path());
            }
        }
    }
    std::sort(hwmons.begin(), hwmons.end());
    for (const auto& hwmon : hwmons) {
        std::string name = hwmon.filename().string();
        if (auto text = read_text_file(hwmon / "name")) {
            std::string trimmed = trim(*text);
            if (!trimmed.empty()) {
                name = trimmed;
            }
        }
        std::vector<fs::path> inputs;
        std::error_code iter_ec;
        if (fs::is_directory(hwmon, iter_ec)) {
            for (const auto& entry : fs::directory_iterator(hwmon, iter_ec)) {
                std::string fname = entry.path().filename().string();
                if (starts_with(fname, "temp") && fname.size() > 6 &&
                    fname.compare(fname.size() - 6, 6, "_input") == 0) {
                    inputs.push_back(entry.path());
                }
            }
        }
        std::sort(inputs.begin(), inputs.end());
        for (const auto& input_path : inputs) {
            auto raw = read_text_file(input_path);
            if (!raw) {
                continue;
            }
            long long milli = parse_long(trim(*raw), -1);
            if (milli < 0) {
                continue;
            }
            double value = static_cast<double>(milli) / 1000.0;
            if (!(value > 0.0 && value < 150.0)) {
                continue;
            }
            std::string label = name;
            std::string label_path = input_path.string();
            size_t pos = label_path.rfind("_input");
            if (pos != std::string::npos) {
                label_path.replace(pos, 6, "_label");
                if (auto src = read_text_file(label_path)) {
                    std::string trimmed = trim(*src);
                    if (!trimmed.empty()) {
                        label = name + "/" + trimmed;
                    }
                }
            }
            temps.emplace_back(label, value);
        }
    }
    std::sort(temps.begin(), temps.end(), [](const auto& a, const auto& b) {
        return a.second > b.second;
    });
    if (temps.size() > 8) {
        temps.resize(8);
    }
    return temps;
}

std::string read_loadavg() {
    if (auto text = read_text_file("/proc/loadavg")) {
        return trim(*text);
    }
    return "";
}

std::string read_uptime() {
    auto text = read_text_file("/proc/uptime");
    if (!text) {
        return "";
    }
    std::istringstream iss(*text);
    double seconds = 0.0;
    if (!(iss >> seconds)) {
        return "";
    }
    long long total = static_cast<long long>(seconds);
    long long days = total / 86400;
    long long rem = total % 86400;
    long long hours = rem / 3600;
    rem %= 3600;
    long long minutes = rem / 60;
    long long secs = rem % 60;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%02lld:%02lld:%02lld", hours, minutes, secs);
    return fmt(tr("{} days {}"), days, buf);
}

std::vector<std::string> split_ws(const std::string& line) {
    std::vector<std::string> parts;
    std::istringstream iss(line);
    std::string token;
    while (iss >> token) {
        parts.push_back(token);
    }
    return parts;
}

std::string top_processes(int limit = 8) {
    auto proc = run({"ps", "-eo", "pid,comm,%cpu,%mem", "--sort=-%cpu", "--no-headers"}, 3);
    if (proc.code != 0) {
        return tr("Unable to read process list");
    }
    std::vector<std::string> lines;
    lines.push_back(tr("PID    Process              CPU%   MEM%"));
    std::istringstream iss(proc.out);
    std::string line;
    int count = 0;
    while (std::getline(iss, line) && count < limit) {
        std::string trimmed = trim(line);
        if (trimmed.empty()) {
            continue;
        }
        auto parts = split_ws(trimmed);
        if (parts.size() < 4) {
            continue;
        }
        std::string pid = parts[0];
        std::string comm = parts[1];
        std::string cpu = parts[2];
        std::string mem = parts[3];
        if (comm.size() > 18) {
            comm = comm.substr(0, 17) + "…";
        }
        std::ostringstream oss;
        oss << pid;
        if (pid.size() < 6) oss << std::string(6 - pid.size(), ' ');
        oss << ' ' << comm;
        if (comm.size() < 20) oss << std::string(20 - comm.size(), ' ');
        oss << ' ';
        if (cpu.size() < 5) oss << std::string(5 - cpu.size(), ' ');
        oss << cpu << ' ';
        if (mem.size() < 5) oss << std::string(5 - mem.size(), ' ');
        oss << mem;
        lines.push_back(oss.str());
        ++count;
    }
    std::string out;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) out += "\n";
        out += lines[i];
    }
    return out;
}

struct CpuSnapshot {
    std::map<std::string, std::pair<long long, long long>> times;
    std::map<std::string, long long> mem;
    std::vector<std::pair<std::string, double>> temps;
    std::string load;
    std::string uptime;
    std::string procs;
};

CpuSnapshot collect_cpu_snapshot() {
    CpuSnapshot snap;
    snap.times = read_cpu_times();
    snap.mem = read_meminfo();
    snap.temps = read_temperatures();
    snap.load = read_loadavg();
    snap.uptime = read_uptime();
    snap.procs = top_processes();
    return snap;
}

struct CpuState {
    bool destroyed = false;
    bool busy = false;
    guint first_timer = 0;
    guint main_timer = 0;

    GtkWidget* win = nullptr;
    GtkWidget* cpu_big = nullptr;
    GtkWidget* cpu_bar = nullptr;
    GtkWidget* cores_grid = nullptr;
    GtkWidget* load_label = nullptr;
    GtkWidget* uptime_label = nullptr;
    GtkWidget* mem_bar = nullptr;
    GtkWidget* mem_label = nullptr;
    GtkWidget* swap_bar = nullptr;
    GtkWidget* swap_label = nullptr;
    GtkWidget* temp_label = nullptr;
    GtkWidget* proc_label = nullptr;
    std::map<std::string, std::pair<GtkWidget*, GtkWidget*>> core_bars;
    std::map<std::string, std::pair<long long, long long>> prev;
};

void apply_snapshot(CpuState* st, const CpuSnapshot& snap) {
    const auto& cur = snap.times;
    if (st->prev.count("cpu") && cur.count("cpu")) {
        double overall = cpu_percent(st->prev["cpu"], cur.at("cpu"));
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f%%", overall);
        gtk_label_set_text(GTK_LABEL(st->cpu_big), buf);
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(st->cpu_bar), overall / 100.0);
    }
    for (const auto& entry : st->core_bars) {
        const std::string& name = entry.first;
        if (st->prev.count(name) && cur.count(name)) {
            double value = cpu_percent(st->prev[name], cur.at(name));
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(entry.second.first), value / 100.0);
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.0f%%", value);
            gtk_label_set_text(GTK_LABEL(entry.second.second), buf);
        }
    }
    st->prev = cur;

    const auto& mem = snap.mem;
    auto mem_get = [&](const char* key) -> long long {
        auto it = mem.find(key);
        return it == mem.end() ? 0 : it->second;
    };
    long long total = mem_get("MemTotal");
    long long avail = mem_get("MemAvailable");
    if (avail == 0) {
        avail = mem_get("MemFree");
    }
    long long used = std::max(0LL, total - avail);
    if (total > 0) {
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(st->mem_bar),
                                      static_cast<double>(used) / static_cast<double>(total));
        gtk_label_set_text(
            GTK_LABEL(st->mem_label),
            fmt(tr("Used {} / {}  (available {})"),
                human_bytes(static_cast<double>(used)),
                human_bytes(static_cast<double>(total)),
                human_bytes(static_cast<double>(avail)))
                .c_str());
    }
    long long swap_total = mem_get("SwapTotal");
    long long swap_free = mem_get("SwapFree");
    long long swap_used = std::max(0LL, swap_total - swap_free);
    if (swap_total > 0) {
        gtk_progress_bar_set_fraction(
            GTK_PROGRESS_BAR(st->swap_bar),
            static_cast<double>(swap_used) / static_cast<double>(swap_total));
        gtk_label_set_text(
            GTK_LABEL(st->swap_label),
            fmt(tr("Swap used {} / {}"),
                human_bytes(static_cast<double>(swap_used)),
                human_bytes(static_cast<double>(swap_total)))
                .c_str());
    } else {
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(st->swap_bar), 0.0);
        gtk_label_set_text(GTK_LABEL(st->swap_label), tr("Swap disabled").c_str());
    }

    if (!snap.temps.empty()) {
        std::string text;
        for (size_t i = 0; i < snap.temps.size(); ++i) {
            if (i > 0) text += "   ";
            char value_buf[32];
            std::snprintf(value_buf, sizeof(value_buf), "%.0f", snap.temps[i].second);
            text += snap.temps[i].first + ": " + value_buf + "°C";
        }
        gtk_label_set_text(GTK_LABEL(st->temp_label), text.c_str());
    } else {
        gtk_label_set_text(GTK_LABEL(st->temp_label),
                           tr("No temperature sensor data available").c_str());
    }

    if (!snap.load.empty()) {
        auto bits = split_ws(snap.load);
        std::string first3;
        for (size_t i = 0; i < bits.size() && i < 3; ++i) {
            if (i > 0) first3 += "  ";
            first3 += bits[i];
        }
        std::string text;
        if (bits.size() > 3) {
            text = fmt(tr("Load: {}  Running/total processes: {}"), first3, bits[3]);
        } else {
            text = fmt(tr("Load: {}"), first3);
        }
        gtk_label_set_text(GTK_LABEL(st->load_label), text.c_str());
    }
    gtk_label_set_text(GTK_LABEL(st->uptime_label),
                       fmt(tr("Uptime: {}"), snap.uptime).c_str());
    gtk_label_set_text(GTK_LABEL(st->proc_label), snap.procs.c_str());
}

struct CpuDelivery {
    CpuState* st = nullptr;
    CpuSnapshot snap;
};

void spawn_cpu_update(CpuState* st) {
    if (st->destroyed || st->busy) {
        return;
    }
    st->busy = true;
    std::thread([st]() {
        auto* delivery = new CpuDelivery{st, collect_cpu_snapshot()};
        g_idle_add(
            [](gpointer data) -> gboolean {
                auto* d = static_cast<CpuDelivery*>(data);
                CpuState* state = d->st;
                state->busy = false;
                if (!state->destroyed) {
                    apply_snapshot(state, d->snap);
                }
                delete d;
                return G_SOURCE_REMOVE;
            },
            delivery);
    }).detach();
}

gboolean first_update(gpointer data) {
    CpuState* st = static_cast<CpuState*>(data);
    st->first_timer = 0;
    spawn_cpu_update(st);
    return G_SOURCE_REMOVE;
}

gboolean tick(gpointer data) {
    CpuState* st = static_cast<CpuState*>(data);
    spawn_cpu_update(st);
    return G_SOURCE_CONTINUE;
}

}  // namespace

int run_cpu() {
    CpuState st;
    st.prev = read_cpu_times();
    st.win = ui::create_window(tr("Resource Details"), 520, 620, true);
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    ui::add_class(root, "wu-root");
    gtk_container_add(GTK_CONTAINER(st.win), root);
    gtk_box_pack_start(
        GTK_BOX(root),
        ui::make_header(tr("Resource Details"), cpu_model(), st.win),
        FALSE,
        FALSE,
        0);

    GtkWidget* scrolled = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    GtkWidget* content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_end(content, 2);
    gtk_container_add(GTK_CONTAINER(scrolled), content);
    gtk_box_pack_start(GTK_BOX(root), scrolled, TRUE, TRUE, 0);

    // CPU overview card
    GtkWidget* cpu_card = ui::card(8);
    GtkWidget* head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(
        GTK_BOX(head), ui::label("🧠 " + tr("CPU Usage"), 0.0f, false, "wu-section"),
        TRUE, TRUE, 0);
    st.cpu_big = ui::label(tr("--%"), 1.0f, false, "wu-value wu-accent");
    gtk_box_pack_end(GTK_BOX(head), st.cpu_big, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(cpu_card), head, FALSE, FALSE, 0);
    st.cpu_bar = gtk_progress_bar_new();
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(st.cpu_bar), FALSE);
    gtk_box_pack_start(GTK_BOX(cpu_card), st.cpu_bar, FALSE, FALSE, 0);

    st.cores_grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(st.cores_grid), 18);
    gtk_grid_set_row_spacing(GTK_GRID(st.cores_grid), 4);
    gtk_box_pack_start(GTK_BOX(cpu_card), st.cores_grid, FALSE, FALSE, 0);
    st.load_label = ui::label("", 0.0f, false, "wu-small wu-muted");
    st.uptime_label = ui::label("", 0.0f, false, "wu-small wu-muted");
    gtk_box_pack_start(GTK_BOX(cpu_card), st.load_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(cpu_card), st.uptime_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(content), cpu_card, FALSE, FALSE, 0);

    std::vector<std::string> cores;
    for (const auto& entry : st.prev) {
        cores.push_back(entry.first);
    }
    std::sort(cores.begin(), cores.end(), [](const std::string& a, const std::string& b) {
        if (a == "cpu" || b == "cpu") {
            return a == "cpu";
        }
        auto num = [](const std::string& s) -> int {
            if (s.size() <= 3) return -1;
            try {
                return std::stoi(s.substr(3));
            } catch (...) {
                return -1;
            }
        };
        return num(a) < num(b);
    });
    int core_index = 0;
    for (const auto& name : cores) {
        if (name == "cpu") {
            continue;
        }
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        std::string short_name = starts_with(name, "cpu") ? "C" + name.substr(3) : name;
        gtk_box_pack_start(
            GTK_BOX(row),
            ui::label(short_name, 0.0f, false, "wu-small wu-mono"),
            FALSE, FALSE, 0);
        GtkWidget* bar = gtk_progress_bar_new();
        gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(bar), FALSE);
        gtk_widget_set_size_request(bar, 72, -1);
        gtk_box_pack_start(GTK_BOX(row), bar, FALSE, FALSE, 0);
        GtkWidget* pct = ui::label("0%", 0.0f, false, "wu-small wu-mono");
        gtk_widget_set_size_request(pct, 38, -1);
        gtk_box_pack_start(GTK_BOX(row), pct, FALSE, FALSE, 0);
        gtk_grid_attach(GTK_GRID(st.cores_grid), row, core_index % 2, core_index / 2, 1, 1);
        st.core_bars[name] = {bar, pct};
        ++core_index;
    }

    // Memory card
    GtkWidget* mem_card = ui::card(6);
    gtk_box_pack_start(
        GTK_BOX(mem_card),
        ui::label("💾 " + tr("Memory & Swap"), 0.0f, false, "wu-section"),
        FALSE, FALSE, 0);
    st.mem_bar = gtk_progress_bar_new();
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(st.mem_bar), FALSE);
    gtk_box_pack_start(GTK_BOX(mem_card), st.mem_bar, FALSE, FALSE, 0);
    st.mem_label = ui::label("", 0.0f, false, "wu-small wu-muted");
    gtk_box_pack_start(GTK_BOX(mem_card), st.mem_label, FALSE, FALSE, 0);
    st.swap_bar = gtk_progress_bar_new();
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(st.swap_bar), FALSE);
    gtk_box_pack_start(GTK_BOX(mem_card), st.swap_bar, FALSE, FALSE, 0);
    st.swap_label = ui::label("", 0.0f, false, "wu-small wu-muted");
    gtk_box_pack_start(GTK_BOX(mem_card), st.swap_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(content), mem_card, FALSE, FALSE, 0);

    // Temperature card
    GtkWidget* temp_card = ui::card(4);
    gtk_box_pack_start(
        GTK_BOX(temp_card),
        ui::label("🌡️ " + tr("Temperature Sensors"), 0.0f, false, "wu-section"),
        FALSE, FALSE, 0);
    st.temp_label = ui::label("", 0.0f, true, "wu-small wu-mono");
    gtk_label_set_max_width_chars(GTK_LABEL(st.temp_label), 64);
    gtk_widget_set_hexpand(st.temp_label, TRUE);
    gtk_box_pack_start(GTK_BOX(temp_card), st.temp_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(content), temp_card, FALSE, FALSE, 0);

    // Processes card
    GtkWidget* proc_card = ui::card(4);
    gtk_box_pack_start(
        GTK_BOX(proc_card),
        ui::label("⚙️ " + tr("Top Processes"), 0.0f, false, "wu-section"),
        FALSE, FALSE, 0);
    st.proc_label = ui::label("", 0.0f, true, "wu-small wu-mono");
    gtk_box_pack_start(GTK_BOX(proc_card), st.proc_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(content), proc_card, FALSE, FALSE, 0);

    struct DestroyHelper {
        static void on_destroy(GtkWidget*, gpointer data) {
            CpuState* state = static_cast<CpuState*>(data);
            state->destroyed = true;
            if (state->first_timer) {
                g_source_remove(state->first_timer);
                state->first_timer = 0;
            }
            if (state->main_timer) {
                g_source_remove(state->main_timer);
                state->main_timer = 0;
            }
            gtk_main_quit();
        }
    };
    g_signal_connect(st.win, "destroy", G_CALLBACK(DestroyHelper::on_destroy), &st);
    gtk_widget_show_all(st.win);
    st.first_timer = g_timeout_add(300, first_update, &st);
    st.main_timer = g_timeout_add_seconds(2, tick, &st);
    gtk_main();
    return 0;
}

}  // namespace wu
