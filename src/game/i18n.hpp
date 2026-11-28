#pragma once

// Languages (F5). The code's English text is the key: T("Start") returns its
// translation in the chosen language or, if there is none, the text itself. The names of the
// data types ("man_at_arms") are shown with N(): "Man-at-arms".
//
// data/lang/<code>.toml:
//
//   language = "English"          # what the language is called in its own tongue
//   [text]                        # English text of the code = translation
//   "Start" = "..."
//   [names]                       # name in the data = display name
//   "man_at_arms" = "Man-at-arms"
//
// It is pure presentation: the simulation knows nothing about languages.

#include <expected>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace realms::game {

inline constexpr std::string_view kLangDir = "lang";
inline constexpr std::string_view kDefaultLanguage = "en";

class Translations {
public:
    [[nodiscard]] static std::expected<Translations, std::string> parse(std::string_view text,
                                                                     std::string_view source = "<memory>");

    // Translation of the text (a stable pointer while the object lives) or the text itself.
    [[nodiscard]] const char* text(const char* source) const;
    // Display name of a data type, or the name itself.
    [[nodiscard]] const char* name(const std::string& id) const;
    [[nodiscard]] bool has_text(std::string_view source) const { return texts_.contains(std::string(source)); }
    [[nodiscard]] bool has_name(std::string_view id) const { return names_.contains(std::string(id)); }
    [[nodiscard]] const std::string& language() const noexcept { return language_; }
    // Code of the language ("en"): the name of its file. Empty: the default one.
    [[nodiscard]] const std::string& code() const noexcept { return code_; }
    void set_code(std::string code) { code_ = std::move(code); }
    [[nodiscard]] std::vector<std::string> text_keys() const;

private:
    std::string language_;
    std::string code_;
    std::unordered_map<std::string, std::string> texts_;
    std::unordered_map<std::string, std::string> names_;
};

// Languages available in data_dir/lang: code (file name) and own name.
struct LanguageInfo {
    std::string code;
    std::string name;
};
[[nodiscard]] std::vector<LanguageInfo> available_languages(const std::filesystem::path& data_dir);

// Loads data_dir/lang/<code>.toml as the current language. If it fails, it keeps the previous one and
// returns the error.
std::expected<void, std::string> set_language(const std::filesystem::path& data_dir, std::string_view code);
// Current language (empty at the start: everything in English, without display names).
[[nodiscard]] const Translations& current_translations();

[[nodiscard]] inline const char* T(const char* text) { return current_translations().text(text); }
// Marks a literal to translate later with T() (lists of texts): it does nothing.
[[nodiscard]] constexpr const char* TK(const char* text) noexcept { return text; }
// std::format with the translated format.
template <typename... Args>
[[nodiscard]] std::string TF(const char* text, const Args&... args) {
    return std::vformat(T(text), std::make_format_args(args...));
}
[[nodiscard]] inline const char* N(const std::string& id) { return current_translations().name(id); }

// Code of the current language ("en" until another is chosen).
[[nodiscard]] std::string_view current_language_code();

// Data text (campaign, scenarios) in several languages. In the files, a
// string (English) or a table { en = "...", xx = "..." }. It shows in the current language and,
// if it does not have it, in English.
class LocalizedText {
public:
    LocalizedText() = default;
    explicit LocalizedText(std::string text) { by_lang_.emplace(std::string(kDefaultLanguage), std::move(text)); }

    [[nodiscard]] const std::string& base() const;
    void set(std::string code, std::string text) { by_lang_[std::move(code)] = std::move(text); }
    void set_base(std::string text) { set(std::string(kDefaultLanguage), std::move(text)); }
    // In the current language, or in English.
    [[nodiscard]] const std::string& get() const;
    [[nodiscard]] bool has(std::string_view code) const { return by_lang_.contains(code); }
    [[nodiscard]] bool empty() const { return base().empty(); }
    [[nodiscard]] const std::map<std::string, std::string, std::less<>>& all() const noexcept { return by_lang_; }
    [[nodiscard]] bool operator==(const LocalizedText&) const = default;

private:
    std::map<std::string, std::string, std::less<>> by_lang_;
};

}  // namespace realms::game
