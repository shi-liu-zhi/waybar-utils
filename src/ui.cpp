#include "ui.hpp"

#include <dlfcn.h>

#include <cstring>
#include <type_traits>
#include <vector>

#include "i18n.hpp"
#include "util.hpp"

namespace wu::ui {

namespace {

// GtkLayerShell constants (from gtk-layer-shell headers).
constexpr int EDGE_LEFT = 0;
constexpr int EDGE_RIGHT = 1;
constexpr int EDGE_TOP = 2;
constexpr int EDGE_BOTTOM = 3;
constexpr int LAYER_OVERLAY = 3;
constexpr int KEYBOARD_NONE = 0;
constexpr int KEYBOARD_EXCLUSIVE = 1;

struct LayerShellApi {
    bool checked = false;
    void* handle = nullptr;
    int (*is_supported)() = nullptr;
    void (*init_for_window)(GtkWindow*) = nullptr;
    void (*set_namespace)(GtkWindow*, const char*) = nullptr;
    void (*set_layer)(GtkWindow*, int) = nullptr;
    void (*set_anchor)(GtkWindow*, int, int) = nullptr;
    void (*set_margin)(GtkWindow*, int, int) = nullptr;
    void (*set_keyboard_mode)(GtkWindow*, int) = nullptr;
    void (*set_exclusive_zone)(GtkWindow*, int) = nullptr;
    void (*set_monitor)(GtkWindow*, GdkMonitor*) = nullptr;
};

LayerShellApi& layer_shell() {
    static LayerShellApi api;
    if (api.checked) {
        return api;
    }
    api.checked = true;
    api.handle = dlopen("libgtk-layer-shell.so.0", RTLD_LAZY);
    if (!api.handle) {
        api.handle = dlopen("libgtk-layer-shell.so", RTLD_LAZY);
    }
    if (!api.handle) {
        return api;
    }
    auto load = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(api.handle, name));
    };
    load(api.is_supported, "gtk_layer_is_supported");
    load(api.init_for_window, "gtk_layer_init_for_window");
    load(api.set_namespace, "gtk_layer_set_namespace");
    load(api.set_layer, "gtk_layer_set_layer");
    load(api.set_anchor, "gtk_layer_set_anchor");
    load(api.set_margin, "gtk_layer_set_margin");
    load(api.set_keyboard_mode, "gtk_layer_set_keyboard_mode");
    load(api.set_exclusive_zone, "gtk_layer_set_exclusive_zone");
    load(api.set_monitor, "gtk_layer_set_monitor");
    if (!api.is_supported || !api.init_for_window || !api.set_namespace || !api.set_layer ||
        !api.set_anchor || !api.set_margin || !api.set_keyboard_mode || !api.set_exclusive_zone) {
        dlclose(api.handle);
        api.handle = nullptr;
    }
    return api;
}

bool enable_layer_shell(GtkWindow* win, int margin_right, int margin_bottom) {
    auto& api = layer_shell();
    if (!api.handle) {
        debug_log("layer-shell: no library");
        return false;
    }
    if (!api.is_supported()) {
        debug_log("layer-shell: not supported");
        return false;
    }
    debug_log("layer-shell: enabled");
    api.init_for_window(win);
    api.set_namespace(win, "waybar-utils");
    api.set_layer(win, LAYER_OVERLAY);
    api.set_anchor(win, EDGE_RIGHT, 1);
    api.set_anchor(win, EDGE_BOTTOM, 1);
    api.set_margin(win, EDGE_RIGHT, margin_right);
    api.set_margin(win, EDGE_BOTTOM, margin_bottom);
    api.set_keyboard_mode(win, KEYBOARD_EXCLUSIVE);
    api.set_exclusive_zone(win, -1);
    return true;
}

bool enable_backdrop_layer_shell(GtkWindow* win) {
    auto& api = layer_shell();
    if (!api.handle || !api.is_supported()) {
        return false;
    }
    api.init_for_window(win);
    api.set_namespace(win, "waybar-utils-backdrop");
    api.set_layer(win, LAYER_OVERLAY);
    api.set_anchor(win, EDGE_LEFT, 1);
    api.set_anchor(win, EDGE_RIGHT, 1);
    api.set_anchor(win, EDGE_TOP, 1);
    api.set_anchor(win, EDGE_BOTTOM, 1);
    api.set_keyboard_mode(win, KEYBOARD_NONE);
    api.set_exclusive_zone(win, -1);
    return true;
}

