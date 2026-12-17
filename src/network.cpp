// Quick network / Wi-Fi popup backed by NetworkManager (nmcli).
#include <gtk/gtk.h>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "i18n.hpp"
#include "panels.hpp"
#include "ui.hpp"
#include "util.hpp"

namespace wu {

namespace {

struct NetDevice {
    std::string name;
    std::string type;
    std::string state;
    std::string connection;
};

struct WifiAp {
    std::string ssid;
    int signal = 0;
    std::string security;
    bool in_use = false;
};

bool nmcli_ok() {
    if (!which("nmcli")) {
        return false;
    }
    auto proc = run({"nmcli", "-t", "-f", "RUNNING", "general"}, 4);
    return proc.code == 0 && proc.out.find("running") != std::string::npos;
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

std::vector<NetDevice> list_devices() {
    auto proc = run({"nmcli", "-t", "-f", "DEVICE,TYPE,STATE,CONNECTION", "device", "status"}, 5);
    if (proc.code != 0) {
        return {};
    }
    std::vector<NetDevice> devices;
    for (const auto& line : split_lines(proc.out)) {
        auto parts = split_terse(line);
        if (parts.size() < 4) {
            continue;
        }
        NetDevice dev{parts[0], parts[1], parts[2], parts[3]};
        if (dev.type == "loopback" || dev.type == "wifi-p2p") {
            continue;
        }
        devices.push_back(std::move(dev));
    }
    return devices;
}

bool wifi_enabled() {
    auto proc = run({"nmcli", "radio", "wifi"}, 4);
    return proc.code == 0 && trim(proc.out) == "enabled";
}

std::vector<WifiAp> wifi_list() {
    auto proc = run(
        {"nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "device", "wifi", "list",
         "--rescan", "auto"},
        12);
    if (proc.code != 0) {
        return {};
    }
    std::map<std::string, WifiAp> best;
    for (const auto& line : split_lines(proc.out)) {
        auto parts = split_terse(line);
        if (parts.size() < 4) {
            continue;
        }
        bool in_use = trim(parts[0]) == "*";
        std::string ssid = parts[1];
        if (ssid.empty()) {
            continue;
        }
        int signal = 0;
        try {
            signal = std::stoi(trim(parts[2]));
        } catch (...) {
            continue;
        }
        std::string security = trim(parts[3]);
        WifiAp ap{ssid, signal, security, in_use};
        auto it = best.find(ssid);
        if (it == best.end() || ap.signal > it->second.signal || ap.in_use) {
            if (it != best.end() && it->second.in_use) {
                ap.in_use = true;
            }
            best[ssid] = std::move(ap);
        }
    }
    std::vector<WifiAp> result;
    result.reserve(best.size());
    for (auto& entry : best) {
        result.push_back(std::move(entry.second));
    }
    std::sort(result.begin(), result.end(), [](const WifiAp& a, const WifiAp& b) {
        if (a.in_use != b.in_use) {
            return a.in_use;
        }
        if (a.signal != b.signal) {
            return a.signal > b.signal;
        }
        return to_lower(a.ssid) < to_lower(b.ssid);
    });
    return result;
}

std::set<std::string> saved_wifi_names() {
    auto proc = run({"nmcli", "-t", "-f", "NAME,TYPE", "connection", "show"}, 5);
    if (proc.code != 0) {
        return {};
    }
    std::set<std::string> names;
    for (const auto& line : split_lines(proc.out)) {
        auto parts = split_terse(line);
        if (parts.size() >= 2 && (parts[1] == "802-11-wireless" || parts[1] == "wifi")) {
            names.insert(parts[0]);
        }
    }
    return names;
}

struct NetworkState {
    bool updating = false;
    GtkWidget* win = nullptr;
    GtkWidget* content = nullptr;
};

void reload(NetworkState* st);

void on_refresh_clicked(GtkButton*, gpointer data) {
    reload(static_cast<NetworkState*>(data));
}

void show_error(NetworkState* st, const std::string& title, const std::string& text) {
    ui::show_message(st->win, title, text.empty() ? tr("Unknown error") : text, true);
}

std::optional<std::string> ask_password(GtkWidget* parent,
                                        const std::string& ssid,
                                        const std::string& hint) {
    GtkWidget* dlg = gtk_dialog_new_with_buttons(
        fmt(tr("Connect to {}"), ssid).c_str(),
        parent ? GTK_WINDOW(gtk_widget_get_toplevel(parent)) : nullptr,
        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        tr("Cancel").c_str(),
        GTK_RESPONSE_CANCEL,
        tr("Connect").c_str(),
        GTK_RESPONSE_OK,
        nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
    GtkWidget* area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    gtk_container_set_border_width(GTK_CONTAINER(area), 12);
    gtk_box_set_spacing(GTK_BOX(area), 8);
    if (!hint.empty()) {
        gtk_box_pack_start(
            GTK_BOX(area), ui::label(hint, 0.0f, true, "wu-muted"), FALSE, FALSE, 0);
    }
    gtk_box_pack_start(
        GTK_BOX(area),
        ui::label(fmt(tr("Enter the Wi-Fi password for \"{}\":"), ssid)),
        FALSE,
        FALSE,
        0);
    GtkWidget* entry = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(entry), FALSE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), tr("Wi-Fi password").c_str());
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_box_pack_start(GTK_BOX(area), entry, FALSE, FALSE, 0);
    ui::suspend_backdrop(parent);
    gtk_widget_show_all(dlg);
    int response = gtk_dialog_run(GTK_DIALOG(dlg));
    std::string value;
    const char* raw = gtk_entry_get_text(GTK_ENTRY(entry));
    if (raw) {
        value = raw;
    }
    gtk_widget_destroy(dlg);
    ui::resume_backdrop(parent);
    if (response == GTK_RESPONSE_OK) {
        return value;
    }
    return std::nullopt;
}

struct ConnectData {
    NetworkState* st = nullptr;
    WifiAp ap;
};

void free_connect_data(gpointer data, GClosure*) {
    delete static_cast<ConnectData*>(data);
}

void on_connect_clicked(GtkButton*, gpointer data) {
    auto* cd = static_cast<ConnectData*>(data);
    NetworkState* st = cd->st;
    const WifiAp& ap = cd->ap;

    std::optional<std::string> password;
    auto saved = saved_wifi_names();
    if (!ap.security.empty() && !saved.count(ap.ssid)) {
        password = ask_password(st->win, ap.ssid, "");
        if (!password) {
            return;
        }
    }
    std::vector<std::string> args = {
        "nmcli", "--wait", "20", "device", "wifi", "connect", ap.ssid};
    if (password && !password->empty()) {
        args.push_back("password");
        args.push_back(*password);
    }
    auto proc = run(args, 25);
    if (proc.code != 0) {
        std::string err = trim(proc.err.empty() ? proc.out : proc.err);
        if (!ap.security.empty() && saved.count(ap.ssid)) {
            auto retry_password = ask_password(
                st->win,
                ap.ssid,
                fmt(tr("The saved connection failed. Please enter the password again:\n{}"), err));
            if (!retry_password) {
                return;
            }
            auto retry_args = args;
            retry_args.push_back("password");
            retry_args.push_back(*retry_password);
            proc = run(retry_args, 25);
            if (proc.code == 0) {
                reload(st);
                return;
            }
            err = trim(proc.err.empty() ? proc.out : proc.err);
        }
        show_error(st, fmt(tr("Connect to {} failed"), ap.ssid), err);
    }
    reload(st);
}

gboolean on_wifi_switch(GtkSwitch*, gboolean state, gpointer data) {
    NetworkState* st = static_cast<NetworkState*>(data);
    if (st->updating) {
        return FALSE;
    }
    auto proc = run({"nmcli", "radio", "wifi", state ? "on" : "off"}, 8);
    if (proc.code != 0) {
        show_error(st,
                   tr("Unable to toggle Wi-Fi"),
                   trim(proc.err.empty() ? proc.out : proc.err));
    }
    reload(st);
    return TRUE;
}

struct EthData {
    NetworkState* st = nullptr;
    NetDevice dev;
    bool connect = true;
};

void free_eth_data(gpointer data, GClosure*) {
    delete static_cast<EthData*>(data);
}

void on_eth_toggle(GtkButton*, gpointer data) {
    auto* ed = static_cast<EthData*>(data);
    NetworkState* st = ed->st;
    std::string action = ed->connect ? "connect" : "disconnect";
    auto proc = run({"nmcli", "device", action, ed->dev.name}, 15);
    if (proc.code != 0) {
        show_error(st,
                   tr("Ethernet operation failed"),
                   trim(proc.err.empty() ? proc.out : proc.err));
    }
    reload(st);
}

void on_open_settings(GtkButton*, gpointer) {
    gchar* argv[] = {const_cast<gchar*>("nm-connection-editor"), nullptr};
    g_spawn_async(nullptr, argv, nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, nullptr);
}

void build_active_card(NetworkState* st, const std::vector<NetDevice>& devices) {
    GtkWidget* card = ui::card(5);
    gtk_box_pack_start(
        GTK_BOX(card), ui::label(tr("Current Connection"), 0.0f, false, "wu-section"),
        FALSE, FALSE, 0);
    if (devices.empty()) {
        gtk_box_pack_start(
            GTK_BOX(card), ui::label(tr("No network devices detected"), 0.0f, false, "wu-muted"),
            FALSE, FALSE, 0);
    }
    for (const auto& dev : devices) {
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        const char* icon = dev.type == "wifi" ? "📶" : (dev.type == "ethernet" ? "🔌" : "🌐");
        std::string name = dev.connection.empty() ? dev.name : dev.connection;
        gtk_box_pack_start(
            GTK_BOX(row), ui::label(std::string(icon) + " " + name), FALSE, FALSE, 0);
        GtkWidget* state_label =
            ui::label(fmt("{} · {}", dev.name, dev.state), 1.0f, false, "wu-small wu-muted");
        gtk_box_pack_end(GTK_BOX(row), state_label, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(card), row, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(st->content), card, FALSE, FALSE, 0);
}

void build_wifi_card(NetworkState* st) {
    GtkWidget* card = ui::card(8);
    GtkWidget* head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(
        GTK_BOX(head), ui::label("📶 " + tr("Wi-Fi"), 0.0f, false, "wu-section"),
        TRUE, TRUE, 0);
    GtkWidget* sw = gtk_switch_new();
    gtk_widget_set_valign(sw, GTK_ALIGN_CENTER);
    bool enabled = wifi_enabled();
    st->updating = true;
    gtk_switch_set_active(GTK_SWITCH(sw), enabled);
    st->updating = false;
    ui::connect(sw, "state-set", on_wifi_switch, st);
    gtk_box_pack_end(GTK_BOX(head), sw, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), head, FALSE, FALSE, 0);

    if (!enabled) {
        gtk_box_pack_start(
            GTK_BOX(card), ui::label(tr("Wi-Fi is disabled"), 0.0f, false, "wu-muted"),
            FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(st->content), card, FALSE, FALSE, 0);
        return;
    }

    auto aps = wifi_list();
    if (aps.empty()) {
        gtk_box_pack_start(
            GTK_BOX(card), ui::label(tr("No Wi-Fi networks found"), 0.0f, false, "wu-muted"),
            FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(st->content), card, FALSE, FALSE, 0);
        return;
    }

    GtkWidget* listbox = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(listbox), GTK_SELECTION_NONE);
    ui::add_class(listbox, "wu-device-list");
    size_t limit = std::min<size_t>(aps.size(), 40);
    for (size_t i = 0; i < limit; ++i) {
        const WifiAp& ap = aps[i];
        GtkWidget* row = gtk_list_box_row_new();
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_margin_top(box, 2);
        gtk_widget_set_margin_bottom(box, 2);
        GtkWidget* left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        std::string title = ap.ssid + (ap.in_use ? "  ✓" : "");
        gtk_box_pack_start(
            GTK_BOX(left),
            ui::label(title, 0.0f, false, ap.in_use ? "wu-accent" : nullptr),
            FALSE,
            FALSE,
            0);
        std::string meta = fmt(tr("Signal {}%"), ap.signal);
        meta += " · ";
        meta += ap.security.empty() ? tr("Open network") : ap.security;
        gtk_box_pack_start(
            GTK_BOX(left), ui::label(meta, 0.0f, false, "wu-small wu-muted"), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), left, TRUE, TRUE, 0);
        if (ap.in_use) {
            gtk_box_pack_end(
                GTK_BOX(box), ui::label(tr("Connected"), 0.0f, false, "wu-small wu-ok"),
                FALSE, FALSE, 0);
        } else {
            GtkWidget* btn = ui::button(tr("Connect"));
            auto* cd = new ConnectData{st, ap};
            g_signal_connect_data(btn, "clicked", G_CALLBACK(on_connect_clicked), cd,
                                  free_connect_data, static_cast<GConnectFlags>(0));
            gtk_box_pack_end(GTK_BOX(box), btn, FALSE, FALSE, 0);
        }
        gtk_container_add(GTK_CONTAINER(row), box);
        gtk_container_add(GTK_CONTAINER(listbox), row);
    }
    GtkWidget* scroll = ui::scrolled(listbox, 150);
    gtk_box_pack_start(GTK_BOX(card), scroll, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(st->content), card, TRUE, TRUE, 0);
}

