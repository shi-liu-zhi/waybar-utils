// Calendar + Obsidian Tasks todo popup.
#include <gtk/gtk.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "i18n.hpp"
#include "panels.hpp"
#include "ui.hpp"
#include "util.hpp"

namespace wu {

namespace {

namespace fs = std::filesystem;

const std::string kCalEmoji = "📅";
const std::string kSpiralEmoji = "🗓";
const std::string kCheckEmoji = "✅";
const std::string kVariationSelector = "\xEF\xB8\x8F";

const std::regex& task_re() {
    static const std::regex re(R"(^(\s*)([-*+])\s+\[( |x|X)\](?:\s+(.*))?$)");
    return re;
}

const std::regex& due_re() {
    static const std::regex re("(?:" + kCalEmoji + "|" + kSpiralEmoji + ")(?:" +
                               kVariationSelector + ")?\\s*(\\d{4}-\\d{2}-\\d{2})");
    return re;
}

const std::regex& done_re() {
    static const std::regex re("\\s*" + kCheckEmoji + "(?:" + kVariationSelector +
                               ")?\\s*\\d{4}-\\d{2}-\\d{2}");
    return re;
}

const std::regex& done_check_re() {
    static const std::regex re(kCheckEmoji + "(?:" + kVariationSelector +
                               ")?\\s*\\d{4}-\\d{2}-\\d{2}");
    return re;
}

bool valid_iso_date(const std::string& text) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
        return false;
    }
    for (size_t i = 0; i < text.size(); ++i) {
        if (i == 4 || i == 7) continue;
        if (text[i] < '0' || text[i] > '9') return false;
    }
    int year = 0, month = 0, day = 0;
    if (std::sscanf(text.c_str(), "%4d-%2d-%2d", &year, &month, &day) != 3) {
        return false;
    }
    if (month < 1 || month > 12 || day < 1) {
        return false;
    }
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int max_day = days[month - 1];
    bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
    if (month == 2 && leap) max_day = 29;
    return day <= max_day;
}

std::string format_iso(int year, int month, int day) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", year, month, day);
    return buf;
}

struct SimpleDate {
    int y = 0;
    int m = 0;
    int d = 0;
};

SimpleDate today_date() {
    std::time_t now = std::time(nullptr);
    struct tm tmv {};
    localtime_r(&now, &tmv);
    return {tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday};
}

std::string today_iso() {
    SimpleDate today = today_date();
    return format_iso(today.y, today.m, today.d);
}

int days_in_month(int year, int month) {
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) {
        return 30;
    }
    int max_day = days[month - 1];
    bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
    if (month == 2 && leap) {
        max_day = 29;
    }
    return max_day;
}

// Days since 1970-01-01 (Howard Hinnant's civil calendar algorithm).
long days_from_civil(int y, unsigned m, unsigned d) {
    y -= m <= 2 ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<long>(era) * 146097L + static_cast<long>(doe) - 719468L;
}

int weekday_monday(int y, int m, int d) {
    long days = days_from_civil(y, static_cast<unsigned>(m), static_cast<unsigned>(d));
    long wd = (days + 3) % 7;  // 1970-01-01 was Thursday (Monday = 0).
    if (wd < 0) {
        wd += 7;
    }
    return static_cast<int>(wd);
}

bool parse_iso_to_date(const std::string& text, SimpleDate& out) {
    if (!valid_iso_date(text)) {
        return false;
    }
    return std::sscanf(text.c_str(), "%4d-%2d-%2d", &out.y, &out.m, &out.d) == 3;
}

std::string collapse_ws(const std::string& text) {
    std::istringstream iss(text);
    std::string token;
    std::string out;
    bool first = true;
    while (iss >> token) {
        if (!first) out += " ";
        out += token;
        first = false;
    }
    return out;
}

struct Task {
    fs::path file;
    int line_no = 0;
    std::string indent;
    std::string bullet;
    bool checked = false;
    std::string body;
    std::string due;  // ISO date or empty
    std::string raw;  // exact original line content without line ending

    std::string display_body() const {
        std::string text = std::regex_replace(body, due_re(), "");
        text = std::regex_replace(text, done_re(), "");
        return collapse_ws(text);
    }
};

std::vector<std::pair<long, long>> build_marked_ranges(const std::vector<Task>& tasks,
                                                       const SimpleDate& today) {
    std::vector<std::pair<long, long>> ranges;
    long today_day = days_from_civil(today.y, static_cast<unsigned>(today.m),
                                     static_cast<unsigned>(today.d));
    for (const auto& task : tasks) {
        if (task.checked || task.due.empty()) {
            continue;
        }
        SimpleDate due;
        if (!parse_iso_to_date(task.due, due)) {
            continue;
        }
        long due_day = days_from_civil(due.y, static_cast<unsigned>(due.m),
                                       static_cast<unsigned>(due.d));
        if (due_day >= today_day) {
            ranges.emplace_back(today_day, due_day);
        } else {
            ranges.emplace_back(due_day, due_day);
            ranges.emplace_back(today_day, today_day);
        }
    }
    return ranges;
}

bool day_is_marked(const std::vector<std::pair<long, long>>& ranges, long day) {
    for (const auto& range : ranges) {
        if (day >= range.first && day <= range.second) {
            return true;
        }
    }
    return false;
}

std::optional<Task> parse_task_line(const std::string& content, const fs::path& file, int line_no) {
    std::smatch match;
    if (!std::regex_match(content, match, task_re())) {
        return std::nullopt;
    }
    Task task;
    task.file = file;
    task.line_no = line_no;
    task.indent = match[1].str();
    task.bullet = match[2].str();
    task.checked = match[3].str() != " ";
    task.body = match[4].matched ? match[4].str() : "";
    task.raw = content;
    std::smatch dm;
    if (std::regex_search(task.body, dm, due_re())) {
        std::string candidate = dm[1].str();
        if (valid_iso_date(candidate)) {
            task.due = candidate;
        }
    }
    return task;
}