gboolean on_backdrop_button_press(GtkWidget* backdrop, GdkEventButton* event, gpointer) {
    GtkWidget* popup = GTK_WIDGET(g_object_get_data(G_OBJECT(backdrop), "wu-popup"));
    if (popup && (event->button == 1 || event->button == 3)) {
        if (!g_object_get_data(G_OBJECT(popup), "wu-closing")) {
            g_object_set_data(G_OBJECT(popup), "wu-closing", GINT_TO_POINTER(1));
            // Defer destruction so we do not destroy the clicked backdrop widget
            // while it is still handling its own button-press event.
            g_idle_add(
                [](gpointer data) -> gboolean {
                    GtkWidget* widget = GTK_WIDGET(data);
                    gtk_widget_destroy(widget);
                    g_object_unref(widget);
                    return G_SOURCE_REMOVE;
                },
                g_object_ref(popup));
        }
    }
    return TRUE;
}

struct BackdropSet {
    std::vector<GtkWidget*> windows;
};

void free_backdrop_set(gpointer data) {
    delete static_cast<BackdropSet*>(data);
}

GtkWidget* create_backdrop_window(GtkWidget* popup, GdkMonitor* monitor) {
    GtkWidget* backdrop = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(backdrop), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(backdrop), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(backdrop), TRUE);
    GdkScreen* screen = gtk_widget_get_screen(backdrop);
    if (screen) {
        GdkVisual* rgba = gdk_screen_get_rgba_visual(screen);
        if (rgba) {
            gtk_widget_set_visual(backdrop, rgba);
        }
    }
    gtk_widget_set_app_paintable(backdrop, TRUE);
    if (!enable_backdrop_layer_shell(GTK_WINDOW(backdrop))) {
        gtk_widget_destroy(backdrop);
        return nullptr;
    }
    auto& api = layer_shell();
    if (monitor && api.handle && api.set_monitor) {
        api.set_monitor(GTK_WINDOW(backdrop), monitor);
    }
    add_class(backdrop, "wu-window");
    gtk_widget_add_events(backdrop, GDK_BUTTON_PRESS_MASK);
    g_object_set_data(G_OBJECT(backdrop), "wu-popup", popup);
    g_signal_connect(backdrop, "button-press-event", G_CALLBACK(on_backdrop_button_press), nullptr);
    gtk_widget_show_all(backdrop);
    return backdrop;
}

void create_backdrops(GtkWidget* popup) {
    auto* set = new BackdropSet();
    g_object_set_data_full(G_OBJECT(popup), "wu-backdrops", set, free_backdrop_set);
    GdkDisplay* display = gdk_display_get_default();
    auto& api = layer_shell();
    int monitors = display ? gdk_display_get_n_monitors(display) : 0;
    if (api.handle && api.set_monitor && monitors > 0) {
        for (int i = 0; i < monitors; ++i) {
            GdkMonitor* monitor = gdk_display_get_monitor(display, i);
            GtkWidget* window = create_backdrop_window(popup, monitor);
            if (window) {
                set->windows.push_back(window);
            }
        }
    } else {
        GtkWidget* window = create_backdrop_window(popup, nullptr);
        if (window) {
            set->windows.push_back(window);
        }
    }
}


gboolean on_key_press(GtkWidget* widget, GdkEventKey* event, gpointer) {
    if (event->keyval == GDK_KEY_Escape) {
        gtk_widget_destroy(widget);
        return TRUE;
    }
    return FALSE;
}

bool has_visible_modal_other_than(GtkWidget* self) {
    GList* windows = gtk_window_list_toplevels();
    bool found = false;
    for (GList* item = windows; item != nullptr; item = item->next) {
        GtkWidget* widget = GTK_WIDGET(item->data);
        if (widget == self) {
            continue;
        }
        if (gtk_widget_get_visible(widget) &&
            gtk_window_get_modal(GTK_WINDOW(widget))) {
            found = true;
            break;
        }
    }
    g_list_free(windows);
    return found;
}

bool input_is_grabbed() {
    GdkDisplay* display = gdk_display_get_default();
    if (!display) {
        return false;
    }
    GdkSeat* seat = gdk_display_get_default_seat(display);
    if (!seat) {
        return false;
    }
    GdkDevice* pointer = gdk_seat_get_pointer(seat);
    GdkDevice* keyboard = gdk_seat_get_keyboard(seat);
    if (pointer && gdk_display_device_is_grabbed(display, pointer)) {
        return true;
    }
    if (keyboard && gdk_display_device_is_grabbed(display, keyboard)) {
        return true;
    }
    return false;
}

