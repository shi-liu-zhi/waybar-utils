// Quick volume / audio device popup.
#include <gtk/gtk.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include "i18n.hpp"
#include "panels.hpp"
#include "ui.hpp"
#include "util.hpp"

namespace wu {

namespace {

struct Device {
    std::string id;
    std::string name;
    bool is_default = false;
    double volume = 0.0;
    bool muted = false;
};

enum class BackendKind { None, WirePlumber, Pactl };

std::string strip_tree_prefix(std::string text) {
    while (true) {
        if (!text.empty() && text[0] == ' ') {
            text.erase(0, 1);
            continue;
        }
        bool removed = false;
        for (const char* glyph : {"│", "├", "└", "─"}) {
            size_t len = std::char_traits<char>::length(glyph);
            if (text.compare(0, len, glyph) == 0) {
                text.erase(0, len);
                removed = true;
                break;
            }
        }
        if (!removed) {
            break;
        }
    }
    return text;
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(std::move(line));
        if (end == text.size()) {
            break;
        }
        start = end + 1;
    }
    return lines;
}

void sort_devices(std::vector<Device>& devices) {
    std::sort(devices.begin(), devices.end(), [](const Device& a, const Device& b) {
        if (a.is_default != b.is_default) {
            return a.is_default;
        }
        return to_lower(a.name) < to_lower(b.name);
    });
}

// ---------- WirePlumber / PipeWire ----------

bool wp_available() {
    if (!which("wpctl")) {
        return false;
    }
    auto proc = run({"wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@"}, 2);
    return proc.code == 0;
}

std::vector<Device> wp_list_section(const std::string& section) {
    auto proc = run({"wpctl", "status"}, 3);
    if (proc.code != 0) {
        return {};
    }
    std::vector<Device> devices;
    bool in_audio = false;
    bool in_section = false;
    static const std::regex dev_re(R"(^(\*)?\s*(\d+)\.\s+(.*)$)");
    static const std::regex vol_re(R"(\s*\[vol:\s*([\d.]+)(\s*\[MUTED\])?\]\s*$)");
    static const std::set<std::string> markers = {
        "Sinks:", "Sources:", "Devices:", "Filters:", "Streams:"};

    for (const auto& raw : split_lines(proc.out)) {
        if (starts_with(raw, "Audio")) {
            in_audio = true;
            continue;
        }
        if (!raw.empty() && !std::isspace(static_cast<unsigned char>(raw[0]))) {
            if (starts_with(raw, "Video") || starts_with(raw, "Settings")) {
                break;
            }
            continue;
        }
        if (!in_audio) {
            continue;
        }
        std::string clean = trim(strip_tree_prefix(trim(raw)));
        if (markers.count(clean)) {
            in_section = (clean == section);
            continue;
        }
        if (!in_section) {
            continue;
        }
        std::smatch match;
        if (!std::regex_match(clean, match, dev_re)) {
            continue;
        }
        Device dev;
        dev.is_default = match[1].matched;
        dev.id = match[2].str();
        dev.name = trim(match[3].str());

        std::smatch vm;
        if (std::regex_search(dev.name, vm, vol_re)) {
            try {
                dev.volume = std::stod(vm[1].str());
            } catch (...) {
                dev.volume = 0.0;
            }
            dev.muted = vm[2].matched;
            dev.name = trim(dev.name.substr(0, static_cast<size_t>(vm.position())));
        }
        devices.push_back(std::move(dev));
    }
    sort_devices(devices);
    return devices;
}

// ---------- PulseAudio / pactl ----------

bool pactl_available() {
    if (!which("pactl")) {
        return false;
    }
    auto proc = run({"pactl", "info"}, 2);
    return proc.code == 0;
}

std::vector<Device> pactl_list(const std::string& kind) {
    auto proc = run({"pactl", "list", kind + "s"}, 3);
    if (proc.code != 0) {
        return {};
    }
    auto default_proc = run({"pactl", "get-default-" + kind}, 2);
    std::string default_name = default_proc.code == 0 ? trim(default_proc.out) : "";

    std::vector<Device> devices;
    std::map<std::string, std::string> block;

    auto finish = [&]() {
        auto name_it = block.find("Name");
        if (name_it == block.end() || name_it->second.empty()) {
            block.clear();
            return;
        }
        const std::string& name = name_it->second;
        std::string desc = name;
        auto desc_it = block.find("Description");
        if (desc_it != block.end()) {
            desc = desc_it->second;
        }
        bool muted = false;
        auto mute_it = block.find("Mute");
        if (mute_it != block.end()) {
            muted = to_lower(mute_it->second) == "yes";
        }
        double vol = 0.0;
        auto vol_it = block.find("Volume");
        if (vol_it != block.end()) {
            static const std::regex pct_re(R"((\d+)%)");
            std::smatch m;
            if (std::regex_search(vol_it->second, m, pct_re)) {
                try {
                    vol = std::stoi(m[1].str()) / 100.0;
                } catch (...) {
                    vol = 0.0;
                }
            }
        }
        devices.push_back(Device{name, desc, name == default_name, vol, muted});
        block.clear();
    };

    static const std::regex header_re(R"(^(Sink|Source) #\d+)");
    for (const auto& raw : split_lines(proc.out)) {
        std::string line = trim(raw);
        if (std::regex_search(line, header_re)) {
            finish();
            continue;
        }
        if (!raw.empty() && raw[0] == '\t' && line.find(':') != std::string::npos) {
            size_t pos = line.find(':');
            std::string key = trim(line.substr(0, pos));
            std::string value = trim(line.substr(pos + 1));
            if ((key == "Name" || key == "Description" || key == "Mute" || key == "Volume") &&
                block.find(key) == block.end()) {
                block[key] = value;
            }
        }
    }
    finish();
    sort_devices(devices);
    return devices;
}

std::string pactl_kind_for(const std::string& id) {
    for (const auto& dev : pactl_list("sink")) {
        if (dev.id == id) {
            return "sink";
        }
    }
    return "source";
}

BackendKind choose_backend() {
    if (wp_available()) {
        return BackendKind::WirePlumber;
    }
    if (pactl_available()) {
        return BackendKind::Pactl;
    }
    return BackendKind::None;
}

std::vector<Device> list_devices(BackendKind backend, bool output) {
    if (backend == BackendKind::WirePlumber) {
        return wp_list_section(output ? "Sinks:" : "Sources:");
    }
    if (backend == BackendKind::Pactl) {
        return pactl_list(output ? "sink" : "source");
    }
    return {};
}

void set_default_device(BackendKind backend, const std::string& id) {
    if (backend == BackendKind::WirePlumber) {
        run({"wpctl", "set-default", id}, 3);
    } else if (backend == BackendKind::Pactl) {
        run({"pactl", "set-default-" + pactl_kind_for(id), id}, 3);
    }
}

void set_device_volume(BackendKind backend, const std::string& id, double value) {
    value = std::max(0.0, std::min(1.0, value));
    if (backend == BackendKind::WirePlumber) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.2f", value);
        run({"wpctl", "set-volume", id, buf}, 3);
    } else if (backend == BackendKind::Pactl) {
        int pct = static_cast<int>(std::lround(value * 100.0));
        run({"pactl", "set-" + pactl_kind_for(id) + "-volume", id, std::to_string(pct) + "%"}, 3);
    }
}

