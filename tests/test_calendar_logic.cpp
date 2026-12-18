#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>

#include "../src/calendar.cpp"

namespace fs = std::filesystem;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                        \
        }                                                                    \
    } while (0)

int main() {
    using namespace wu;

    auto task = parse_task_line("- [ ] Buy milk 📅 2026-12-20", fs::path("/tmp/x.md"), 3);
    CHECK(task.has_value());
    CHECK(!task->checked);
    CHECK(task->due == "2026-12-20");
    CHECK(task->display_body() == "Buy milk");
    CHECK(!parse_task_line("- [-] in progress", fs::path("/tmp/x.md"), 0).has_value());
    CHECK(!parse_task_line("1. [ ] ordered list", fs::path("/tmp/x.md"), 0).has_value());
    CHECK(!parse_task_line("not a task", fs::path("/tmp/x.md"), 0).has_value());

    auto bad_due = parse_task_line("- [ ] Invalid date 📅 2026-02-30", fs::path("/tmp/x.md"), 0);
    CHECK(bad_due.has_value());
    CHECK(bad_due->due.empty());

    auto done = toggle_task_line(task->raw, "2026-12-20");
    CHECK(done.find("[x]") != std::string::npos);
    CHECK(done.find("✅ 2026-12-20") != std::string::npos);
    auto undone = toggle_task_line(done, "2026-12-20");
    CHECK(undone.find("[ ]") != std::string::npos);
    CHECK(undone.find("✅") == std::string::npos);
    CHECK(undone.find("Buy milk") != std::string::npos);

    // Calendar dot marking: today (2026-12-18) through due date (2026-12-20).
    SimpleDate today{2026, 12, 18};
    std::vector<Task> tasks{*task};
    auto ranges = build_marked_ranges(tasks, today);
    CHECK(day_is_marked(ranges, days_from_civil(2026, 12, 18)));
    CHECK(day_is_marked(ranges, days_from_civil(2026, 12, 19)));
    CHECK(day_is_marked(ranges, days_from_civil(2026, 12, 20)));
    CHECK(!day_is_marked(ranges, days_from_civil(2026, 12, 17)));
    CHECK(!day_is_marked(ranges, days_from_civil(2026, 12, 21)));

    Task completed = *task;
    completed.checked = true;
    CHECK(build_marked_ranges({completed}, today).empty());

    auto overdue = parse_task_line("- [ ] Old task 📅 2026-12-10", fs::path("/tmp/x.md"), 0);
    CHECK(overdue.has_value());
    auto overdue_ranges = build_marked_ranges({*overdue}, today);
    CHECK(day_is_marked(overdue_ranges, days_from_civil(2026, 12, 10)));
    CHECK(day_is_marked(overdue_ranges, days_from_civil(2026, 12, 18)));
    CHECK(!day_is_marked(overdue_ranges, days_from_civil(2026, 12, 11)));

    CHECK(days_in_month(2024, 2) == 29);
    CHECK(days_in_month(2026, 2) == 28);
    CHECK(weekday_monday(2026, 12, 18) == 4);  // Friday, Monday = 0.

    // File editing / appending.
    char tmpl[] = "/tmp/wu-cal-XXXXXX";
    char* temp_dir = mkdtemp(tmpl);
    CHECK(temp_dir != nullptr);
    fs::path dir(temp_dir);

    fs::path edit_file = dir / "Tasks.md";
    {
        std::ofstream out(edit_file, std::ios::binary);
        out << "- [ ] one 📅 2026-12-20\n- [ ] two\n";
    }
    chmod(edit_file.c_str(), 0640);
    modify_line(edit_file, 0, "- [ ] one 📅 2026-12-20",
                [](const std::string& line) -> std::optional<std::string> {
                    return toggle_task_line(line, "2026-12-20");
                });
    struct stat st {};
    CHECK(stat(edit_file.c_str(), &st) == 0);
    CHECK((st.st_mode & 0777) == 0640);
    auto edited = read_text_file(edit_file);
    CHECK(edited && edited->find("- [x] one 📅 2026-12-20 ✅ 2026-12-20") != std::string::npos);

    bool threw = false;
    try {
        modify_line(edit_file, 0, "stale content",
                    [](const std::string& line) -> std::optional<std::string> { return line; });
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);

    modify_line(edit_file, 1, "- [ ] two",
                [](const std::string&) -> std::optional<std::string> { return std::nullopt; });
    auto after_delete = read_text_file(edit_file);
    CHECK(after_delete && after_delete->find("two") == std::string::npos);

    fs::path append_file = dir / "Append.md";
    append_task(append_file, "task one", "2026-12-20");
    append_task(append_file, "task two", "");
    auto appended = read_text_file(append_file);
    CHECK(appended && *appended == "- [ ] task one 📅 2026-12-20\n- [ ] task two\n");

    fs::path no_newline = dir / "NoNewline.md";
    {
        std::ofstream out(no_newline, std::ios::binary);
        out << "existing";
    }
    append_task(no_newline, "task three", "");
    auto appended2 = read_text_file(no_newline);
    CHECK(appended2 && *appended2 == "existing\n- [ ] task three\n");

    // Vault history config.
    setenv("XDG_CONFIG_HOME", temp_dir, 1);
    fs::create_directories(config_dir());
    {
        std::ofstream out(config_write_file(), std::ios::binary);
        out << R"({"obsidian_vault":"/vault/A","vault_history":["/vault/A","/vault/B"]})";
    }
    Json cfg = load_config();
    auto history = load_vault_history(cfg);
    CHECK(history.size() == 2);
    CHECK(history[0] == "/vault/A" && history[1] == "/vault/B");
    CalendarState state;
    state.vault = fs::path("/vault/C");
    state.vault_history = history;
    remember_vault(&state, "/vault/C");
    CHECK(state.vault_history.size() == 3 && state.vault_history[0] == "/vault/C");
    save_vault_config(&state);
    Json saved = load_config();
    CHECK(saved.get("obsidian_vault") && saved.get("obsidian_vault")->as_string() == "/vault/C");
    const Json* arr = saved.get("vault_history");
    CHECK(arr && arr->type == Json::Type::Array && arr->array.size() == 3);

    fs::remove_all(dir);
    std::printf("calendar tests passed\n");
    return 0;
}
