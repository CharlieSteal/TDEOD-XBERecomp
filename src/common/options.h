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
};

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
// After the SDK load. Writes settings.toml beside the exe when that file is missing.
void WriteDefaults();

}  // namespace game
