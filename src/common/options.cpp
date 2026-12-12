#include "common/options.h"

#include <algorithm>
#include <chrono>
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

float ClampTune(float value) {
    if (!std::isfinite(value)) return 0.0f;
    return std::clamp(value, -8.0f, 8.0f);
}

float ClampFov(float value) {
    if (!std::isfinite(value)) return 1.0f;
    return std::clamp(value, 0.4f, 2.5f);
}

float ClampNear(float value) {
    if (!std::isfinite(value) || value <= 0.0f) return 0.0f;
    return std::clamp(value, 0.02f, 2.0f);
}

float ClampAngle(float value) {
    if (!std::isfinite(value)) return 0.0f;
    return std::clamp(value, -180.0f, 180.0f);
}

bool ReadTune(const toml::table& settings, const char* key, float& dst) {
    const toml::node* node = settings.get(key);
    if (!node) return false;
    if (auto number = node->value<double>()) dst = ClampTune(float(*number));
    else if (auto whole = node->value<int64_t>()) dst = ClampTune(float(*whole));
    else dst = 0.0f;
    return true;
}

bool ReadAngle(const toml::table& settings, const char* key, float& dst) {
    const toml::node* node = settings.get(key);
    if (!node) return false;
    if (auto number = node->value<double>()) dst = ClampAngle(float(*number));
    else if (auto whole = node->value<int64_t>()) dst = ClampAngle(float(*whole));
    else dst = 0.0f;
    return true;
}

bool ReadFlag(const toml::table& settings, const char* key, bool& dst) {
    const toml::node* node = settings.get(key);
    if (!node) return false;
    if (auto flag = node->value<bool>()) dst = *flag;
    else if (auto whole = node->value<int64_t>()) dst = *whole != 0;
    return true;
}

bool ReadScaled(const toml::table& settings, const char* key, float& dst, float (*clamp)(float)) {
    const toml::node* node = settings.get(key);
    if (!node) return false;
    if (auto number = node->value<double>()) dst = clamp(float(*number));
    else if (auto whole = node->value<int64_t>()) dst = clamp(float(*whole));
    else dst = clamp(0.0f);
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

// A file saved before the camera_* names still has seat_* / driver_seat. The new key wins.
// The old key is used only when the new one is absent.
void ReadMoved(const toml::table& settings, const char* key, const char* old, float& dst,
               bool (*read)(const toml::table&, const char*, float&)) {
    if (!read(settings, key, dst)) read(settings, old, dst);
}

void ReadMovedScaled(const toml::table& settings, const char* key, const char* old, float& dst, float (*clamp)(float)) {
    if (!ReadScaled(settings, key, dst, clamp)) ReadScaled(settings, old, dst, clamp);
}

void ReadMovedFlag(const toml::table& settings, const char* key, const char* old, bool& dst) {
    if (settings.contains(key)) {
        ReadFlag(settings, key, dst);
        return;
    }
    ReadFlag(settings, old, dst);
}

void ReadCamera(const toml::table& settings) {
    ReadMoved(settings, "camera_x", "seat_x", Opt().camera_x, ReadTune);
    ReadMoved(settings, "camera_y", "seat_y", Opt().camera_y, ReadTune);
    ReadMoved(settings, "camera_z", "seat_z", Opt().camera_z, ReadTune);
    ReadMoved(settings, "camera_pan", "seat_pan", Opt().camera_pan, ReadAngle);
    ReadMoved(settings, "camera_tilt", "seat_tilt", Opt().camera_tilt, ReadAngle);
    ReadMoved(settings, "camera_roll", "seat_roll", Opt().camera_roll, ReadAngle);
    ReadMovedScaled(settings, "camera_fov", "seat_fov", Opt().camera_fov, ClampFov);
    ReadMovedScaled(settings, "camera_near", "seat_near", Opt().camera_near, ClampNear);
    ReadMovedFlag(settings, "custom_camera", "driver_seat", Opt().custom_camera);
    ReadMovedFlag(settings, "camera_lock", "seat_lock", Opt().camera_lock);
    ReadMovedFlag(settings, "camera_show_driver", "seat_show_driver", Opt().camera_show_driver);
    ReadMovedFlag(settings, "camera_show_driver_behind", "seat_show_driver_behind", Opt().camera_show_driver_behind);
}

void DropOldCameraKeys(toml::table& settings) {
    const char* old[] = {"driver_seat", "seat_x",        "seat_y",
                         "seat_z",       "seat_pan",     "seat_tilt",
                         "seat_roll",    "seat_fov",     "seat_near",
                         "seat_lock",    "seat_show_driver", "seat_show_driver_behind"};
    for (const char* key : old) settings.erase(key);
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
    ReadCamera(settings);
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
    Opt().camera_x = ClampTune(Opt().camera_x);
    Opt().camera_y = ClampTune(Opt().camera_y);
    Opt().camera_z = ClampTune(Opt().camera_z);
    settings.insert("camera_x", double(Opt().camera_x));
    settings.insert("camera_y", double(Opt().camera_y));
    settings.insert("camera_z", double(Opt().camera_z));
    Opt().camera_pan = ClampAngle(Opt().camera_pan);
    Opt().camera_tilt = ClampAngle(Opt().camera_tilt);
    Opt().camera_roll = ClampAngle(Opt().camera_roll);
    settings.insert("camera_pan", double(Opt().camera_pan));
    settings.insert("camera_tilt", double(Opt().camera_tilt));
    settings.insert("camera_roll", double(Opt().camera_roll));
    Opt().camera_fov = ClampFov(Opt().camera_fov);
    Opt().camera_near = ClampNear(Opt().camera_near);
    settings.insert("camera_fov", double(Opt().camera_fov));
    settings.insert("camera_near", double(Opt().camera_near));
    DropOldCameraKeys(settings);
    if (Opt().have_equipped_feats) settings.insert("equipped_feats", FormatEquipped(Opt().equipped_feats));
}

// The camera sliders and a text edit of settings.toml both land here. The camera reads the fields every frame.
void RefreshCameraTune() {
    static auto last = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::milliseconds(250)) return;
    last = now;
    std::error_code ec;
    const std::filesystem::path path = app::ExeDir() / app::kGame.settings;
    auto mtime = std::filesystem::last_write_time(path, ec);
    if (ec) return;
    static std::filesystem::file_time_type seen{};
    static bool have = false;
    if (have && mtime == seen) return;
    seen = mtime;
    have = true;
    try {
        ReadCamera(toml::parse_file(path.string()));
    } catch (const toml::parse_error&) {
    }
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