// Auto-close popup panels when they lose focus, except while a modal dialog
// (message / password prompt) or an input grab (combo popup, menu, drag) is active.
// focus-out can be delivered while a window is still being mapped on some
// compositors (e.g. sway layer-shell), so only close after the window has
// actually received focus at least once.
constexpr guint FOCUS_CLOSE_DELAY_MS = 200;

void cancel_pending_close(GtkWidget* widget) {
    guint id = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(widget), "wu-close-source"));
    if (id != 0) {
        g_source_remove(id);
        g_object_set_data(G_OBJECT(widget), "wu-close-source", nullptr);
    }
}

gboolean close_if_unfocused(gpointer data) {
    GtkWidget* widget = GTK_WIDGET(data);
    g_object_set_data(G_OBJECT(widget), "wu-close-source", nullptr);
    if (gtk_window_is_active(GTK_WINDOW(widget))) {
        return G_SOURCE_REMOVE;
    }
    if (has_visible_modal_other_than(widget) || input_is_grabbed()) {
        return G_SOURCE_REMOVE;
    }
    debug_log("closing on focus loss");
    gtk_widget_destroy(widget);
    return G_SOURCE_REMOVE;
}

void on_destroy_cancel(GtkWidget* widget, gpointer) {
    cancel_pending_close(widget);
    auto* set = static_cast<BackdropSet*>(g_object_get_data(G_OBJECT(widget), "wu-backdrops"));
    if (set) {
        std::vector<GtkWidget*> windows = set->windows;
        set->windows.clear();
        g_object_set_data(G_OBJECT(widget), "wu-backdrops", nullptr);
        for (GtkWidget* backdrop : windows) {
            if (backdrop) {
                gtk_widget_destroy(backdrop);
            }
        }
    }
}

gboolean on_focus_in(GtkWidget* widget, GdkEventFocus*, gpointer) {
    debug_log("focus-in");
    cancel_pending_close(widget);
    g_object_set_data(G_OBJECT(widget), "wu-had-focus", GINT_TO_POINTER(1));
    return FALSE;
}

gboolean on_focus_out(GtkWidget* widget, GdkEventFocus*, gpointer) {
    debug_log("focus-out had_focus=%d modal=%d grab=%d",
              g_object_get_data(G_OBJECT(widget), "wu-had-focus") ? 1 : 0,
              has_visible_modal_other_than(widget) ? 1 : 0,
              input_is_grabbed() ? 1 : 0);
    if (!g_object_get_data(G_OBJECT(widget), "wu-had-focus")) {
        return FALSE;
    }
    if (has_visible_modal_other_than(widget) || input_is_grabbed()) {
        return FALSE;
    }
    if (GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(widget), "wu-close-source")) != 0) {
        return FALSE;
    }
    guint id = g_timeout_add(FOCUS_CLOSE_DELAY_MS, close_if_unfocused, widget);
    g_object_set_data(G_OBJECT(widget), "wu-close-source", GUINT_TO_POINTER(id));
    return FALSE;
}

