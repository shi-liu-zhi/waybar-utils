// GTK3 UI helpers and shared theme.
#pragma once

#include <gtk/gtk.h>

#include <string>

namespace wu::ui {

void load_css();

GtkWidget* create_window(const std::string& title,
                         int width = 360,
                         int height = -1,
                         bool resizable = false,
                         int margin_right = 10,
                         int margin_bottom = 38);

GtkWidget* make_header(const std::string& title,
                       const std::string& subtitle,
                       GtkWidget* window,
                       GtkWidget* extra = nullptr);

GtkWidget* card(int spacing = 8, const char* css_class = nullptr);
GtkWidget* label(const std::string& text,
                 float xalign = 0.0f,
                 bool wrap = false,
                 const char* css_class = nullptr);
GtkWidget* section_title(const std::string& text);
GtkWidget* scrolled(GtkWidget* child, int min_height = 120);
GtkWidget* button(const std::string& text);

void clear_box(GtkWidget* container);
void add_class(GtkWidget* widget, const char* css_class);
void remove_class(GtkWidget* widget, const char* css_class);
void show_message(GtkWidget* parent,
                  const std::string& title,
                  const std::string& text,
                  bool error = false);

// Temporarily hide/restore the fullscreen click-catching backdrop while a modal
// dialog is open. `owner` may be any widget inside the popup window.
void suspend_backdrop(GtkWidget* owner);
void resume_backdrop(GtkWidget* owner);

template <typename Fn>
void connect(gpointer instance, const char* signal, Fn fn, gpointer data) {
    g_signal_connect(instance, signal, reinterpret_cast<GCallback>(fn), data);
}

}  // namespace wu::ui
