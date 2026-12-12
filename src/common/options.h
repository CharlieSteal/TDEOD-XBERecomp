#pragma once
#include <cmath>
#include <cstdint>

// Game settings in settings.toml, beside the executable. The SDK loads that file.
// A bool or uint32 is a field here and one entry in app::kGame.options.
// A float, string, or table is read in Load and written in Save.

namespace game {

struct Options {
    // F10 panel size. 1 is the designed size. Steps are halves from 0.5 through 4.
    float overlay_scale = 1.0f;
    // Cars already in the active list draw their finest loaded mesh. Off keeps the game's distance pick.
    bool vehicle_lod = false;
    // How far blob and track shadows stay visible, as a multiple of the original fade. 1 is the game.
    float shadow_distance = 1.0f;
    // On opening the F10 panel during a live race, send one Start press so the game pauses itself.
    bool pause_on_overlay = false;
    // After the profile is read at startup, push the saved music and announcer levels to the voices.
    bool startup_volume = true;
    // OR feat-mask bit 0 for one career race, then put the bit back. Action already does this itself.
    bool career_feats = false;
    // Skip logos.xmv and the random event clip that follows it. The menu eye-catch and picked clips still play.
    bool skip_intro = false;
    // Keep the eight equipped-feat slots in settings.toml and put them back when the feats screen builds.
    bool remember_feats = false;
    // Far camera moves to the driver's view. The game still draws the car. Off leaves Far alone.
    bool custom_camera = false;
    // Meters added in the car's axes. X is right, Y is up, Z is forward. Zero is no extra shift.
    // These defaults are the Top vehicle's driver point of view, on top of that base.
    float camera_x = -0.02f;
    float camera_y = 0.03f;
    float camera_z = 0.02f;
    // Degrees applied to that pose. Pan yaws about up, tilt pitches about right, roll is about the view.
    float camera_pan = 0.0f;
    float camera_tilt = -0.1f;
    float camera_roll = 0.0f;
    // The camera is rebuilt from the car matrix each frame. Off leaves the Far camera's chase smoothing.
    bool camera_lock = true;
    // Draw the driver's body while the custom camera looks forward. The steering wheel stays either way.
    bool camera_show_driver = true;
    // Draw the driver's body while the custom camera is looking behind. Off hides that mesh only then.
    bool camera_show_driver_behind = false;
    // 1 matches the game's field of view. Higher is wider.
    float camera_fov = 0.96f;
    // Meters. 0 keeps the game's near plane.
    float camera_near = 0.2f;
    // 0 off, 1 SSAO, 2 GTAO. Contact shadows from the scene depth, after the solid world and before the HUD.
    uint32_t ambient_occlusion = 0;
    // How strongly that result darkens the picture. 1 is the authored amount.
    float ao_strength = 1.0f;
    uint8_t equipped_feats[8] = {};
    bool have_equipped_feats = false;
};

// 1, 2, 3, or 4. A missing or non-numeric value stays 1. NaN stays 1. A tie stays on the lower step.
inline float SnapShadowDistance(float value) {
    if (!std::isfinite(value)) return 1.0f;
    const float steps[] = {1.0f, 2.0f, 3.0f, 4.0f};
    float best = 1.0f;
    float err = 1.0e9f;
    for (float step : steps) {
        float d = std::fabs(value - step);
        if (d < err) {
            err = d;
            best = step;
        }
    }
    return best;
}

// Nearest half from 0.5 to 4. A missing or non-numeric value stays 1. NaN stays 1.
inline float SnapOverlayScale(float value) {
    if (!std::isfinite(value)) return 1.0f;
    float step = std::round(value * 2.0f) * 0.5f;
    if (step < 0.5f) return 0.5f;
    if (step > 4.0f) return 4.0f;
    return step;
}

Options& Opt();
void Load(const void* table);
void Save(void* table);
// Re-reads the custom camera tune when settings.toml changes on disk.
void RefreshCameraTune();
// After the SDK load. Writes settings.toml beside the exe when that file is missing.
void WriteDefaults();

}  // namespace game
