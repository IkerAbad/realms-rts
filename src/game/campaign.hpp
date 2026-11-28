#pragma once

// Campaigns (F4): historical chapters in order, each one a scenario with objectives.
//
// data/campaigns/<id>/campaign.toml:
//
// The texts (name, intro, title, date, history, work) can be a string (English)
// or a table per language: title = { en = "...", xx = "..." }.
//
//   name = "..."
//   intro = "..."
//   [[chapter]]
//   id = "toledo"
//   title = "..."
//   date = "May-June 1212"
//   scenario = "1_toledo.toml"     # in the same folder
//   rival = "normal"               # default AI profile ([[ai.profile]])
//   fog = true
//   history = "..."                # historical note, our own text
//   [[chapter.source]]             # where it comes from: a verified literal quote
//   quote = "..."
//   work = "Wikipedia, "Battle of Las Navas de Tolosa""
//   url = "https://..."
//
// The player's progress (chapters won) goes in a file of its own, not in data/.

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "game/i18n.hpp"

namespace realms::game {

inline constexpr std::string_view kCampaignDir = "campaigns";
inline constexpr std::string_view kCampaignFile = "campaign.toml";

struct CampaignSource {
    std::string quote;  // literal, in its original language
    LocalizedText work;
    std::string url;
};

struct CampaignChapter {
    std::string id;
    LocalizedText title;
    LocalizedText date;
    std::string scenario;  // file, relative to the campaign's folder
    std::string rival;     // empty: the menu's
    bool fog = false;
    LocalizedText history;
    std::vector<CampaignSource> sources;
};

struct Campaign {
    std::string id;  // name of the folder
    LocalizedText name;
    LocalizedText intro;
    std::vector<CampaignChapter> chapters;
    std::filesystem::path dir;
};

[[nodiscard]] std::expected<Campaign, std::string> parse_campaign(std::string_view text,
                                                                std::string_view source = "<memory>");

// All the campaigns in data_dir/campaigns, by id. Those that cannot be read, in errors.
[[nodiscard]] std::vector<Campaign> load_campaigns(const std::filesystem::path& data_dir,
                                                   std::vector<std::string>& errors);

// Chapters won, as "campaign/chapter".
struct CampaignProgress {
    std::vector<std::string> won;

    [[nodiscard]] bool has_won(std::string_view campaign, std::string_view chapter) const;
    void mark_won(std::string_view campaign, std::string_view chapter);
    // The first one can be played, and those that follow one that was won.
    [[nodiscard]] bool unlocked(const Campaign& c, std::size_t chapter) const;
};

[[nodiscard]] CampaignProgress parse_progress(std::string_view text);
[[nodiscard]] std::string progress_toml(const CampaignProgress& p);

}  // namespace realms::game