void set_device_mute(BackendKind backend, const std::string& id, bool muted) {
    if (backend == BackendKind::WirePlumber) {
        run({"wpctl", "set-mute", id, muted ? "1" : "0"}, 3);
    } else if (backend == BackendKind::Pactl) {
        run({"pactl", "set-" + pactl_kind_for(id) + "-mute", id, muted ? "1" : "0"}, 3);
    }
}

// ---------- UI ----------

struct VolumeState {
    BackendKind backend = BackendKind::None;
    bool updating = false;
    GtkWidget* win = nullptr;
    GtkWidget* content = nullptr;

    GtkWidget* output_combo = nullptr;
    GtkWidget* output_scale = nullptr;
    GtkWidget* output_value = nullptr;
    GtkWidget* output_mute = nullptr;
    std::vector<Device> output_devices;

    guint output_timer = 0;
    int output_pending = -1;
    guint input_timer = 0;
    int input_pending = -1;

    GtkWidget* input_combo = nullptr;
    GtkWidget* input_scale = nullptr;
    GtkWidget* input_value = nullptr;
    GtkWidget* input_mute = nullptr;
    std::vector<Device> input_devices;
};

constexpr guint VOLUME_COMMIT_DELAY_MS = 120;

void cancel_kind_timer(VolumeState* st, bool output) {
    if (output) {
        if (st->output_timer) {
            g_source_remove(st->output_timer);
            st->output_timer = 0;
        }
        st->output_pending = -1;
    } else {
        if (st->input_timer) {
            g_source_remove(st->input_timer);
            st->input_timer = 0;
        }
        st->input_pending = -1;
    }
}