void walk_markdown(const fs::path& dir, std::vector<fs::path>& out) {
    static const std::vector<std::string> skip_dirs = {
        ".obsidian", ".trash", ".git", "node_modules", ".hg", ".svn"};
    std::error_code ec;
    std::vector<fs::directory_entry> entries;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        entries.push_back(*it);
    }
    std::sort(entries.begin(), entries.end(), [](const fs::directory_entry& a,
                                                 const fs::directory_entry& b) {
        return a.path().filename().string() < b.path().filename().string();
    });
    for (const auto& entry : entries) {
        std::string name = entry.path().filename().string();
        std::error_code type_ec;
        bool is_dir = entry.is_directory(type_ec);
        if (is_dir) {
            if (name.empty() || name[0] == '.' ||
                std::find(skip_dirs.begin(), skip_dirs.end(), name) != skip_dirs.end()) {
                continue;
            }
            if (entry.is_symlink(type_ec)) {
                continue;
            }
            walk_markdown(entry.path(), out);
        } else {
            std::string lower = to_lower(name);
            if (lower.size() >= 3 && lower.compare(lower.size() - 3, 3, ".md") == 0) {
                out.push_back(entry.path());
            }
        }
    }
}

std::vector<Task> scan_vault(const fs::path& vault) {
    std::vector<Task> tasks;
    std::error_code ec;
    if (!fs::is_directory(vault, ec)) {
        return tasks;
    }
    std::vector<fs::path> files;
    walk_markdown(vault, files);
    for (const auto& path : files) {
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            continue;
        }
        std::string line;
        int line_no = 0;
        while (std::getline(in, line)) {
            std::string content = line;
            if (!content.empty() && content.back() == '\r') {
                content.pop_back();
            }
            if (auto task = parse_task_line(content, path, line_no)) {
                tasks.push_back(std::move(*task));
            }
            ++line_no;
        }
    }
    return tasks;
}

fs::path expand_tilde(const std::string& raw) {
    if (raw == "~") {
        return home_dir();
    }
    if (raw.size() >= 2 && raw[0] == '~' && raw[1] == '/') {
        return home_dir() / raw.substr(2);
    }
    return fs::path(raw);
}

std::optional<fs::path> discover_vault() {
    Json config = load_config();
    if (const Json* configured = config.get("obsidian_vault")) {
        std::string value = configured->as_string("");
        if (!value.empty()) {
            fs::path path = expand_tilde(value);
            std::error_code ec;
            if (fs::is_directory(path, ec)) {
                return path;
            }
        }
    }
    const char* env = std::getenv("OBSIDIAN_VAULT");
    if (env && *env) {
        fs::path path = expand_tilde(env);
        std::error_code ec;
        if (fs::is_directory(path, ec)) {
            return path;
        }
    }
    fs::path obsidian_json = home_dir() / ".config" / "obsidian" / "obsidian.json";
    if (auto text = read_text_file(obsidian_json)) {
        auto parsed = parse_json(*text);
        if (parsed && parsed->type == Json::Type::Object) {
            const Json* vaults = parsed->get("vaults");
            if (vaults && vaults->type == Json::Type::Object) {
                struct Entry {
                    double ts = 0.0;
                    fs::path path;
                };
                std::vector<Entry> entries;
                for (const auto& item : vaults->object) {
                    if (item.second.type != Json::Type::Object) continue;
                    const Json* path_val = item.second.get("path");
                    if (!path_val || path_val->type != Json::Type::String) continue;
                    double ts = 0.0;
                    if (const Json* ts_val = item.second.get("ts")) {
                        ts = ts_val->as_number(0.0);
                    }
                    entries.push_back({ts, fs::path(path_val->string)});
                }
                std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
                    return a.ts > b.ts;
                });
                for (const auto& entry : entries) {
                    std::error_code ec;
                    if (fs::is_directory(entry.path, ec)) {
                        return entry.path;
                    }
                }
            }
        }
    }
    return std::nullopt;
}

std::string relative_to_vault(const std::optional<fs::path>& vault, const fs::path& path) {
    if (!vault) {
        return path.string();
    }
    std::error_code ec;
    fs::path rel = fs::relative(path, *vault, ec);
    if (!ec && !rel.empty()) {
        return rel.string();
    }
    return path.string();
}

std::vector<std::string> split_lines_keep_ending(const std::string& text) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start < text.size()) {
        size_t nl = text.find('\n', start);
        if (nl == std::string::npos) {
            lines.push_back(text.substr(start));
            break;
        }
        lines.push_back(text.substr(start, nl - start + 1));
        start = nl + 1;
    }
    return lines;
}

void modify_line(const fs::path& path,
                 int line_no,
                 const std::string& expected_content,
                 const std::function<std::optional<std::string>(const std::string&)>& transform) {
    auto text_opt = read_text_file(path);
    if (!text_opt) {
        throw std::runtime_error("cannot read " + path.string());
    }
    auto lines = split_lines_keep_ending(*text_opt);
    if (line_no < 0 || line_no >= static_cast<int>(lines.size())) {
        throw std::runtime_error(tr("Task position changed, please refresh and try again"));
    }
    std::string& raw = lines[static_cast<size_t>(line_no)];
    size_t content_len = raw.size();
    while (content_len > 0 && (raw[content_len - 1] == '\n' || raw[content_len - 1] == '\r')) {
        --content_len;
    }
    std::string content = raw.substr(0, content_len);
    if (content != expected_content) {
        throw std::runtime_error(tr("Task position changed, please refresh and try again"));
    }
    std::string ending = raw.substr(content_len);
    if (ending.empty()) {
        ending = "\n";
    }
    auto new_content = transform(content);
    if (!new_content) {
        lines.erase(lines.begin() + line_no);
    } else {
        lines[static_cast<size_t>(line_no)] = *new_content + ending;
    }

    struct stat st {};
    bool have_stat = stat(path.c_str(), &st) == 0;

    fs::path dir = path.parent_path();
    std::string tmpl = (dir / ".wu-edit-XXXXXX").string();
    std::vector<char> tmpl_buf(tmpl.begin(), tmpl.end());
    tmpl_buf.push_back('\0');
    int fd = mkstemp(tmpl_buf.data());
    if (fd < 0) {
        throw std::runtime_error(std::strerror(errno));
    }
    std::string tmp_path(tmpl_buf.data());
    auto fail = [&](const std::string& message) {
        close(fd);
        unlink(tmp_path.c_str());
        throw std::runtime_error(message);
    };
    if (have_stat) {
        fchmod(fd, st.st_mode & 07777);
    }
    std::string output;
    for (const auto& line : lines) {
        output += line;
    }
    size_t written = 0;
    while (written < output.size()) {
        ssize_t n = write(fd, output.data() + written, output.size() - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            fail(std::strerror(errno));
        }
        written += static_cast<size_t>(n);
    }
    if (close(fd) != 0) {
        unlink(tmp_path.c_str());
        throw std::runtime_error(std::strerror(errno));
    }
    if (rename(tmp_path.c_str(), path.c_str()) != 0) {
        unlink(tmp_path.c_str());
        throw std::runtime_error(std::strerror(errno));
    }
}