const char* const kCss = R"CSS(
* {
    font-family: "Noto Sans CJK SC", "Noto Sans", "Sans", sans-serif;
    font-size: 13px;
}
window.wu-window {
    background-color: transparent;
    color: #e7eaf0;
}
.wu-root {
    background-color: #20242a;
    border: 1px solid #3a424f;
    border-radius: 10px;
    padding: 12px;
}
.wu-header {
    margin-bottom: 8px;
}
.wu-title {
    font-size: 15px;
    font-weight: 700;
    color: #f5f7fa;
}
.wu-subtitle {
    color: #9aa4b2;
    font-size: 11px;
}
.wu-close {
    background: transparent;
    border: none;
    box-shadow: none;
    color: #9aa4b2;
    font-size: 16px;
    padding: 2px 8px;
    min-height: 0;
    min-width: 0;
}
.wu-close:hover {
    color: #ffffff;
    background-color: #353c47;
    border-radius: 6px;
}
.wu-section {
    font-weight: 700;
    color: #cdd5e0;
    margin-top: 4px;
    margin-bottom: 4px;
}
.wu-card {
    background-color: #282e37;
    border: 1px solid #343c48;
    border-radius: 8px;
    padding: 10px;
}
.wu-muted {
    color: #9aa4b2;
}
.wu-small {
    font-size: 12px;
}
.wu-value {
    font-size: 15px;
    font-weight: 700;
    color: #f1f4f8;
}
.wu-accent {
    color: #6cb6ff;
}
.wu-ok {
    color: #7bd88f;
}
.wu-warn {
    color: #ffcc66;
}
.wu-error {
    color: #ff7b7b;
}
.wu-mono {
    font-family: "Ubuntu Mono", "DejaVu Sans Mono", "Noto Sans Mono", monospace;
    font-size: 12px;
}
button {
    background-image: none;
    background-color: #313844;
    color: #e7eaf0;
    border: 1px solid #3f4856;
    border-radius: 7px;
    padding: 5px 10px;
    box-shadow: none;
    text-shadow: none;
    -gtk-icon-shadow: none;
}
button:hover {
    background-color: #3b4452;
    border-color: #536072;
}
button:active {
    background-color: #2a303a;
}
button.wu-primary {
    background-color: #2f6feb;
    border-color: #2f6feb;
    color: #ffffff;
}
button.wu-primary:hover {
    background-color: #3d7bf5;
}
button.wu-danger {
    color: #ff9b9b;
    border-color: #6b3a3a;
    background-color: #3a2a2a;
}
button.wu-danger:hover {
    background-color: #4a3030;
}
button.wu-flat {
    background: transparent;
    border-color: transparent;
    color: #aab4c2;
    padding: 3px 6px;
}
button.wu-flat:hover {
    background-color: #353c47;
    color: #ffffff;
}
entry {
    background-color: #171b20;
    color: #e7eaf0;
    border: 1px solid #3f4856;
    border-radius: 7px;
    padding: 5px 8px;
    caret-color: #ffffff;
}
entry:focus {
    border-color: #4c9aff;
}
combobox button {
    padding: 4px 8px;
}
combobox box {
    background-color: #313844;
}
scale trough {
    background-color: #171b20;
    border-radius: 5px;
    min-height: 8px;
    border: none;
}
scale highlight {
    background-color: #4c9aff;
    border-radius: 5px;
}
scale slider {
    background-color: #ffffff;
    border: 2px solid #4c9aff;
    border-radius: 50%;
    min-width: 14px;
    min-height: 14px;
    margin: -4px;
}
switch {
    background-color: #171b20;
    border: 1px solid #3f4856;
    border-radius: 12px;
}
switch:checked {
    background-color: #2f6feb;
    border-color: #2f6feb;
}
switch slider {
    background-color: #ffffff;
    border-radius: 50%;
}
progressbar trough {
    background-color: #171b20;
    border-radius: 4px;
    min-height: 7px;
    border: none;
}
progressbar progress {
    background-color: #4c9aff;
    border-radius: 4px;
    min-height: 7px;
}
separator {
    background-color: #343c48;
    min-height: 1px;
}
checkbutton {
    color: #e7eaf0;
}
checkbutton check {
    background-color: #171b20;
    border: 1px solid #4b5564;
    border-radius: 4px;
    color: #ffffff;
}
checkbutton check:checked {
    background-color: #2f6feb;
    border-color: #2f6feb;
}
scrolledwindow {
    border: none;
    background-color: transparent;
}
scrolledwindow viewport {
    background-color: transparent;
}
list, listbox {
    background-color: transparent;
    color: #e7eaf0;
}
list row, listbox row {
    background-color: transparent;
    border: none;
}
.wu-device-list row {
    padding: 6px 4px;
    border-radius: 7px;
}
.wu-device-list row:hover {
    background-color: #303844;
}
calendar {
    background-color: #1a1e24;
    color: #e7eaf0;
    border: 1px solid #343c48;
    border-radius: 8px;
    padding: 4px;
}
calendar:selected {
    background-color: #2f6feb;
    color: #ffffff;
}
calendar header {
    background-color: transparent;
    border: none;
}
calendar button {
    background: transparent;
    border: none;
    padding: 3px 6px;
}
.wu-cal-weekday {
    font-size: 11px;
    color: #9aa4b2;
}
button.wu-cal-day {
    background: transparent;
    border: 1px solid transparent;
    border-radius: 5px;
    padding: 2px 0;
    min-height: 0;
    min-width: 0;
    box-shadow: none;
}
button.wu-cal-day:hover {
    background-color: #303844;
}
button.wu-cal-day.wu-cal-today {
    border-color: #4c9aff;
}
button.wu-cal-day.wu-cal-selected {
    background-color: #2f6feb;
    border-color: #2f6feb;
    color: #ffffff;
}
.wu-cal-dot {
    font-size: 9px;
    color: #6cb6ff;
    min-height: 8px;
}
.wu-cal-selected .wu-cal-dot {
    color: #ffffff;
}
.wu-cal-day-blank {
    font-size: 11px;
}
.wu-task-row {
    background-color: #242a33;
    border: 1px solid #323a46;
    border-radius: 8px;
    padding: 8px;
}
.wu-task-done {
    color: #7e8794;
}
.wu-pill {
    background-color: #313844;
    border-radius: 10px;
    padding: 1px 8px;
    color: #aab4c2;
    font-size: 11px;
}
.wu-selected {
    background-color: #2b3a52;
    border-color: #4c9aff;
}
treeview.view {
    background-color: transparent;
    color: #e7eaf0;
}
treeview.view:selected {
    background-color: #2f6feb;
    color: #ffffff;
}
)CSS";

}  // namespace