void cancel_all_timers(VolumeState* st) {
    cancel_kind_timer(st, true);
    cancel_kind_timer(st, false);
}

struct KindWidgets {
    GtkWidget* combo = nullptr;
    GtkWidget* scale = nullptr;
    GtkWidget* value = nullptr;
    GtkWidget* mute = nullptr;
};

KindWidgets widgets_for(VolumeState* st, bool output) {
    if (output) {
        return {st->output_combo, st->output_scale, st->output_value, st->output_mute};
    }
    return {st->input_combo, st->input_scale, st->input_value, st->input_mute};
}

std::vector<Device>* devices_for(VolumeState* st, bool output) {
    return output ? &st->output_devices : &st->input_devices;
}

Device* current_device(VolumeState* st, bool output) {
    auto w = widgets_for(st, output);
    auto* devices = devices_for(st, output);
    if (!w.combo || devices->empty()) {
        return nullptr;
    }
    int idx = gtk_combo_box_get_active(GTK_COMBO_BOX(w.combo));
    if (idx >= 0 && idx < static_cast<int>(devices->size())) {
        return &(*devices)[static_cast<size_t>(idx)];
    }
    return nullptr;
}

void refresh_kind(VolumeState* st, bool output);

void on_refresh_clicked(GtkButton*, gpointer data) {
    VolumeState* st = static_cast<VolumeState*>(data);
    cancel_all_timers(st);
    st->updating = true;
    ui::clear_box(st->content);
    st->output_combo = st->output_scale = st->output_value = st->output_mute = nullptr;
    st->input_combo = st->input_scale = st->input_value = st->input_mute = nullptr;
    st->updating = false;

    if (st->backend == BackendKind::None) {
        GtkWidget* card = ui::card();
        gtk_box_pack_start(
            GTK_BOX(card),
            ui::label(tr("No audio control tool available.\nPlease install WirePlumber (wpctl) or PulseAudio tools (pactl)."),
                      0.0f,
                      true,
                      "wu-muted"),
            TRUE,
            TRUE,
            0);
        gtk_box_pack_start(GTK_BOX(st->content), card, TRUE, TRUE, 0);
    } else {
        refresh_kind(st, true);
        refresh_kind(st, false);
    }
    gtk_widget_show_all(st->win);
}