std::string toggle_task_line(const std::string& content, const std::string& today) {
    std::smatch match;
    if (!std::regex_match(content, match, task_re())) {
        return content;
    }
    std::string indent = match[1].str();
    std::string bullet = match[2].str();
    std::string mark = match[3].str();
    std::string body = match[4].matched ? match[4].str() : "";
    if (to_lower(mark) == "x") {
        body = rtrim(std::regex_replace(body, done_re(), ""));
        return indent + bullet + " [ ]" + (body.empty() ? "" : " " + body);
    }
    if (!std::regex_search(body, done_check_re())) {
        body = trim(rtrim(body) + " " + kCheckEmoji + " " + today);
    }
    return indent + bullet + " [x]" + (body.empty() ? "" : " " + body);
}

void append_task(const fs::path& path, const std::string& text, const std::string& due) {
    std::string body = trim(text);
    if (body.empty()) {
        return;
    }
    std::string line = "- [ ] " + body;
    if (!due.empty()) {
        line += " " + kCalEmoji + " " + due;
    }
    bool needs_newline = false;
    {
        std::ifstream in(path, std::ios::binary);
        if (in) {
            in.seekg(0, std::ios::end);
            std::streamoff size = in.tellg();
            if (size > 0) {
                in.seekg(-1, std::ios::end);
                char last = 0;
                if (in.get(last)) {
                    needs_newline = last != '\n' && last != '\r';
                }
            }
        }
    }
    std::error_code ec;
    if (!path.parent_path().empty()) {
        fs::create_directories(path.parent_path(), ec);
    }
    std::ofstream out(path, std::ios::binary | std::ios::app);
    if (!out) {
        throw std::runtime_error(std::strerror(errno));
    }
    if (needs_newline) {
        out << "\n";
    }
    out << line << "\n";
    if (!out) {
        throw std::runtime_error(std::strerror(errno));
    }
}

// ---------- UI ----------

struct CalendarState {
    std::optional<fs::path> vault;
    std::vector<Task> tasks;
    std::vector<std::string> vault_history;
    std::string pending_vault;
    guint pending_vault_id = 0;
    bool updating = false;
    int sel_year = 0;
    int sel_month = 0;
    int sel_day = 0;
    int view_year = 0;
    int view_month = 0;

    GtkWidget* win = nullptr;
    GtkWidget* vault_combo = nullptr;
    GtkWidget* add_hint = nullptr;
    GtkWidget* month_label = nullptr;
    GtkWidget* calendar_grid = nullptr;
    GtkWidget* date_label = nullptr;
    GtkWidget* day_count_label = nullptr;
    GtkWidget* only_date_check = nullptr;
    GtkWidget* show_done_check = nullptr;
    GtkWidget* total_label = nullptr;
    GtkWidget* new_entry = nullptr;
    GtkWidget* due_check = nullptr;
    GtkWidget* listbox = nullptr;
    GtkWidget* status_label = nullptr;
};

std::string selected_date(CalendarState* st) {
    return format_iso(st->sel_year, st->sel_month, st->sel_day);
}

std::vector<std::string> load_vault_history(const Json& config) {
    std::vector<std::string> history;
    const Json* arr = config.get("vault_history");
    if (arr && arr->type == Json::Type::Array) {
        for (const auto& item : arr->array) {
            if (item.type != Json::Type::String) {
                continue;
            }
            std::string path = trim(item.string);
            if (path.empty()) {
                continue;
            }
            if (std::find(history.begin(), history.end(), path) == history.end()) {
                history.push_back(path);
            }
        }
    }
    return history;
}

void remember_vault(CalendarState* st, const std::string& path) {
    st->vault_history.erase(
        std::remove(st->vault_history.begin(), st->vault_history.end(), path),
        st->vault_history.end());
    st->vault_history.insert(st->vault_history.begin(), path);
    if (st->vault_history.size() > 10) {
        st->vault_history.resize(10);
    }
}

void save_vault_config(CalendarState* st) {
    Json config = load_config();
    if (config.type != Json::Type::Object) {
        config = Json{};
        config.type = Json::Type::Object;
    }
    Json vault_val;
    vault_val.type = Json::Type::String;
    vault_val.string = st->vault ? st->vault->string() : "";
    config.object["obsidian_vault"] = vault_val;
    Json arr;
    arr.type = Json::Type::Array;
    for (const auto& item : st->vault_history) {
        Json entry;
        entry.type = Json::Type::String;
        entry.string = item;
        arr.array.push_back(std::move(entry));
    }
    config.object["vault_history"] = arr;
    save_config(config);
}