void build_ethernet_card(NetworkState* st, const std::vector<NetDevice>& devices) {
    std::vector<NetDevice> eths;
    for (const auto& dev : devices) {
        if (dev.type == "ethernet") {
            eths.push_back(dev);
        }
    }
    GtkWidget* card = ui::card(6);
    gtk_box_pack_start(
        GTK_BOX(card), ui::label("🔌 " + tr("Ethernet"), 0.0f, false, "wu-section"),
        FALSE, FALSE, 0);
    if (eths.empty()) {
        gtk_box_pack_start(
            GTK_BOX(card), ui::label(tr("No Ethernet devices detected"), 0.0f, false, "wu-muted"),
            FALSE, FALSE, 0);
    }
    for (const auto& dev : eths) {
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget* left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        std::string name = dev.connection.empty() ? dev.name : dev.connection;
        gtk_box_pack_start(GTK_BOX(left), ui::label(name), FALSE, FALSE, 0);
        gtk_box_pack_start(
            GTK_BOX(left),
            ui::label(fmt("{} · {}", dev.name, dev.state), 0.0f, false, "wu-small wu-muted"),
            FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), left, TRUE, TRUE, 0);
        bool is_connected = starts_with(dev.state, "connected");
        GtkWidget* btn = ui::button(tr(is_connected ? "Disconnect" : "Connect"));
        auto* ed = new EthData{st, dev, !is_connected};
        g_signal_connect_data(btn, "clicked", G_CALLBACK(on_eth_toggle), ed, free_eth_data,
                              static_cast<GConnectFlags>(0));
        gtk_box_pack_end(GTK_BOX(row), btn, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(card), row, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(st->content), card, FALSE, FALSE, 0);
}

