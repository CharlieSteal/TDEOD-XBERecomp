#include "common/options.h"

#include <filesystem>
#include <system_error>

#include "app/app.h"
#include "core/log.h"

namespace game {

Options& Opt() {
    static Options options;
    return options;
}

// Bool and uint32 keys are applied from GameInfo::options before this runs.
// Read any other key from the toml::table here. A missing key keeps its default.
void Load(const void* table) { (void)table; }

// The SDK writes display, audio, and the options list, then calls this.
// Insert the other keys here. Leave the SDK keys as they are.
void Save(void* table) { (void)table; }

// Load has already applied the file, or left the built-in defaults when it was missing.
// One stat, and one save only in that missing case. A failure leaves startup on the defaults.
void WriteDefaults() {
    std::error_code ec;
    const std::filesystem::path path = app::ExeDir() / app::kGame.settings;
    if (std::filesystem::is_regular_file(path, ec)) return;
    if (!ec && std::filesystem::exists(path, ec)) {
        LOGR("%s: not a file, using built-in settings", app::kGame.settings);
        return;
    }
    app::Save();
    ec.clear();
    if (std::filesystem::is_regular_file(path, ec)) LOGR("%s: wrote defaults", app::kGame.settings);
    else LOGR("%s: could not write defaults, using built-in settings", app::kGame.settings);
}

}  // namespace game
