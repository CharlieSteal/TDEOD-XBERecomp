#pragma once
#include <cstdint>

// Colors sampled from the title screen (1024x576). Averages of the wall and the logo,
// not the black side bars. Red and yellow are the two logo colors. They are never
// painted on the same control: a control uses the green-grey metal, or one logo color.

namespace palette {

constexpr uint32_t kMetalDark = 0x2A2A24;    // lower wall
constexpr uint32_t kMetal = 0x30342D;        // mid wall
constexpr uint32_t kMetalRaised = 0x3C3D36;  // green-grey band
constexpr uint32_t kRust = 0x56524F;         // weathered plate edge
constexpr uint32_t kGunmetal = 0x7B7D7C;     // upper plate
constexpr uint32_t kChrome = 0x929791;       // light green-grey plate, the control accent
constexpr uint32_t kStencil = 0xD2D3D5;      // the cores of "PRESS THE START BUTTON"
constexpr uint32_t kLogoYellow = 0xB0A316;   // Eve of Destruction letter body
constexpr uint32_t kLogoRed = 0xA11213;      // Test Drive oval. Not used next to the yellow.

// COLORREF is 0x00BBGGRR. This does not need windows.h.
constexpr uint32_t Bgr(uint32_t rgb) {
    return ((rgb & 0xFFu) << 16) | (rgb & 0xFF00u) | ((rgb >> 16) & 0xFFu);
}

}  // namespace palette