void reload(NetworkState* st) {
    st->updating = true;
    ui::clear_box(st->content);
    st->updating = false;
    if (!nmcli_ok()) {
        GtkWidget* card = ui::card();
        gtk_box_pack_start(
            GTK_BOX(card),
            ui::label(tr("NetworkManager (nmcli) is not available.\nPlease make sure NetworkManager is installed and running, or install nmcli and try again."),
                      0.0f,
                      true,
                      "wu-muted"),
            TRUE,
            TRUE,
            0);
        gtk_box_pack_start(GTK_BOX(st->content), card, FALSE, FALSE, 0);
    } else {
        auto devices = list_devices();
        build_active_card(st, devices);
        build_wifi_card(st);
        build_ethernet_card(st, devices);
    }
    gtk_widget_show_all(st->win);
}

}  // namespace

int run_network() {
    NetworkState st;
    st.win = ui::create_window(tr("Network"), 380, 470, true);
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    ui::add_class(root, "wu-root");
    gtk_container_add(GTK_CONTAINER(st.win), root);
    gtk_box_pack_start(
        GTK_BOX(root),
        ui::make_header(tr("Network Settings"), "NetworkManager / nmcli", st.win),
        FALSE,
        FALSE,
        0);

    st.content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_box_pack_start(GTK_BOX(root), st.content, TRUE, TRUE, 0);

    GtkWidget* bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* refresh = ui::button(tr("Refresh"));
    ui::connect(refresh, "clicked", on_refresh_clicked, &st);
    gtk_box_pack_start(GTK_BOX(bottom), refresh, FALSE, FALSE, 0);
    if (which("nm-connection-editor")) {
        GtkWidget* settings = ui::button(tr("Open Network Settings"));
        ui::connect(settings, "clicked", on_open_settings, nullptr);
        gtk_box_pack_end(GTK_BOX(bottom), settings, FALSE, FALSE, 0);
    }
    gtk_box_pack_end(GTK_BOX(root), bottom, FALSE, FALSE, 0);

    reload(&st);
    g_signal_connect(st.win, "destroy", G_CALLBACK(gtk_main_quit), nullptr);
    gtk_widget_show_all(st.win);
    gtk_main();
    return 0;
}

}  // namespace wu