void load_css() {
    GdkScreen* screen = gdk_screen_get_default();
    if (!screen) {
        return;
    }
    GtkCssProvider* provider = gtk_css_provider_new();
    gtk_css_provider_load_from_data(provider, kCss, -1, nullptr);
    gtk_style_context_add_provider_for_screen(
        screen, GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);
}

void add_class(GtkWidget* widget, const char* css_class) {
    if (!widget || !css_class) {
        return;
    }
    gtk_style_context_add_class(gtk_widget_get_style_context(widget), css_class);
}

void remove_class(GtkWidget* widget, const char* css_class) {
    if (!widget || !css_class) {
        return;
    }
    gtk_style_context_remove_class(gtk_widget_get_style_context(widget), css_class);
}

GtkWidget* create_window(const std::string& title,
                         int width,
                         int height,
                         bool resizable,
                         int margin_right,
                         int margin_bottom) {
    load_css();
    GtkWidget* win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), title.c_str());
    gtk_window_set_default_size(GTK_WINDOW(win), width, height > 0 ? height : -1);
    gtk_widget_set_size_request(win, width, height > 0 ? height : -1);
    gtk_window_set_resizable(GTK_WINDOW(win), resizable ? TRUE : FALSE);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(win), TRUE);

    GdkScreen* screen = gtk_widget_get_screen(win);
    if (screen) {
        GdkVisual* rgba = gdk_screen_get_rgba_visual(screen);
        if (rgba) {
            gtk_widget_set_visual(win, rgba);
        }
    }
    gtk_widget_set_app_paintable(win, TRUE);
    bool layered = enable_layer_shell(GTK_WINDOW(win), margin_right, margin_bottom);
    add_class(win, "wu-window");
    gtk_widget_add_events(win, GDK_KEY_PRESS_MASK | GDK_FOCUS_CHANGE_MASK);
    g_signal_connect(win, "key-press-event", G_CALLBACK(on_key_press), nullptr);
    g_signal_connect(win, "focus-in-event", G_CALLBACK(on_focus_in), nullptr);
    g_signal_connect(win, "focus-out-event", G_CALLBACK(on_focus_out), nullptr);
    g_signal_connect(win, "destroy", G_CALLBACK(on_destroy_cancel), nullptr);
    if (layered) {
        create_backdrops(win);
    }
    return win;
}

GtkWidget* make_header(const std::string& title,
                       const std::string& subtitle,
                       GtkWidget* window,
                       GtkWidget* extra) {
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    add_class(box, "wu-header");
    GtkWidget* text_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
    GtkWidget* title_lbl = label(title, 0.0f, false, "wu-title");
    gtk_box_pack_start(GTK_BOX(text_box), title_lbl, FALSE, FALSE, 0);
    if (!subtitle.empty()) {
        GtkWidget* sub_lbl = label(subtitle, 0.0f, false, "wu-subtitle");
        gtk_label_set_ellipsize(GTK_LABEL(sub_lbl), PANGO_ELLIPSIZE_END);
        gtk_box_pack_start(GTK_BOX(text_box), sub_lbl, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(box), text_box, TRUE, TRUE, 0);
    if (extra) {
        gtk_box_pack_start(GTK_BOX(box), extra, FALSE, FALSE, 0);
    }
    if (window) {
        GtkWidget* close_btn = gtk_button_new_with_label("✕");
        gtk_button_set_relief(GTK_BUTTON(close_btn), GTK_RELIEF_NONE);
        add_class(close_btn, "wu-close");
        gtk_widget_set_tooltip_text(close_btn, tr("Close (Esc)").c_str());
        g_signal_connect_swapped(close_btn, "clicked", G_CALLBACK(gtk_widget_destroy), window);
        gtk_box_pack_start(GTK_BOX(box), close_btn, FALSE, FALSE, 0);
    }
    return box;
}

GtkWidget* card(int spacing, const char* css_class) {
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, spacing);
    add_class(box, "wu-card");
    if (css_class) {
        add_class(box, css_class);
    }
    return box;
}

