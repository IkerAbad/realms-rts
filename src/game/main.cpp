#include <exception>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/callback_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include "game/app.hpp"
#include "game/config.hpp"
#include "game/crash_report.hpp"
#include "platform/window.hpp"

namespace {

// Log to the console and to realms.log next to the executable (on Windows, when opened with a
// double click, the console closes with the program and its message is lost). Keeps the
// last error to show it in a window if start-up fails.
std::string g_last_error;

void setup_logging() {
    std::vector<spdlog::sink_ptr> sinks;
    sinks.push_back(std::make_shared<spdlog::sinks::stdout_color_sink_mt>());
    try {
        const auto path = std::filesystem::path(realms::platform::executable_dir()) / "realms.log";
        sinks.push_back(std::make_shared<spdlog::sinks::basic_file_sink_mt>(path.string(), true));
    } catch (const spdlog::spdlog_ex&) {
        // No write permission next to the executable: console only.
    }
    sinks.push_back(std::make_shared<spdlog::sinks::callback_sink_mt>([](const spdlog::details::log_msg& msg) {
        if (msg.level >= spdlog::level::err) {
            g_last_error.assign(msg.payload.data(), msg.payload.size());
        }
    }));
    auto logger = std::make_shared<spdlog::logger>("realms", sinks.begin(), sinks.end());
    logger->flush_on(spdlog::level::info);
    spdlog::set_default_logger(logger);
}

// Start-up error with a window: a dialog box that does not close by itself.
void show_error(const std::string& message) {
    const std::string text = message + "\n\nDetails in realms.log, next to realms.exe.";
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "realms: could not start", text.c_str(), nullptr);
}

int run(int argc, char** argv, bool& windowed) {
    const auto options = realms::game::parse_arguments(argc, argv);
    if (!options) {
        return 2;
    }
    windowed = !options->headless && options->verify_replay.empty();
    // Error reports (G3): a crash leaves a replay and a log.
    const std::filesystem::path exe_dir = realms::platform::executable_dir();
    realms::game::install_crash_handlers(
        options->report_dir.empty() ? exe_dir / realms::game::kReportDir : options->report_dir, exe_dir / "realms.log",
        [](std::string_view reason) {
            spdlog::error("Failure: {}. A report is written.", reason);
            spdlog::default_logger()->flush();
        });
    // Replays carry their own data: data/ is not read.
    if (!options->verify_replay.empty()) {
        return realms::game::run_verify_replay(options->verify_replay);
    }
    if (!options->replay.empty()) {
        return realms::game::run_replay(options->replay, options->max_frames);
    }
    if (!options->load.empty()) {
        return realms::game::run_load(options->load, options->max_frames);
    }
    const auto data = realms::game::load_game_data(options->data_dir);
    if (!data) {
        spdlog::error("Data: {}", data.error());
        return 1;
    }
    if (options->headless && (options->host_port || !options->join_host.empty())) {
        return realms::game::run_net_headless(*data, *options);
    }
    if (options->host_port || !options->join_host.empty()) {
        return realms::game::run_net_windowed(*data, *options);
    }
    if (options->headless) {
        return realms::game::run_headless(*data, options->headless_ticks, options->record, options->crash_at);
    }
    // With no frame limit (the normal case when opened), the menu; with one (smoke tests),
    // straight into a match.
    if (options->max_frames == 0) {
        return realms::game::run_interactive(*data, options->data_dir);
    }
    return realms::game::run_windowed(*data, options->max_frames);
}

}  // namespace

// SDL3 does not redefine main unless SDL_main.h is included, which is not needed here:
// the executable is a console one on Windows and the window is created by SDL_CreateWindow.
int main(int argc, char** argv) {
    setup_logging();
    bool windowed = true;
    int code = 0;
    try {
        code = run(argc, argv, windowed);
    } catch (const std::exception& e) {
        spdlog::error("Unhandled exception: {}", e.what());
        code = 3;
    }
    if (code != 0 && windowed) {
        show_error(g_last_error.empty() ? std::string("Unknown error (code ") + std::to_string(code) + ")"
                                        : g_last_error);
    }
    return code;
}