void update_vault_label(CalendarState* st) {
    st->updating = true;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(st->vault_combo));
    for (const auto& item : st->vault_history) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(st->vault_combo), item.c_str());
    }
    GtkWidget* entry = gtk_bin_get_child(GTK_BIN(st->vault_combo));
    if (!st->vault) {
        gtk_entry_set_text(GTK_ENTRY(entry), "");
        gtk_widget_set_tooltip_text(
            st->vault_combo,
            tr("Type a Vault path and press Enter, or pick one from history").c_str());
        gtk_label_set_text(
            GTK_LABEL(st->add_hint),
            tr("Please enter a Vault path above or pick one from history; new tasks are written to Tasks.md in the Vault root by default.")
                .c_str());
    } else {
        std::string path = st->vault->string();
        gtk_entry_set_text(GTK_ENTRY(entry), path.c_str());
        gtk_widget_set_tooltip_text(st->vault_combo, path.c_str());
        gtk_label_set_text(
            GTK_LABEL(st->add_hint),
            fmt(tr("New tasks will be written to {}"), (*st->vault / "Tasks.md").string()).c_str());
    }
    st->updating = false;
}

void refresh_view(CalendarState* st);

void reload_all(CalendarState* st) {
    update_vault_label(st);
    if (st->vault) {
        st->tasks = scan_vault(*st->vault);
    } else {
        st->tasks.clear();
    }
    refresh_view(st);
}

struct TaskData {
    CalendarState* st = nullptr;
    Task task;
};

void free_task_data(gpointer data, GClosure*) {
    delete static_cast<TaskData*>(data);
}

GtkWidget* placeholder(const std::string& text) {
    GtkWidget* lbl = ui::label(text, 0.0f, true, "wu-muted");
    gtk_widget_set_margin_top(lbl, 20);
    gtk_widget_set_margin_bottom(lbl, 20);
    gtk_widget_set_halign(lbl, GTK_ALIGN_CENTER);
    return lbl;
}

void on_toggle_task(GtkToggleButton* check, gpointer data) {
    auto* td = static_cast<TaskData*>(data);
    CalendarState* st = td->st;
    if (st->updating) {
        return;
    }
    st->updating = true;
    try {
        bool new_checked = gtk_toggle_button_get_active(check) != FALSE;
        if (new_checked != td->task.checked) {
            std::string today = today_iso();
            modify_line(td->task.file, td->task.line_no, td->task.raw,
                        [&](const std::string& line) -> std::optional<std::string> {
                            return toggle_task_line(line, today);
                        });
        }
    } catch (const std::exception& exc) {
        ui::show_message(st->win, tr("Failed to modify task"), exc.what(), true);
    }
    st->updating = false;
    reload_all(st);
}

struct EditRowData {
    CalendarState* st = nullptr;
    Task task;
    GtkWidget* body_box = nullptr;
    GtkWidget* body_lbl = nullptr;
    GtkWidget* edit_btn = nullptr;
    GtkWidget* del_btn = nullptr;
    GtkWidget* edit_box = nullptr;
    GtkWidget* entry = nullptr;
    bool editing = false;
};

void free_edit_row_data(gpointer data, GClosure*) {
    delete static_cast<EditRowData*>(data);
}

void on_edit_task(GtkButton*, gpointer data);
void on_delete_task(GtkButton*, gpointer data);

GtkWidget* make_task_row(CalendarState* st, const Task& task) {
    GtkWidget* row = gtk_list_box_row_new();
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
    gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
    GtkWidget* outer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    ui::add_class(outer, "wu-task-row");

    GtkWidget* check = gtk_check_button_new();
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(check), task.checked ? TRUE : FALSE);
    gtk_widget_set_valign(check, GTK_ALIGN_START);
    auto* check_data = new TaskData{st, task};
    g_signal_connect_data(check, "toggled", G_CALLBACK(on_toggle_task), check_data,
                          free_task_data, static_cast<GConnectFlags>(0));
    gtk_box_pack_start(GTK_BOX(outer), check, FALSE, FALSE, 0);

    GtkWidget* body_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    GtkWidget* body_lbl = ui::label("", 0.0f, true, nullptr);
    gtk_label_set_line_wrap_mode(GTK_LABEL(body_lbl), PANGO_WRAP_WORD_CHAR);
    std::string display = task.display_body();
    if (display.empty()) {
        display = tr("(no content)");
    }
    if (task.checked) {
        gchar* escaped = g_markup_escape_text(display.c_str(), -1);
        std::string markup = std::string("<s>") + (escaped ? escaped : "") + "</s>";
        if (escaped) g_free(escaped);
        gtk_label_set_markup(GTK_LABEL(body_lbl), markup.c_str());
        ui::add_class(body_lbl, "wu-task-done");
    } else {
        gtk_label_set_text(GTK_LABEL(body_lbl), display.c_str());
    }
    gtk_box_pack_start(GTK_BOX(body_box), body_lbl, FALSE, FALSE, 0);

    GtkWidget* meta = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    if (!task.due.empty()) {
        gtk_box_pack_start(
            GTK_BOX(meta),
            ui::label(kCalEmoji + " " + task.due, 0.0f, false, "wu-small wu-accent"),
            FALSE, FALSE, 0);
    }
    gtk_box_pack_start(
        GTK_BOX(meta),
        ui::label(relative_to_vault(st->vault, task.file), 0.0f, false, "wu-small wu-muted"),
        FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(body_box), meta, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(outer), body_box, TRUE, TRUE, 0);

    GtkWidget* edit_btn = ui::button(tr("Edit"));
    ui::add_class(edit_btn, "wu-flat");
    gtk_widget_set_valign(edit_btn, GTK_ALIGN_START);
    GtkWidget* del_btn = ui::button(tr("Delete"));
    ui::add_class(del_btn, "wu-flat");
    gtk_widget_set_valign(del_btn, GTK_ALIGN_START);
    auto* edit_data = new EditRowData();
    edit_data->st = st;
    edit_data->task = task;
    edit_data->body_box = body_box;
    edit_data->body_lbl = body_lbl;
    edit_data->edit_btn = edit_btn;
    edit_data->del_btn = del_btn;
    g_signal_connect_data(edit_btn, "clicked", G_CALLBACK(on_edit_task), edit_data,
                          free_edit_row_data, static_cast<GConnectFlags>(0));
    auto* del_data = new TaskData{st, task};
    g_signal_connect_data(del_btn, "clicked", G_CALLBACK(on_delete_task), del_data,
                          free_task_data, static_cast<GConnectFlags>(0));
    gtk_box_pack_end(GTK_BOX(outer), edit_btn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(outer), del_btn, FALSE, FALSE, 0);

    gtk_container_add(GTK_CONTAINER(row), outer);
    return row;
}

