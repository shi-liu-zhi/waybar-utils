#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "i18n.hpp"
#include "json.hpp"
#include "util.hpp"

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

    // JSON parsing / serialization
    auto parsed = parse_json(R"({"language":"zh","vault_history":["/a","/b"],"num":3,"flag":true})");
    CHECK(parsed.has_value());
    CHECK(parsed->type == Json::Type::Object);
    CHECK(parsed->get("language") && parsed->get("language")->as_string() == "zh");
    CHECK(parsed->get("flag") && parsed->get("flag")->as_bool());
    CHECK(parsed->get("num") && parsed->get("num")->as_number() == 3.0);
    const Json* history = parsed->get("vault_history");
    CHECK(history && history->type == Json::Type::Array && history->array.size() == 2);
    CHECK(history->array[1].as_string() == "/b");
    CHECK(!parse_json("{broken").has_value());

    Json object;
    object.type = Json::Type::Object;
    Json value;
    value.type = Json::Type::String;
    value.string = "a\"b\n中文";
    object.object["key"] = value;
    auto roundtrip = parse_json(json_dump(object));
    CHECK(roundtrip && roundtrip->get("key"));
    CHECK(roundtrip->get("key")->as_string() == value.string);

    // Utilities
    auto terse = split_terse("a\\:b:c\\\\d:e");
    CHECK(terse.size() == 3);
    CHECK(terse[0] == "a:b");
    CHECK(terse[1] == "c\\d");
    CHECK(terse[2] == "e");
    CHECK(human_bytes(0) == "0 B");
    CHECK(human_bytes(1024) == "1.0 KiB");
    CHECK(human_bytes(1024.0 * 1024.0 * 2.5) == "2.5 MiB");
    CHECK(trim("  value \n") == "value");
    CHECK(to_lower("AbC") == "abc");
    debug_log("test message");

    // stdin support in run()
    auto cat = run({"/bin/cat"}, 2.0, "hello\n");
    CHECK(cat.code == 0);
    CHECK(cat.out == "hello\n");

    // i18n
    set_language("en");
    CHECK(tr("Volume Control") == "Volume Control");
    set_language("zh_CN");
    CHECK(tr("Volume Control") == "音量控制");
    CHECK(fmt("{} / {}", 1, "x") == "1 / x");
    set_language("unknown");
    CHECK(tr("Volume Control") == "Volume Control");

    // Config save / load and legacy fallback
    char tmpl[] = "/tmp/wu-core-XXXXXX";
    char* temp_dir = mkdtemp(tmpl);
    CHECK(temp_dir != nullptr);
    setenv("XDG_CONFIG_HOME", temp_dir, 1);
    Json config;
    config.type = Json::Type::Object;
    Json language;
    language.type = Json::Type::String;
    language.string = "zh";
    config.object["language"] = language;
    save_config(config);
    CHECK(fs::exists(config_write_file()));
    auto loaded = load_config();
    CHECK(loaded.get("language") && loaded.get("language")->as_string() == "zh");
    fs::remove(config_write_file());
    {
        std::ofstream legacy(config_dir() / "config.json", std::ios::binary);
        legacy << R"({"language":"en"})";
    }
    auto legacy_loaded = load_config();
    CHECK(legacy_loaded.get("language") && legacy_loaded.get("language")->as_string() == "en");
    fs::remove_all(temp_dir);

    std::string secret = "secret";
    secure_wipe(secret);
    CHECK(secret.empty());

    std::printf("core tests passed\n");
    return 0;
}