void refresh_kind(VolumeState* st, bool output) {
    if (st->backend == BackendKind::None) {
        return;
    }
    cancel_kind_timer(st, output);
    auto devices = list_devices(st->backend, output);
    auto w = widgets_for(st, output);
    if (!w.combo || !w.scale || !w.value || !w.mute) {
        return;
    }
    *devices_for(st, output) = devices;

    st->updating = true;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(w.combo));
    if (devices.empty()) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(w.combo), tr("No device found").c_str());
        gtk_combo_box_set_active(GTK_COMBO_BOX(w.combo), 0);
        gtk_widget_set_sensitive(w.scale, FALSE);
        gtk_widget_set_sensitive(w.mute, FALSE);
        gtk_label_set_text(GTK_LABEL(w.value), "0%");
        st->updating = false;
        return;
    }
    int selected = 0;
    for (size_t i = 0; i < devices.size(); ++i) {
        std::string prefix = devices[i].is_default ? "● " : "○ ";
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(w.combo),
                                       (prefix + devices[i].name).c_str());
        if (devices[i].is_default) {
            selected = static_cast<int>(i);
        }
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(w.combo), selected);
    const Device& dev = devices[static_cast<size_t>(selected)];
    gtk_widget_set_sensitive(w.scale, TRUE);
    gtk_widget_set_sensitive(w.mute, TRUE);
    int pct = static_cast<int>(std::lround(dev.volume * 100.0));
    gtk_range_set_value(GTK_RANGE(w.scale), pct);
    gtk_label_set_text(GTK_LABEL(w.value), (std::to_string(pct) + "%").c_str());
    if (dev.muted) {
        gtk_button_set_label(GTK_BUTTON(w.mute), tr("Muted").c_str());
        ui::add_class(w.mute, "wu-danger");
    } else {
        gtk_button_set_label(GTK_BUTTON(w.mute), tr("Mute").c_str());
        ui::remove_class(w.mute, "wu-danger");
    }
    st->updating = false;
}

void on_combo_changed(VolumeState* st, GtkComboBox* combo, bool output) {
    if (st->updating || st->backend == BackendKind::None) {
        return;
    }
    int idx = gtk_combo_box_get_active(combo);
    auto* devices = devices_for(st, output);
    if (idx >= 0 && idx < static_cast<int>(devices->size())) {
        Device& dev = (*devices)[static_cast<size_t>(idx)];
        if (!dev.is_default) {
            set_default_device(st->backend, dev.id);
            // Rebuild both device lists because switching default reorders them.
            on_refresh_clicked(nullptr, st);
        }
    }
}

void on_output_combo_changed(GtkComboBox* combo, gpointer data) {
    on_combo_changed(static_cast<VolumeState*>(data), combo, true);
}
void on_input_combo_changed(GtkComboBox* combo, gpointer data) {
    on_combo_changed(static_cast<VolumeState*>(data), combo, false);
}

gboolean commit_output_volume(gpointer data) {
    VolumeState* st = static_cast<VolumeState*>(data);
    st->output_timer = 0;
    int pct = st->output_pending;
    st->output_pending = -1;
    if (pct >= 0 && st->backend != BackendKind::None) {
        Device* dev = current_device(st, true);
        if (dev) {
            set_device_volume(st->backend, dev->id, pct / 100.0);
            dev->volume = pct / 100.0;
        }
    }
    return G_SOURCE_REMOVE;
}

gboolean commit_input_volume(gpointer data) {
    VolumeState* st = static_cast<VolumeState*>(data);
    st->input_timer = 0;
    int pct = st->input_pending;
    st->input_pending = -1;
    if (pct >= 0 && st->backend != BackendKind::None) {
        Device* dev = current_device(st, false);
        if (dev) {
            set_device_volume(st->backend, dev->id, pct / 100.0);
            dev->volume = pct / 100.0;
        }
    }
    return G_SOURCE_REMOVE;
}

void schedule_volume_commit(VolumeState* st, bool output, int pct) {
    if (output) {
        st->output_pending = pct;
        if (!st->output_timer) {
            st->output_timer = g_timeout_add(VOLUME_COMMIT_DELAY_MS, commit_output_volume, st);
        }
    } else {
        st->input_pending = pct;
        if (!st->input_timer) {
            st->input_timer = g_timeout_add(VOLUME_COMMIT_DELAY_MS, commit_input_volume, st);
        }
    }
}