struct DayClickData {
    CalendarState* st = nullptr;
    int y = 0;
    int m = 0;
    int d = 0;
};

void free_day_click_data(gpointer data, GClosure*) {
    delete static_cast<DayClickData*>(data);
}

void on_day_clicked(GtkButton*, gpointer data) {
    auto* d = static_cast<DayClickData*>(data);
    d->st->sel_year = d->y;
    d->st->sel_month = d->m;
    d->st->sel_day = d->d;
    refresh_view(d->st);
}

void on_prev_month(GtkButton*, gpointer data) {
    CalendarState* st = static_cast<CalendarState*>(data);
    if (--st->view_month < 1) {
        st->view_month = 12;
        --st->view_year;
    }
    st->sel_year = st->view_year;
    st->sel_month = st->view_month;
    st->sel_day = std::min(st->sel_day, days_in_month(st->sel_year, st->sel_month));
    refresh_view(st);
}

void on_next_month(GtkButton*, gpointer data) {
    CalendarState* st = static_cast<CalendarState*>(data);
    if (++st->view_month > 12) {
        st->view_month = 1;
        ++st->view_year;
    }
    st->sel_year = st->view_year;
    st->sel_month = st->view_month;
    st->sel_day = std::min(st->sel_day, days_in_month(st->sel_year, st->sel_month));
    refresh_view(st);
}

void update_calendar_grid(CalendarState* st) {
    if (!st->calendar_grid) {
        return;
    }
    SimpleDate today = today_date();
    auto ranges = build_marked_ranges(st->tasks, today);

    st->updating = true;
    ui::clear_box(st->calendar_grid);
    static const char* weekdays[] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
    for (int i = 0; i < 7; ++i) {
        GtkWidget* lbl = ui::label(tr(weekdays[i]), 0.5f, false, "wu-cal-weekday");
        gtk_widget_set_halign(lbl, GTK_ALIGN_CENTER);
        gtk_grid_attach(GTK_GRID(st->calendar_grid), lbl, i, 0, 1, 1);
    }
    if (st->month_label) {
        std::string month_text = format_iso(st->view_year, st->view_month, 1).substr(0, 7);
        gtk_label_set_text(GTK_LABEL(st->month_label), month_text.c_str());
    }
    int first_weekday = weekday_monday(st->view_year, st->view_month, 1);
    int dim = days_in_month(st->view_year, st->view_month);
    for (int cell = 0; cell < 42; ++cell) {
        int row = 1 + cell / 7;
        int col = cell % 7;
        int day = cell - first_weekday + 1;
        if (day < 1 || day > dim) {
            GtkWidget* blank = ui::label(" ", 0.5f, false, "wu-cal-day-blank");
            gtk_widget_set_hexpand(blank, TRUE);
            gtk_widget_set_vexpand(blank, TRUE);
            gtk_grid_attach(GTK_GRID(st->calendar_grid), blank, col, row, 1, 1);
            continue;
        }
        long serial = days_from_civil(st->view_year, static_cast<unsigned>(st->view_month),
                                      static_cast<unsigned>(day));
        bool marked = day_is_marked(ranges, serial);
        bool selected = (st->view_year == st->sel_year && st->view_month == st->sel_month &&
                         day == st->sel_day);
        bool is_today = (st->view_year == today.y && st->view_month == today.m &&
                         day == today.d);

        GtkWidget* btn = gtk_button_new();
        gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
        ui::add_class(btn, "wu-cal-day");
        if (selected) {
            ui::add_class(btn, "wu-cal-selected");
        }
        if (is_today) {
            ui::add_class(btn, "wu-cal-today");
        }
        gtk_widget_set_hexpand(btn, TRUE);
        gtk_widget_set_vexpand(btn, TRUE);
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        GtkWidget* num = ui::label(std::to_string(day), 0.5f, false, nullptr);
        gtk_widget_set_halign(num, GTK_ALIGN_CENTER);
        gtk_box_pack_start(GTK_BOX(box), num, FALSE, FALSE, 0);
        GtkWidget* dot = ui::label(marked ? "●" : " ", 0.5f, false, "wu-cal-dot");
        gtk_widget_set_halign(dot, GTK_ALIGN_CENTER);
        gtk_box_pack_start(GTK_BOX(box), dot, FALSE, FALSE, 0);
        gtk_container_add(GTK_CONTAINER(btn), box);
        auto* click_data = new DayClickData{st, st->view_year, st->view_month, day};
        g_signal_connect_data(btn, "clicked", G_CALLBACK(on_day_clicked), click_data,
                              free_day_click_data, static_cast<GConnectFlags>(0));
        gtk_grid_attach(GTK_GRID(st->calendar_grid), btn, col, row, 1, 1);
    }
    st->updating = false;
    gtk_widget_show_all(st->calendar_grid);
}

