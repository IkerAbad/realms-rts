#include "game/crash_report.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <format>
#include <fstream>

#include "game/replay.hpp"
#include "sim/world.hpp"

namespace realms::game {

namespace {

struct Current {
    const ReplayRecorder* recorder = nullptr;
    const sim::World* world = nullptr;
};

Current g_current;
std::filesystem::path g_root;
std::filesystem::path g_log;
CrashNotify g_notify = nullptr;
std::atomic<bool> g_writing{false};  // one report at a time (a crash inside another)

#if defined(_MSC_VER)
constexpr std::string_view kCompiler = "MSVC/clang-cl";
#elif defined(__clang__)
constexpr std::string_view kCompiler = "Clang";
#elif defined(__GNUC__)
constexpr std::string_view kCompiler = "GCC";
#else
constexpr std::string_view kCompiler = "unknown";
#endif

#ifdef NDEBUG
constexpr std::string_view kBuild = "optimizada";
#else
constexpr std::string_view kBuild = "debug";
#endif

std::string signal_name(int sig) {
    switch (sig) {
        case SIGSEGV:
            return "SIGSEGV (invalid memory access)";
        case SIGABRT:
            return "SIGABRT (abort, often an assertion)";
        case SIGFPE:
            return "SIGFPE (arithmetic error)";
        case SIGILL:
            return "SIGILL (invalid instruction)";
        default:
            return std::format("signal {}", sig);
    }
}

void on_signal(int sig) {
    write_crash_report(signal_name(sig));
    std::signal(sig, SIG_DFL);  // and ends as it would have ended
    std::raise(sig);
}

[[noreturn]] void on_terminate() {
    std::string reason = "std::terminate";
    if (const std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& ex) {
            reason = std::format("uncaught exception: {}", ex.what());
        } catch (...) {
            reason = "uncaught exception of unknown type";
        }
    }
    write_crash_report(reason);
    std::abort();
}

std::string time_stamp() {
    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    return std::format("{:%Y-%m-%d_%H-%M-%S}", now);
}

}  // namespace

CrashGuard::CrashGuard(const ReplayRecorder& recorder, const sim::World& world) noexcept {
    g_current = {&recorder, &world};
}

CrashGuard::~CrashGuard() {
    g_current = {};
}

void install_crash_handlers(const std::filesystem::path& report_root, const std::filesystem::path& log,
                            CrashNotify notify) {
    g_root = report_root;
    g_log = log;
    g_notify = notify;
    for (const int sig : {SIGSEGV, SIGABRT, SIGFPE, SIGILL}) {
        std::signal(sig, on_signal);
    }
    std::set_terminate(on_terminate);
}

std::optional<std::filesystem::path> write_crash_report(std::string_view reason) {
    if (g_writing.exchange(true)) {
        return std::nullopt;
    }
    std::optional<std::filesystem::path> out;
    try {
        if (g_notify != nullptr) {
            g_notify(reason);
        }
        std::filesystem::path dir = g_root / std::format("report-{}", time_stamp());
        // Two reports in the same second: another folder.
        for (int n = 2; std::filesystem::exists(dir); ++n) {
            dir = g_root / std::format("report-{}-{}", time_stamp(), n);
        }
        std::filesystem::create_directories(dir);
        std::ofstream txt(dir / "report.txt", std::ios::binary);
        txt << std::format("What happened: {}\nBuild: {}, {}\n", reason, kCompiler, kBuild);
        if (g_current.recorder != nullptr && g_current.world != nullptr) {
            const sim::World& w = *g_current.world;
            txt << std::format("Tick: {}\n", w.tick());
            const Replay replay = g_current.recorder->finish(w);
            if (save_replay(dir / "match.rep", replay)) {
                txt << "Replay: match.rep (realms --verify-replay match.rep plays it)\n";
            }
        } else {
            txt << "No match in progress.\n";
        }
        txt.close();
        std::error_code ec;
        if (!g_log.empty() && std::filesystem::exists(g_log)) {
            std::filesystem::copy_file(g_log, dir / "realms.log", std::filesystem::copy_options::overwrite_existing,
                                       ec);
        }
        out = dir;
    } catch (...) {
        // A report that fails must not hide the original failure.
    }
    g_writing = false;
    return out;
}

}  // namespace realms::game