void on_scale_changed(VolumeState* st, GtkRange* range, bool output) {
    if (st->updating || st->backend == BackendKind::None) {
        return;
    }
    double raw = gtk_range_get_value(range);
    int pct = static_cast<int>(std::lround(raw));
    pct = std::max(0, std::min(100, pct));
    if (std::fabs(raw - pct) > 0.001) {
        st->updating = true;
        gtk_range_set_value(range, pct);
        st->updating = false;
    }
    auto w = widgets_for(st, output);
    if (w.value) {
        gtk_label_set_text(GTK_LABEL(w.value), (std::to_string(pct) + "%").c_str());
    }
    Device* dev = current_device(st, output);
    if (dev) {
        dev->volume = pct / 100.0;
        schedule_volume_commit(st, output, pct);
    }
}

void on_output_scale_changed(GtkRange* range, gpointer data) {
    on_scale_changed(static_cast<VolumeState*>(data), range, true);
}
void on_input_scale_changed(GtkRange* range, gpointer data) {
    on_scale_changed(static_cast<VolumeState*>(data), range, false);
}

gboolean on_scale_scroll(VolumeState* st, GtkWidget* scale, GdkEventScroll* event, bool output) {
    double delta = 0.0;
    if (event->direction == GDK_SCROLL_UP) {
        delta = 1.0;
    } else if (event->direction == GDK_SCROLL_DOWN) {
        delta = -1.0;
    } else if (event->direction == GDK_SCROLL_SMOOTH) {
        if (event->delta_y < 0) {
            delta = 1.0;
        } else if (event->delta_y > 0) {
            delta = -1.0;
        }
    }
    if (delta == 0.0) {
        return FALSE;
    }
    int current = static_cast<int>(std::lround(gtk_range_get_value(GTK_RANGE(scale))));
    int next = std::max(0, std::min(100, current + static_cast<int>(delta)));
    if (next == current) {
        return TRUE;
    }
    st->updating = true;
    gtk_range_set_value(GTK_RANGE(scale), next);
    st->updating = false;
    // Emit the normal update path for label/device state and debounced commit.
    on_scale_changed(st, GTK_RANGE(scale), output);
    return TRUE;
}

gboolean on_output_scale_scroll(GtkWidget* scale, GdkEventScroll* event, gpointer data) {
    return on_scale_scroll(static_cast<VolumeState*>(data), scale, event, true);
}

gboolean on_input_scale_scroll(GtkWidget* scale, GdkEventScroll* event, gpointer data) {
    return on_scale_scroll(static_cast<VolumeState*>(data), scale, event, false);
}

void on_mute_clicked(VolumeState* st, bool output) {
    if (st->backend == BackendKind::None) {
        return;
    }
    Device* dev = current_device(st, output);
    if (dev) {
        set_device_mute(st->backend, dev->id, !dev->muted);
        refresh_kind(st, output);
    }
}

void on_output_mute_clicked(GtkButton*, gpointer data) {
    on_mute_clicked(static_cast<VolumeState*>(data), true);
}
void on_input_mute_clicked(GtkButton*, gpointer data) {
    on_mute_clicked(static_cast<VolumeState*>(data), false);
}