void refresh_view(CalendarState* st) {
    update_calendar_grid(st);
    std::string sel = selected_date(st);
    gtk_label_set_text(GTK_LABEL(st->date_label), sel.c_str());
    size_t all_count = st->tasks.size();
    gtk_label_set_text(
        GTK_LABEL(st->total_label),
        fmt(tr("{} tasks in Vault"), all_count).c_str());
    size_t day_count = 0;
    for (const auto& task : st->tasks) {
        if (task.due == sel) {
            ++day_count;
        }
    }
    gtk_label_set_text(GTK_LABEL(st->day_count_label),
                       fmt(tr("{} due on this date"), day_count).c_str());

    bool only_date =
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(st->only_date_check)) != FALSE;
    bool show_done =
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(st->show_done_check)) != FALSE;

    std::vector<Task> filtered;
    for (const auto& task : st->tasks) {
        if (!show_done && task.checked) {
            continue;
        }
        if (only_date && task.due != sel) {
            continue;
        }
        filtered.push_back(task);
    }
    std::sort(filtered.begin(), filtered.end(), [](const Task& a, const Task& b) {
        if (a.checked != b.checked) {
            return !a.checked;
        }
        if (a.file != b.file) {
            return a.file.string() < b.file.string();
        }
        return a.line_no < b.line_no;
    });

    ui::clear_box(st->listbox);
    if (!st->vault) {
        gtk_container_add(
            GTK_CONTAINER(st->listbox),
            placeholder(tr("Please enter a Vault path above to load tasks")));
    } else if (filtered.empty()) {
        if (only_date) {
            gtk_container_add(GTK_CONTAINER(st->listbox),
                              placeholder(tr("No tasks due on this date")));
        } else {
            gtk_container_add(GTK_CONTAINER(st->listbox),
                              placeholder(tr("No tasks match the current filter")));
        }
    } else {
        for (const auto& task : filtered) {
            GtkWidget* row = make_task_row(st, task);
            gtk_container_add(GTK_CONTAINER(st->listbox), row);
        }
    }
    gtk_label_set_text(
        GTK_LABEL(st->status_label),
        fmt(tr("Showing {} / {} tasks"), filtered.size(), all_count).c_str());
    gtk_widget_show_all(st->listbox);
}


void on_filter_changed(GtkToggleButton*, gpointer data) {
    CalendarState* st = static_cast<CalendarState*>(data);
    if (st->updating) {
        return;
    }
    refresh_view(st);
}

void on_refresh_clicked(GtkButton*, gpointer data) {
    reload_all(static_cast<CalendarState*>(data));
}

void apply_vault_path(CalendarState* st, const std::string& raw);

void request_vault_apply(CalendarState* st, const std::string& raw) {
    st->pending_vault = raw;
    if (st->pending_vault_id == 0) {
        st->pending_vault_id = g_idle_add(
            [](gpointer data) -> gboolean {
                CalendarState* state = static_cast<CalendarState*>(data);
                state->pending_vault_id = 0;
                std::string pending = state->pending_vault;
                state->pending_vault.clear();
                if (!pending.empty()) {
                    apply_vault_path(state, pending);
                }
                return G_SOURCE_REMOVE;
            },
            st);
    }
}

void apply_vault_path(CalendarState* st, const std::string& raw) {
    std::string text = trim(raw);
    if (text.empty()) {
        return;
    }
    fs::path path = expand_tilde(text);
    std::error_code ec;
    if (!fs::is_directory(path, ec)) {
        ui::show_message(
            st->win,
            tr("Vault not selected"),
            fmt(tr("Vault path is not a valid directory: {}"), text),
            true);
        update_vault_label(st);
        return;
    }
    fs::path canonical = fs::weakly_canonical(path, ec);
    if (ec || canonical.empty()) {
        ec.clear();
        canonical = fs::absolute(path, ec);
        if (ec) {
            canonical = path;
        }
    }
    st->vault = canonical;
    remember_vault(st, canonical.string());
    save_vault_config(st);
    reload_all(st);
}

void on_vault_combo_changed(GtkComboBox* combo, gpointer data) {
    CalendarState* st = static_cast<CalendarState*>(data);
    if (st->updating) {
        return;
    }
    int active = gtk_combo_box_get_active(combo);
    if (active < 0 || active >= static_cast<int>(st->vault_history.size())) {
        return;
    }
    request_vault_apply(st, st->vault_history[static_cast<size_t>(active)]);
}

void on_use_vault_clicked(GtkButton*, gpointer data) {
    CalendarState* st = static_cast<CalendarState*>(data);
    GtkWidget* entry = gtk_bin_get_child(GTK_BIN(st->vault_combo));
    request_vault_apply(st, gtk_entry_get_text(GTK_ENTRY(entry)));
}

void on_vault_entry_activate(GtkEntry* entry, gpointer data) {
    request_vault_apply(static_cast<CalendarState*>(data), gtk_entry_get_text(entry));
}

std::optional<fs::path> vault_or_warn(CalendarState* st) {
    if (!st->vault) {
        ui::show_message(
            st->win,
            tr("Vault not selected"),
            tr("Please enter a Vault path above or pick one from history first."),
            false);
        return std::nullopt;
    }
    return st->vault;
}

void add_task(CalendarState* st) {
    auto vault = vault_or_warn(st);
    if (!vault) {
        return;
    }
    std::string text = trim(gtk_entry_get_text(GTK_ENTRY(st->new_entry)));
    if (text.empty()) {
        return;
    }
    std::string due;
    if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(st->due_check))) {
        due = selected_date(st);
    }
    try {
        append_task(*vault / "Tasks.md", text, due);
    } catch (const std::exception& exc) {
        ui::show_message(st->win, tr("Failed to add task"), exc.what(), true);
        return;
    }
    gtk_entry_set_text(GTK_ENTRY(st->new_entry), "");
    reload_all(st);
}

void on_add_clicked(GtkButton*, gpointer data) {
    add_task(static_cast<CalendarState*>(data));
}

void on_entry_activate(GtkEntry*, gpointer data) {
    add_task(static_cast<CalendarState*>(data));
}

void end_inline_edit(EditRowData* rd) {
    if (rd->edit_box) {
        gtk_widget_destroy(rd->edit_box);
        rd->edit_box = nullptr;
        rd->entry = nullptr;
    }
    rd->editing = false;
    gtk_widget_show(rd->body_lbl);
    gtk_widget_show(rd->edit_btn);
    gtk_widget_show(rd->del_btn);
}

