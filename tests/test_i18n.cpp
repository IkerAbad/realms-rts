// Languages (F5): the interface text marked in the code (T, TK, TF) is English, any
// translation in a language file keeps the same format specifiers, and every data name
// has a display name.

#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "game/config.hpp"
#include "game/i18n.hpp"
#include "game/options.hpp"

namespace {

std::string read_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

realms::game::Translations load(std::string_view code) {
    const auto path = std::filesystem::path(REALMS_DATA_DIR) / realms::game::kLangDir / (std::string(code) + ".toml");
    auto t = realms::game::Translations::parse(read_file(path), path.string());
    REQUIRE_MESSAGE(t.has_value(), (t ? std::string() : t.error()));
    return std::move(*t);
}

// Undoes the escapes of a C++ literal (the ones the interface uses).
std::string unescape(const std::string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            ++i;
            out += s[i] == 'n' ? '\n' : s[i];
        } else {
            out += s[i];
        }
    }
    return out;
}

// Text marked in the interface code: T("..."), TK("...") and TF("...", ...), with
// literals that are concatenated.
std::set<std::string> marked_texts() {
    std::set<std::string> out;
    const std::regex call(R"re(\bT[KF]?\(\s*((?:"(?:[^"\\]|\\.)*"\s*)+)[,)])re");
    const std::regex piece(R"re("((?:[^"\\]|\\.)*)")re");
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(REALMS_SOURCE_DIR) / "game")) {
        if (entry.path().extension() != ".cpp") {
            continue;
        }
        const std::string src = read_file(entry.path());
        for (auto it = std::sregex_iterator(src.begin(), src.end(), call); it != std::sregex_iterator(); ++it) {
            const std::string seq = (*it)[1].str();
            std::string text;
            for (auto p = std::sregex_iterator(seq.begin(), seq.end(), piece); p != std::sregex_iterator(); ++p) {
                text += unescape((*p)[1].str());
            }
            if (!text.empty()) {
                out.insert(text);
            }
        }
    }
    return out;
}

// Format specifiers, in order: %d, %.2f, %%, {}...
std::vector<std::string> specifiers(const std::string& s) {
    static const std::regex spec(R"(%[-+ #0]*\d*(?:\.\d+)?(?:ll|l|z|h)?[a-zA-Z%]|\{[^}]*\})");
    std::vector<std::string> out;
    for (auto it = std::sregex_iterator(s.begin(), s.end(), spec); it != std::sregex_iterator(); ++it) {
        out.push_back(it->str());
    }
    return out;
}

}  // namespace

TEST_CASE("Languages: the interface text is English, and each language file keeps its format") {
    const auto texts = marked_texts();
    CHECK(texts.size() > 200);
    for (const std::string& t : texts) {
        CAPTURE(t);
        // The source language is English: no Spanish letters or punctuation in marked text.
        for (const char* mark : {"\u00e1", "\u00e9", "\u00ed", "\u00f3", "\u00fa", "\u00f1", "\u00c1", "\u00c9", "\u00cd",
                                 "\u00d3", "\u00da", "\u00d1", "\u00bf", "\u00a1"}) {
            CHECK(t.find(mark) == std::string::npos);
        }
    }
    for (const auto& lang : realms::game::available_languages(REALMS_DATA_DIR)) {
        const auto t = load(lang.code);
        for (const std::string& k : t.text_keys()) {
            CAPTURE(lang.code);
            CAPTURE(k);
            CHECK(texts.contains(k));  // nothing translated that the code no longer uses
            CHECK(specifiers(t.text(k.c_str())) == specifiers(k));
        }
    }
}