GtkWidget* build_device_card(VolumeState* st, bool output, const std::string& title,
                             const std::string& icon) {
    GtkWidget* card = ui::card(8);
    GtkWidget* head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(head),
                       ui::label(icon + " " + title, 0.0f, false, "wu-section"),
                       TRUE,
                       TRUE,
                       0);
    GtkWidget* value_lbl = ui::label("0%", 1.0f, false, "wu-value");
    gtk_box_pack_end(GTK_BOX(head), value_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), head, FALSE, FALSE, 0);

    GtkWidget* combo = gtk_combo_box_text_new();
    gtk_widget_set_hexpand(combo, TRUE);
    if (output) {
        ui::connect(combo, "changed", on_output_combo_changed, st);
    } else {
        ui::connect(combo, "changed", on_input_combo_changed, st);
    }
    gtk_box_pack_start(GTK_BOX(card), combo, FALSE, FALSE, 0);

    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
    gtk_scale_set_draw_value(GTK_SCALE(scale), FALSE);
    gtk_scale_set_digits(GTK_SCALE(scale), 0);
    gtk_range_set_round_digits(GTK_RANGE(scale), 0);
    gtk_range_set_increments(GTK_RANGE(scale), 1, 10);
    gtk_widget_set_hexpand(scale, TRUE);
    if (output) {
        ui::connect(scale, "value-changed", on_output_scale_changed, st);
        ui::connect(scale, "scroll-event", on_output_scale_scroll, st);
    } else {
        ui::connect(scale, "value-changed", on_input_scale_changed, st);
        ui::connect(scale, "scroll-event", on_input_scale_scroll, st);
    }
    gtk_box_pack_start(GTK_BOX(row), scale, TRUE, TRUE, 0);
    GtkWidget* mute = gtk_button_new_with_label(tr("Mute").c_str());
    gtk_widget_set_size_request(mute, 72, -1);
    if (output) {
        ui::connect(mute, "clicked", on_output_mute_clicked, st);
    } else {
        ui::connect(mute, "clicked", on_input_mute_clicked, st);
    }
    gtk_box_pack_end(GTK_BOX(row), mute, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), row, FALSE, FALSE, 0);

    if (output) {
        st->output_combo = combo;
        st->output_scale = scale;
        st->output_value = value_lbl;
        st->output_mute = mute;
    } else {
        st->input_combo = combo;
        st->input_scale = scale;
        st->input_value = value_lbl;
        st->input_mute = mute;
    }
    return card;
}

}  // namespace

int run_volume() {
    VolumeState st;
    st.backend = choose_backend();

    st.win = ui::create_window(tr("Volume"), 340);
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    ui::add_class(root, "wu-root");
    gtk_container_add(GTK_CONTAINER(st.win), root);

    std::string backend_name = tr("No audio backend detected");
    if (st.backend == BackendKind::WirePlumber) {
        backend_name = tr("PipeWire / WirePlumber");
    } else if (st.backend == BackendKind::Pactl) {
        backend_name = tr("PulseAudio / pactl");
    }
    gtk_box_pack_start(
        GTK_BOX(root),
        ui::make_header(tr("Volume Control"), backend_name, st.win),
        FALSE,
        FALSE,
        0);

    st.content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_box_pack_start(GTK_BOX(root), st.content, TRUE, TRUE, 0);

    GtkWidget* bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* refresh = ui::button(tr("Refresh"));
    ui::connect(refresh, "clicked", on_refresh_clicked, &st);
    gtk_box_pack_end(GTK_BOX(bottom), refresh, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(root), bottom, FALSE, FALSE, 0);

    if (st.backend == BackendKind::None) {
        on_refresh_clicked(nullptr, &st);
    } else {
        gtk_box_pack_start(
            GTK_BOX(st.content),
            build_device_card(&st, true, tr("Output / Speakers"), "🔊"),
            FALSE,
            FALSE,
            0);
        gtk_box_pack_start(
            GTK_BOX(st.content),
            build_device_card(&st, false, tr("Input / Microphone"), "🎤"),
            FALSE,
            FALSE,
            0);
        refresh_kind(&st, true);
        refresh_kind(&st, false);
    }

    struct DestroyHelper {
        static void on_destroy(GtkWidget*, gpointer data) {
            cancel_all_timers(static_cast<VolumeState*>(data));
            gtk_main_quit();
        }
    };
    g_signal_connect(st.win, "destroy", G_CALLBACK(DestroyHelper::on_destroy), &st);
    gtk_widget_show_all(st.win);
    gtk_main();
    return 0;
}

}  // namespace wu