void save_inline_edit(EditRowData* rd) {
    if (!rd->editing || !rd->entry) {
        return;
    }
    std::string new_body = trim(gtk_entry_get_text(GTK_ENTRY(rd->entry)));
    if (new_body == rd->task.body) {
        end_inline_edit(rd);
        return;
    }
    try {
        modify_line(rd->task.file, rd->task.line_no, rd->task.raw,
                    [&](const std::string& line) -> std::optional<std::string> {
                        std::smatch match;
                        if (!std::regex_match(line, match, task_re())) {
                            return line;
                        }
                        std::string indent = match[1].str();
                        std::string bullet = match[2].str();
                        std::string mark = match[3].str();
                        return indent + bullet + " [" + mark + "]" +
                               (new_body.empty() ? "" : " " + new_body);
                    });
    } catch (const std::exception& exc) {
        ui::show_message(rd->st->win, tr("Failed to edit task"), exc.what(), true);
        return;
    }
    // Reloading destroys the row and frees rd; do not access it afterwards.
    reload_all(rd->st);
}

void on_inline_save_clicked(GtkButton*, gpointer data) {
    save_inline_edit(static_cast<EditRowData*>(data));
}

void on_inline_cancel_clicked(GtkButton*, gpointer data) {
    end_inline_edit(static_cast<EditRowData*>(data));
}

void on_inline_entry_activate(GtkEntry*, gpointer data) {
    save_inline_edit(static_cast<EditRowData*>(data));
}

gboolean on_inline_entry_key_press(GtkWidget*, GdkEventKey* event, gpointer data) {
    if (event->keyval == GDK_KEY_Escape) {
        end_inline_edit(static_cast<EditRowData*>(data));
        return TRUE;
    }
    return FALSE;
}

void on_edit_task(GtkButton*, gpointer data) {
    auto* rd = static_cast<EditRowData*>(data);
    if (rd->editing) {
        return;
    }
    GtkWidget* edit_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* entry = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(entry), rd->task.body.c_str());
    gtk_widget_set_hexpand(entry, TRUE);
    g_signal_connect(entry, "activate", G_CALLBACK(on_inline_entry_activate), rd);
    g_signal_connect(entry, "key-press-event", G_CALLBACK(on_inline_entry_key_press), rd);
    gtk_box_pack_start(GTK_BOX(edit_box), entry, TRUE, TRUE, 0);

    GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* cancel_btn = ui::button(tr("Cancel"));
    ui::connect(cancel_btn, "clicked", on_inline_cancel_clicked, rd);
    gtk_box_pack_start(GTK_BOX(buttons), cancel_btn, FALSE, FALSE, 0);
    GtkWidget* save_btn = ui::button(tr("Save"));
    ui::add_class(save_btn, "wu-primary");
    ui::connect(save_btn, "clicked", on_inline_save_clicked, rd);
    gtk_box_pack_start(GTK_BOX(buttons), save_btn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(edit_box), buttons, FALSE, FALSE, 0);

    gtk_widget_hide(rd->body_lbl);
    gtk_widget_hide(rd->edit_btn);
    gtk_widget_hide(rd->del_btn);
    gtk_box_pack_start(GTK_BOX(rd->body_box), edit_box, FALSE, FALSE, 0);
    gtk_box_reorder_child(GTK_BOX(rd->body_box), edit_box, 0);
    gtk_widget_show_all(edit_box);
    gtk_widget_grab_focus(entry);
    rd->edit_box = edit_box;
    rd->entry = entry;
    rd->editing = true;
}

void on_delete_task(GtkButton*, gpointer data) {
    auto* td = static_cast<TaskData*>(data);
    CalendarState* st = td->st;
    const Task& task = td->task;
    GtkWidget* dlg = gtk_message_dialog_new(
        GTK_WINDOW(st->win),
        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        GTK_MESSAGE_QUESTION,
        GTK_BUTTONS_YES_NO,
        "%s",
        tr("Delete this task?").c_str());
    std::string secondary = task.display_body() + "\n" +
                            relative_to_vault(st->vault, task.file) + ":" +
                            std::to_string(task.line_no + 1);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s", secondary.c_str());
    ui::suspend_backdrop(st->win);
    gint response = gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
    ui::resume_backdrop(st->win);
    if (response != GTK_RESPONSE_YES && response != GTK_RESPONSE_OK) {
        return;
    }
    try {
        modify_line(task.file, task.line_no, task.raw,
                    [](const std::string&) -> std::optional<std::string> {
                        return std::nullopt;
                    });
    } catch (const std::exception& exc) {
        ui::show_message(st->win, tr("Failed to delete task"), exc.what(), true);
        return;
    }
    reload_all(st);
}

}  // namespace