GtkWidget* label(const std::string& text,
                 float xalign,
                 bool wrap,
                 const char* css_class) {
    GtkWidget* lbl = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(lbl), xalign);
    if (wrap) {
        gtk_label_set_line_wrap(GTK_LABEL(lbl), TRUE);
        gtk_label_set_line_wrap_mode(GTK_LABEL(lbl), PANGO_WRAP_WORD_CHAR);
    }
    if (css_class) {
        std::string classes(css_class);
        size_t start = 0;
        while (start < classes.size()) {
            size_t end = classes.find(' ', start);
            if (end == std::string::npos) {
                end = classes.size();
            }
            if (end > start) {
                add_class(lbl, classes.substr(start, end - start).c_str());
            }
            start = end + 1;
        }
    }
    return lbl;
}

GtkWidget* section_title(const std::string& text) {
    return label(text, 0.0f, false, "wu-section");
}

GtkWidget* scrolled(GtkWidget* child, int min_height) {
    GtkWidget* sw = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw),
                                   GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(sw), min_height);
    gtk_container_add(GTK_CONTAINER(sw), child);
    return sw;
}

GtkWidget* button(const std::string& text) {
    return gtk_button_new_with_label(text.c_str());
}

void clear_box(GtkWidget* container) {
    GList* children = gtk_container_get_children(GTK_CONTAINER(container));
    for (GList* item = children; item != nullptr; item = item->next) {
        gtk_widget_destroy(GTK_WIDGET(item->data));
    }
    g_list_free(children);
}

void sink_backdrop_for(GtkWidget* window) {
    if (!window) {
        return;
    }
    auto* set = static_cast<BackdropSet*>(g_object_get_data(G_OBJECT(window), "wu-backdrops"));
    if (set) {
        auto& api = layer_shell();
        if (api.handle && api.is_supported()) {
            api.set_keyboard_mode(GTK_WINDOW(window), KEYBOARD_NONE);
        }
        for (GtkWidget* backdrop : set->windows) {
            if (backdrop) {
                gtk_widget_hide(backdrop);
            }
        }
    }
}

void restore_backdrop_for(GtkWidget* window) {
    if (!window) {
        return;
    }
    auto* set = static_cast<BackdropSet*>(g_object_get_data(G_OBJECT(window), "wu-backdrops"));
    if (set) {
        auto& api = layer_shell();
        if (api.handle && api.is_supported()) {
            api.set_keyboard_mode(GTK_WINDOW(window), KEYBOARD_EXCLUSIVE);
        }
        for (GtkWidget* backdrop : set->windows) {
            if (backdrop) {
                gtk_widget_show(backdrop);
            }
        }
        gtk_window_present(GTK_WINDOW(window));
    }
}

void suspend_backdrop(GtkWidget* owner) {
    if (owner) {
        sink_backdrop_for(gtk_widget_get_toplevel(owner));
    }
}

void resume_backdrop(GtkWidget* owner) {
    if (owner) {
        restore_backdrop_for(gtk_widget_get_toplevel(owner));
    }
}

void show_message(GtkWidget* parent,
                  const std::string& title,
                  const std::string& text,
                  bool error) {
    GtkWidget* owner = parent ? gtk_widget_get_toplevel(parent) : nullptr;
    sink_backdrop_for(owner);
    GtkWidget* dlg = gtk_message_dialog_new(
        owner ? GTK_WINDOW(owner) : nullptr,
        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        error ? GTK_MESSAGE_ERROR : GTK_MESSAGE_INFO,
        GTK_BUTTONS_OK,
        "%s",
        title.c_str());
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s", text.c_str());
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
    restore_backdrop_for(owner);
}

}  // namespace wu::ui
