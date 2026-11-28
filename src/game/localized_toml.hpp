#pragma once

// Reading and writing LocalizedText in TOML (campaign and scenarios).

#include <optional>
#include <string>
#include <string_view>

#include <toml++/toml.hpp>

#include "game/i18n.hpp"

namespace realms::game {

// Text as a basic TOML string.
[[nodiscard]] inline std::string toml_quote(std::string_view text) {
    std::string out = "\"";
    for (const char ch : text) {
        switch (ch) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            default:
                out += ch;
        }
    }
    return out + "\"";
}

// A string (English) or a table of texts per language; nothing if it is something else or missing.
[[nodiscard]] inline std::optional<LocalizedText> read_localized(const toml::node* n) {
    if (n == nullptr) {
        return std::nullopt;
    }
    if (const auto s = n->value<std::string>()) {
        return LocalizedText(*s);
    }
    const toml::table* t = n->as_table();
    if (t == nullptr) {
        return std::nullopt;
    }
    LocalizedText out;
    for (const auto& [k, v] : *t) {
        const auto s = v.value<std::string>();
        if (!s) {
            return std::nullopt;
        }
        out.set(std::string(k.str()), *s);
    }
    return out;
}

// As it is read: a string if there is only English; otherwise, an inline table.
[[nodiscard]] inline std::string localized_toml(const LocalizedText& t) {
    if (t.all().size() <= 1) {
        return toml_quote(t.base());
    }
    std::string out = "{ ";
    bool first = true;
    for (const auto& [code, text] : t.all()) {
        out += (first ? "" : ", ") + code + " = " + toml_quote(text);
        first = false;
    }
    return out + " }";
}

}  // namespace realms::game