int run_calendar() {
    CalendarState st;
    st.vault = discover_vault();
    Json initial_config = load_config();
    st.vault_history = load_vault_history(initial_config);
    if (st.vault) {
        std::string current = st.vault->string();
        if (std::find(st.vault_history.begin(), st.vault_history.end(), current) ==
            st.vault_history.end()) {
            st.vault_history.insert(st.vault_history.begin(), current);
        }
    }
    st.win = ui::create_window(tr("Calendar Todo"), 700, 580, true);
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    ui::add_class(root, "wu-root");
    gtk_container_add(GTK_CONTAINER(st.win), root);

    gtk_box_pack_start(
        GTK_BOX(root), ui::make_header(tr("Calendar / Todo"), "", st.win), FALSE, FALSE, 0);

    GtkWidget* toolbar = ui::card(6);
    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    st.vault_combo = gtk_combo_box_text_new_with_entry();
    gtk_widget_set_hexpand(st.vault_combo, TRUE);
    GtkWidget* vault_entry = gtk_bin_get_child(GTK_BIN(st.vault_combo));
    gtk_entry_set_placeholder_text(GTK_ENTRY(vault_entry), tr("Enter vault path...").c_str());
    g_signal_connect(st.vault_combo, "changed", G_CALLBACK(on_vault_combo_changed), &st);
    g_signal_connect(vault_entry, "activate", G_CALLBACK(on_vault_entry_activate), &st);
    gtk_box_pack_start(GTK_BOX(row), st.vault_combo, TRUE, TRUE, 0);
    GtkWidget* use_btn = ui::button(tr("Use"));
    ui::connect(use_btn, "clicked", on_use_vault_clicked, &st);
    gtk_box_pack_start(GTK_BOX(row), use_btn, FALSE, FALSE, 0);
    GtkWidget* refresh_btn = ui::button(tr("Refresh"));
    ui::connect(refresh_btn, "clicked", on_refresh_clicked, &st);
    gtk_box_pack_end(GTK_BOX(row), refresh_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(toolbar), row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), toolbar, FALSE, FALSE, 0);

    GtkWidget* paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_wide_handle(GTK_PANED(paned), TRUE);
    gtk_box_pack_start(GTK_BOX(root), paned, TRUE, TRUE, 0);

    // Left column: calendar + filters
    GtkWidget* left = ui::card(8);
    gtk_widget_set_size_request(left, 260, -1);
    SimpleDate today = today_date();
    st.sel_year = st.view_year = today.y;
    st.sel_month = st.view_month = today.m;
    st.sel_day = today.d;
    GtkWidget* nav = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget* prev_btn = ui::button("◀");
    ui::add_class(prev_btn, "wu-flat");
    ui::connect(prev_btn, "clicked", on_prev_month, &st);
    gtk_box_pack_start(GTK_BOX(nav), prev_btn, FALSE, FALSE, 0);
    st.month_label = ui::label("", 0.5f, false, "wu-value");
    gtk_widget_set_hexpand(st.month_label, TRUE);
    gtk_box_pack_start(GTK_BOX(nav), st.month_label, TRUE, TRUE, 0);
    GtkWidget* next_btn = ui::button("▶");
    ui::add_class(next_btn, "wu-flat");
    ui::connect(next_btn, "clicked", on_next_month, &st);
    gtk_box_pack_start(GTK_BOX(nav), next_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(left), nav, FALSE, FALSE, 0);
    st.calendar_grid = gtk_grid_new();
    gtk_grid_set_column_homogeneous(GTK_GRID(st.calendar_grid), TRUE);
    gtk_grid_set_row_homogeneous(GTK_GRID(st.calendar_grid), TRUE);
    gtk_grid_set_column_spacing(GTK_GRID(st.calendar_grid), 2);
    gtk_grid_set_row_spacing(GTK_GRID(st.calendar_grid), 2);
    gtk_box_pack_start(GTK_BOX(left), st.calendar_grid, FALSE, FALSE, 0);
    st.date_label = ui::label("", 0.0f, false, "wu-value");
    gtk_box_pack_start(GTK_BOX(left), st.date_label, FALSE, FALSE, 0);
    st.day_count_label = ui::label("", 0.0f, false, "wu-small wu-muted");
    gtk_box_pack_start(GTK_BOX(left), st.day_count_label, FALSE, FALSE, 0);

    st.only_date_check =
        gtk_check_button_new_with_label(tr("Only due on selected date").c_str());
    g_signal_connect(st.only_date_check, "toggled", G_CALLBACK(on_filter_changed), &st);
    gtk_box_pack_start(GTK_BOX(left), st.only_date_check, FALSE, FALSE, 0);
    st.show_done_check = gtk_check_button_new_with_label(tr("Show completed tasks").c_str());
    g_signal_connect(st.show_done_check, "toggled", G_CALLBACK(on_filter_changed), &st);
    gtk_box_pack_start(GTK_BOX(left), st.show_done_check, FALSE, FALSE, 0);
    st.total_label = ui::label("", 0.0f, false, "wu-small wu-muted");
    gtk_box_pack_start(GTK_BOX(left), st.total_label, FALSE, FALSE, 0);
    gtk_paned_pack1(GTK_PANED(paned), left, FALSE, FALSE);

    // Right column: add + task list
    GtkWidget* right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget* add_card = ui::card(6);
    GtkWidget* add_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    st.new_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(st.new_entry), tr("Add new task...").c_str());
    gtk_widget_set_hexpand(st.new_entry, TRUE);
    g_signal_connect(st.new_entry, "activate", G_CALLBACK(on_entry_activate), &st);
    gtk_box_pack_start(GTK_BOX(add_row), st.new_entry, TRUE, TRUE, 0);
    GtkWidget* add_btn = ui::button(tr("Add"));
    ui::add_class(add_btn, "wu-primary");
    ui::connect(add_btn, "clicked", on_add_clicked, &st);
    gtk_box_pack_end(GTK_BOX(add_row), add_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(add_card), add_row, FALSE, FALSE, 0);
    st.due_check = gtk_check_button_new_with_label(tr("Use selected date as due date 📅").c_str());
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(st.due_check), TRUE);
    gtk_box_pack_start(GTK_BOX(add_card), st.due_check, FALSE, FALSE, 0);
    st.add_hint = ui::label("", 0.0f, false, "wu-small wu-muted");
    gtk_box_pack_start(GTK_BOX(add_card), st.add_hint, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(right), add_card, FALSE, FALSE, 0);

    st.listbox = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(st.listbox), GTK_SELECTION_NONE);
    gtk_widget_set_valign(st.listbox, GTK_ALIGN_START);
    GtkWidget* scroll = ui::scrolled(st.listbox, 300);
    gtk_box_pack_start(GTK_BOX(right), scroll, TRUE, TRUE, 0);
    st.status_label = ui::label("", 0.0f, false, "wu-small wu-muted");
    gtk_box_pack_start(GTK_BOX(right), st.status_label, FALSE, FALSE, 0);
    gtk_paned_pack2(GTK_PANED(paned), right, TRUE, FALSE);

    g_signal_connect(st.win, "destroy", G_CALLBACK(gtk_main_quit), nullptr);
    reload_all(&st);
    gtk_widget_show_all(st.win);
    gtk_main();
    return 0;
}

}  // namespace wu