TEST_CASE("Languages: every data name has a display name in every language") {
    auto data = realms::game::load_game_data(REALMS_DATA_DIR);
    REQUIRE(data.has_value());
    std::vector<std::string> ids;
    for (const auto& u : data->units.types) {
        ids.push_back(u.name);
    }
    for (const auto& b : data->buildings.types) {
        ids.push_back(b.name);
    }
    for (const auto& u : data->buildings.upgrades) {
        ids.push_back(u.name);
    }
    for (const auto& n : data->nodes.types) {
        ids.push_back(n.name);
    }
    for (const auto& t : data->terrain.types) {
        ids.push_back(t.name);
    }
    for (const auto& p : data->engine.ai_profile_names) {
        ids.push_back(p);
    }
    for (const auto& m : data->engine.map_presets) {
        ids.push_back(m.name);
    }
    for (const auto& s : data->engine.season_names) {
        ids.push_back(s);
    }
    const auto langs = realms::game::available_languages(REALMS_DATA_DIR);
    REQUIRE_FALSE(langs.empty());
    for (const auto& lang : langs) {
        const auto t = load(lang.code);
        for (const std::string& id : ids) {
            CAPTURE(lang.code);
            CAPTURE(id);
            CHECK(t.has_name(id));
        }
    }
}

TEST_CASE("Languages: without a translation the source text shows, and the language can be changed") {
    const auto t = realms::game::Translations::parse(
        "language = \"Test\"\n[text]\n\"Hello\" = \"HELLO\"\n[names]\n\"villager\" = \"VILLAGER\"\n");
    REQUIRE(t.has_value());
    CHECK(std::string(t->text("Hello")) == "HELLO");
    CHECK(std::string(t->text("Goodbye")) == "Goodbye");
    CHECK(std::string(t->name("villager")) == "VILLAGER");
    CHECK(std::string(t->name("knight")) == "knight");
    CHECK_FALSE(realms::game::Translations::parse("[text]\n").has_value());  // no 'language'

    const auto langs = realms::game::available_languages(REALMS_DATA_DIR);
    REQUIRE_FALSE(langs.empty());
    REQUIRE(realms::game::set_language(REALMS_DATA_DIR, "en").has_value());
    CHECK(std::string(realms::game::T("Start")) == "Start");
    CHECK(realms::game::TF("player {}", 2) == "player 2");
    CHECK(std::string(realms::game::N("man_at_arms")) == "Man-at-arms");
    CHECK_FALSE(realms::game::set_language(REALMS_DATA_DIR, "xx").has_value());
    CHECK(std::string(realms::game::N("man_at_arms")) == "Man-at-arms");  // the previous one stays
}

TEST_CASE("Options: those of data/ are complete and the player's only change their own part") {
    std::ifstream in(std::filesystem::path(REALMS_DATA_DIR) / realms::game::kOptionsFile, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const auto defaults = realms::game::parse_options(text, nullptr);
    REQUIRE_MESSAGE(defaults.has_value(), (defaults ? std::string() : defaults.error()));
    CHECK(defaults->language == realms::game::kDefaultLanguage);
    CHECK_FALSE(defaults->resolutions.empty());
    CHECK(defaults->key(realms::game::KeyAction::Menu) == "F10");
    // The player's on top: only what it brings.
    const auto mine = realms::game::parse_options("language = \"en\"\n[volume]\nmusic = 0\n[keys]\nmenu = \"Escape\"\n",
                                               &*defaults);
    REQUIRE(mine.has_value());
    CHECK(mine->language == "en");
    CHECK(mine->music_percent == 0);
    CHECK(mine->effects_percent == defaults->effects_percent);
    CHECK(mine->key(realms::game::KeyAction::Menu) == "Escape");
    CHECK(mine->key(realms::game::KeyAction::Help) == "F2");
    // Round trip through what is saved.
    const auto back = realms::game::parse_options(realms::game::options_toml(*mine), &*defaults);
    REQUIRE(back.has_value());
    CHECK(back->keys == mine->keys);
    CHECK(back->music_percent == 0);
    CHECK(back->width == mine->width);
    // Errors: incomplete without a base, out of range.
    CHECK_FALSE(realms::game::parse_options("language = \"es\"\n", nullptr).has_value());
    CHECK_FALSE(realms::game::parse_options("[volume]\nmaster = 150\n", &*defaults).has_value());
    CHECK_FALSE(realms::game::parse_options("width = 10\n", &*defaults).has_value());
    // The default language exists.
    CHECK(realms::game::set_language(REALMS_DATA_DIR, defaults->language).has_value());
}
