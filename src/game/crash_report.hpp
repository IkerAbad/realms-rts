#pragma once

// Error report (G3). On a crash (memory violation signal, abort, an
// exception nobody catches) or a desynchronisation, a folder
// reports/report-<date>/ is written next to the executable with:
//
//   match.rep  the replay up to that moment (it plays with --replay or
//                   --verify-replay: the failure can be repeated on another machine)
//   realms.log         the log
//   report.txt     what happened, at which tick and with which version
//
// On a signal not everything is safe to do; it is a last attempt, and afterwards the
// program ends as it would have done.

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace realms::sim {
class World;
}

namespace realms::game {

class ReplayRecorder;

inline constexpr std::string_view kReportDir = "reports";

// The match in progress, for the report: while it lives, a report includes its replay.
class CrashGuard {
public:
    CrashGuard(const ReplayRecorder& recorder, const sim::World& world) noexcept;
    ~CrashGuard();
    CrashGuard(const CrashGuard&) = delete;
    CrashGuard& operator=(const CrashGuard&) = delete;
    CrashGuard(CrashGuard&&) = delete;
    CrashGuard& operator=(CrashGuard&&) = delete;
};

// Signals and std::terminate write the report in report_root; log is the log to
// copy. notify, if any, notes the failure in the log and flushes it to disk before
// copying it (this library does not use spdlog). It is called once at start-up.
using CrashNotify = void (*)(std::string_view reason);
void install_crash_handlers(const std::filesystem::path& report_root, const std::filesystem::path& log,
                            CrashNotify notify = nullptr);

// Writes the report now (also for failures that do not bring the program down, such as a
// desynchronisation). Returns the folder, or nothing if it could not.
std::optional<std::filesystem::path> write_crash_report(std::string_view reason);

}  // namespace realms::game
