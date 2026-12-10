#include "common/options.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>

#include <toml++/toml.hpp>

#include "app/app.h"
#include "core/log.h"

namespace game {

Options& Opt() {
    static Options options;
    return options;
}

int HexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Sixteen hex digits, one byte per equipped slot. Anything else is left unset.
bool ParseEquipped(const std::string& text, uint8_t out[8]) {
    if (text.size() != 16) return false;
    for (int i = 0; i < 8; i++) {
        int hi = HexNibble(text[i * 2]);
        int lo = HexNibble(text[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = uint8_t((hi << 4) | lo);
    }
    return true;
}

std::string FormatEquipped(const uint8_t in[8]) {
    static const char kHex[] = "0123456789abcdef";
    std::string text(16, '0');
    for (int i = 0; i < 8; i++) {
        text[i * 2] = kHex[in[i] >> 4];
        text[i * 2 + 1] = kHex[in[i] & 0xF];
    }
    return text;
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
    if (shadow) {
        if (auto number = shadow->value<double>()) Opt().shadow_distance = SnapShadowDistance(float(*number));
        else if (auto whole = shadow->value<int64_t>()) Opt().shadow_distance = SnapShadowDistance(float(*whole));
        else Opt().shadow_distance = 1.0f;
    }
    const toml::node* strength = settings.get("ao_strength");
    if (strength) {
        float value = 1.0f;
        if (auto number = strength->value<double>()) value = float(*number);
        else if (auto whole = strength->value<int64_t>()) value = float(*whole);
        if (!std::isfinite(value)) value = 1.0f;
        Opt().ao_strength = std::clamp(value, 0.0f, 2.0f);
    }
    if (auto text = settings["equipped_feats"].value<std::string>()) {
        uint8_t slots[8];
        if (ParseEquipped(*text, slots)) {
            for (int i = 0; i < 8; i++) Opt().equipped_feats[i] = slots[i];
            Opt().have_equipped_feats = true;
        }
    }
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
    float strength = Opt().ao_strength;
    if (!std::isfinite(strength)) strength = 1.0f;
    strength = std::clamp(strength, 0.0f, 2.0f);
    Opt().ao_strength = strength;
    settings.insert("ao_strength", double(strength));
    if (Opt().have_equipped_feats) settings.insert("equipped_feats", FormatEquipped(Opt().equipped_feats));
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
