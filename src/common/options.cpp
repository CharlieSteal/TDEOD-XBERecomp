#include "common/options.h"

#include <filesystem>
#include <system_error>

#include <toml++/toml.hpp>

#include "app/app.h"
#include "core/log.h"

namespace game {

Options& Opt() {
    static Options options;
    return options;
}

// Bool and uint32 keys are applied from GameInfo::options before this runs.
// A missing overlay_scale stays 1. A number that is not one of the steps snaps to the nearest.
void Load(const void* table) {
    const toml::table& settings = *static_cast<const toml::table*>(table);
    const toml::node* node = settings.get("overlay_scale");
    if (node) {
        if (auto number = node->value<double>()) Opt().overlay_scale = SnapOverlayScale(float(*number));
        else if (auto whole = node->value<int64_t>()) Opt().overlay_scale = SnapOverlayScale(float(*whole));
        else Opt().overlay_scale = 1.0f;
    }
    const toml::node* shadow = settings.get("shadow_distance");
    if (!shadow) return;
    if (auto number = shadow->value<double>()) Opt().shadow_distance = SnapShadowDistance(float(*number));
    else if (auto whole = shadow->value<int64_t>()) Opt().shadow_distance = SnapShadowDistance(float(*whole));
    else Opt().shadow_distance = 1.0f;
}

// The SDK writes display, audio, and the options list, then calls this.
void Save(void* table) {
    toml::table& settings = *static_cast<toml::table*>(table);
    float scale = SnapOverlayScale(Opt().overlay_scale);
    Opt().overlay_scale = scale;
    settings.insert("overlay_scale", double(scale));
    float shadow = SnapShadowDistance(Opt().shadow_distance);
    Opt().shadow_distance = shadow;
    settings.insert("shadow_distance", double(shadow));
}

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
