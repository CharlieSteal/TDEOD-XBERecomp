#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>

#include <imgui.h>

#include "app/app.h"
#include "audio/audio.h"
#include "common/menu.h"
#include "common/options.h"
#include "common/palette.h"

namespace menu {
namespace {

bool g_open = false;

// The default style, captured before any scale. ScaleAllSizes multiplies, so it is
// applied to this copy only when the chosen step changes. The font atlas stays as it is.
struct ScaleState {
    ImGuiStyle base;
    bool have = false;
    float applied = 1.0f;
};

ScaleState g_scale;

void UseScale(float scale) {
    if (!g_scale.have) {
        g_scale.base = ImGui::GetStyle();
        g_scale.have = true;
    }
    if (g_scale.applied == scale) return;
    ImGui::GetStyle() = g_scale.base;
    if (scale != 1.0f) ImGui::GetStyle().ScaleAllSizes(scale);
    ImGui::GetIO().FontGlobalScale = scale;
    g_scale.applied = scale;
}

ImVec4 Rgb(uint32_t rgb, float alpha = 1.0f) {
    return ImVec4(((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f, alpha);
}

// Pushed only while the panel is open. The title is the one yellow element. Tabs and
// controls are the green-grey plate. The logo red is not used here.
void PushStyle() {
    ImGui::PushStyleColor(ImGuiCol_WindowBg, Rgb(palette::kMetalDark));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Rgb(palette::kMetal));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, Rgb(palette::kMetal));
    ImGui::PushStyleColor(ImGuiCol_Border, Rgb(palette::kRust));
    ImGui::PushStyleColor(ImGuiCol_Separator, Rgb(palette::kRust));
    ImGui::PushStyleColor(ImGuiCol_Text, Rgb(palette::kStencil));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, Rgb(palette::kGunmetal));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, Rgb(palette::kMetalRaised));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, Rgb(palette::kGunmetal));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, Rgb(palette::kChrome));
    ImGui::PushStyleColor(ImGuiCol_Button, Rgb(palette::kMetalRaised));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Rgb(palette::kChrome));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, Rgb(palette::kChrome));
    ImGui::PushStyleColor(ImGuiCol_Header, Rgb(palette::kMetalRaised));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, Rgb(palette::kGunmetal));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, Rgb(palette::kChrome));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, Rgb(palette::kChrome));
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, Rgb(palette::kStencil));
    ImGui::PushStyleColor(ImGuiCol_CheckMark, Rgb(palette::kChrome));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, Rgb(palette::kMetal));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, Rgb(palette::kGunmetal));
    ImGui::PushStyleColor(ImGuiCol_Tab, Rgb(palette::kMetalDark));
    ImGui::PushStyleColor(ImGuiCol_TabHovered, Rgb(palette::kMetalRaised));
    ImGui::PushStyleColor(ImGuiCol_TabSelected, Rgb(palette::kMetalRaised));
    ImGui::PushStyleColor(ImGuiCol_TabSelectedOverline, Rgb(palette::kChrome));
    ImGui::PushStyleColor(ImGuiCol_TabDimmed, Rgb(palette::kMetalDark));
    ImGui::PushStyleColor(ImGuiCol_TabDimmedSelected, Rgb(palette::kMetal));
    ImGui::PushStyleColor(ImGuiCol_TabDimmedSelectedOverline, Rgb(palette::kChrome));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_TabRounding, 0.0f);
    float scale = g_scale.applied;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * scale, 14.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f * scale, 8.0f * scale));
}

void PopStyle() {
    ImGui::PopStyleVar(5);
    ImGui::PopStyleColor(28);
}

bool OnScreen(ImVec2 pos, ImVec2 size, ImVec2 view) {
    return pos.x >= -0.5f && pos.y >= -0.5f && pos.x + size.x <= view.x + 0.5f && pos.y + size.y <= view.y + 0.5f;
}

bool Covers(ImVec2 pos, ImVec2 size, ImVec2 item_min, ImVec2 item_max) {
    return pos.x < item_max.x && pos.x + size.x > item_min.x && pos.y < item_max.y && pos.y + size.y > item_min.y;
}

ImVec2 ClampTip(ImVec2 pos, ImVec2 size, ImVec2 view) {
    pos.x = std::clamp(pos.x, 0.0f, std::max(0.0f, view.x - size.x));
    pos.y = std::clamp(pos.y, 0.0f, std::max(0.0f, view.y - size.y));
    return pos;
}

float CoverArea(ImVec2 pos, ImVec2 size, ImVec2 item_min, ImVec2 item_max) {
    float x = std::max(0.0f, std::min(pos.x + size.x, item_max.x) - std::max(pos.x, item_min.x));
    float y = std::max(0.0f, std::min(pos.y + size.y, item_max.y) - std::max(pos.y, item_min.y));
    return x * y;
}

// Right, then left, then below, then above. The first spot that is fully on screen and
// clear of the control wins. If none does, the same order is clamped into the viewport,
// still skipping a spot that would land on the control.
ImVec2 PlaceTip(ImVec2 item_min, ImVec2 item_max, ImVec2 size, ImVec2 view, float gap) {
    float ih = item_max.y - item_min.y;
    ImVec2 spots[4] = {
        ImVec2(item_max.x + gap, item_min.y + (ih - size.y) * 0.5f),
        ImVec2(item_min.x - gap - size.x, item_min.y + (ih - size.y) * 0.5f),
        ImVec2(item_min.x, item_max.y + gap),
        ImVec2(item_min.x, item_min.y - gap - size.y),
    };
    for (ImVec2 pos : spots)
        if (OnScreen(pos, size, view) && !Covers(pos, size, item_min, item_max)) return pos;
    for (ImVec2 pos : spots) {
        pos = ClampTip(pos, size, view);
        if (!Covers(pos, size, item_min, item_max)) return pos;
    }
    ImVec2 best = ClampTip(spots[0], size, view);
    float least = CoverArea(best, size, item_min, item_max);
    for (int i = 1; i < 4; i++) {
        ImVec2 pos = ClampTip(spots[i], size, view);
        float area = CoverArea(pos, size, item_min, item_max);
        if (area < least) {
            least = area;
            best = pos;
        }
    }
    return best;
}

// The item rectangle includes the title and the control. The timer is not shared, so a
// new setting waits its own second. A combo popup blocks the hover, and the popup check
// drops the tip immediately even if the pointer is still over the closed frame.
void Tip(const char* text, bool combo = false) {
    if (!text || !text[0]) return;
    if (combo && ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) return;
    ImGuiStyle& style = ImGui::GetStyle();
    float delay = style.HoverDelayNormal;
    style.HoverDelayNormal = 1.0f;
    bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_NoSharedDelay);
    style.HoverDelayNormal = delay;
    if (!hovered) return;

    float scale = g_scale.applied;
    ImVec2 pad(10.0f * scale, 8.0f * scale);
    float border = style.WindowBorderSize;
    ImVec2 view = ImGui::GetIO().DisplaySize;
    float room = std::max(40.0f, view.x - 8.0f * scale);
    float wrap = std::min(280.0f * scale, std::max(40.0f, room - pad.x * 2.0f - border * 2.0f));
    ImVec2 text_size = ImGui::CalcTextSize(text, nullptr, false, wrap);
    ImVec2 size(std::ceil(text_size.x + pad.x * 2.0f + border * 2.0f + 2.0f),
                std::ceil(text_size.y + pad.y * 2.0f + border * 2.0f + 2.0f));
    size.x = std::min(size.x, std::max(1.0f, view.x));
    size.y = std::min(size.y, std::max(1.0f, view.y));
    ImVec2 pos = PlaceTip(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), size, view, 8.0f * scale);

    ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, pad);
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + wrap);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
    ImGui::PopStyleVar();
}

bool Combo(const char* label, int& index, const char* items, const char* tip = nullptr) {
    bool changed = ImGui::Combo(label, &index, items);
    Tip(tip, true);
    return changed;
}

void Check(const char* label, bool* value, const char* tip) {
    if (ImGui::Checkbox(label, value)) app::Save();
    Tip(tip);
}

void DisplayPage(app::Settings& s) {
    ImGui::Spacing();
    int mode = int(s.display_mode);
    if (Combo("Display mode", mode, "Fullscreen\0Borderless\0Windowed\0",
              "How the game window is shown. Changes apply right away. Exclusive fullscreen only applies when Width and Height are both set and differ from the desktop.\n\nDefault: Borderless")) {
        s.display_mode = app::DisplayMode(mode);
        app::ApplyDisplay();
        app::Save();
    }
    int width = int(s.width);
    int height = int(s.height);
    // The number is kept as it is typed. The window is moved when the field is left,
    // so a half-typed size does not resize the game on every digit.
    if (ImGui::InputInt("Width", &width)) s.width = uint32_t(std::clamp(width, 0, 16384));
    bool size = ImGui::IsItemDeactivatedAfterEdit();
    Tip("Window width in pixels. If Width or Height is 0, the desktop size is used for both.\n\nDefault: 0");
    if (ImGui::InputInt("Height", &height)) s.height = uint32_t(std::clamp(height, 0, 16384));
    size = ImGui::IsItemDeactivatedAfterEdit() || size;
    Tip("Window height in pixels. If Width or Height is 0, the desktop size is used for both.\n\nDefault: 0");
    if (size) {
        app::ApplyDisplay();
        app::Save();
    }
    int scale = int(s.render_percent);
    if (ImGui::SliderInt("Render scale", &scale, 20, 200, "%d%%")) s.render_percent = uint32_t(scale);
    if (ImGui::IsItemDeactivatedAfterEdit()) app::Save();
    Tip("How large the game is drawn before it is shown in the window. Lower can improve performance; higher looks sharper.\n\nDefault: 100%");
    int cap = int(s.fps_cap);
    if (ImGui::InputInt("Frame cap (Experimental)", &cap)) s.fps_cap = uint32_t(std::max(cap, 0));
    if (ImGui::IsItemDeactivatedAfterEdit()) app::Save();
    Tip("Limits frames drawn per second. 0 is uncapped; 1 matches your monitor. Any cap other than 60 is untested and may be unstable.\n\nDefault: 60");
    if (ImGui::Checkbox("VSync", &s.vsync)) app::Save();
    Tip("Matches the display to your monitor refresh to reduce tearing.\n\nDefault: On");
    int aspect = int(s.aspect);
    if (Combo("Aspect ratio", aspect, "4:3\0" "16:9\0",
              "The game's 4:3 or 16:9 layout. Picture fit updates right away. Menus need a game restart to apply.\n\nDefault: 16:9")) {
        s.aspect = app::Aspect(aspect);
        app::Save();
    }
    Check("Stretch", &s.stretch, "Fill the window with the picture. Off keeps the aspect ratio and adds black bars.\n\nDefault: Off");
    int fmv = int(s.fmv_aspect);
    if (Combo("FMV aspect", fmv, "Stretch\0" "4:3\0",
              "Movies are 4:3. Stretch fills the game picture (original widescreen behavior). 4:3 keeps the movie shape and centers it.\n\nDefault: Stretch")) {
        s.fmv_aspect = app::FmvAspect(fmv);
        app::Save();
    }
    int aa = int(s.anti_alias);
    if (Combo("Anti-aliasing", aa, "Off\0SMAA\0FXAA\0",
              "Smooths jagged edges before the picture is scaled up.\n\nDefault: Off")) {
        s.anti_alias = app::AntiAlias(aa);
        app::Save();
    }
    int occlusion = std::clamp(int(game::Opt().ambient_occlusion), 0, 2);
    if (Combo("Ambient occlusion", occlusion, "Off\0Low\0High\0",
              "Soft contact shadows where surfaces meet. Low is SSAO. High is GTAO, which is darker and may look better at a lower intensity. Off leaves the picture as the game drew it.\n\nDefault: Off")) {
        game::Opt().ambient_occlusion = uint32_t(occlusion);
        app::Save();
    }
    int strength = int(std::lround(std::clamp(game::Opt().ao_strength, 0.0f, 2.0f) * 100.0f));
    if (ImGui::SliderInt("Occlusion strength", &strength, 0, 200, "%d%%"))
        game::Opt().ao_strength = std::clamp(strength, 0, 200) / 100.0f;
    if (ImGui::IsItemDeactivatedAfterEdit()) app::Save();
    Tip("How strongly those contact shadows darken the scene. 100% is the normal amount.\n\nDefault: 100%");
    static const uint32_t kAniso[] = {0, 2, 4, 8, 16};
    const char* aniso_tip = "Sharpens textures viewed at an angle. Game default uses the game's original filtering.\n\nDefault: Game default";
    int aniso = -1;
    for (int i = 0; i < 5; i++)
        if (kAniso[i] == s.aniso) aniso = i;
    if (aniso < 0) {
        int value = int(s.aniso);
        if (ImGui::InputInt("Anisotropic filtering", &value)) {
            s.aniso = uint32_t(std::max(value, 0));
            app::Save();
        }
        Tip(aniso_tip);
    } else if (Combo("Anisotropic filtering", aniso, "Game default\0" "2x\0" "4x\0" "8x\0" "16x\0", aniso_tip)) {
        s.aniso = kAniso[aniso];
        app::Save();
    }
    int renderer = int(s.renderer);
    if (Combo("Renderer", renderer, "Direct3D 11\0Direct3D 12\0Vulkan\0",
              "Graphics API used to draw the game. Applies on the next frame. If the chosen one cannot start, another is tried.\n\nDefault: Direct3D 12 (Vulkan on Wine/Proton)")) {
        s.renderer = app::Renderer(renderer);
        app::Save();
    }
    Check("Max vehicle detail", &game::Opt().vehicle_lod,
          "Cars on screen use their highest level of detail. Off uses the game's original distant LOD models. May lower performance.\n\nDefault: Off");
    static const float kShadow[] = {1.0f, 2.0f, 3.0f, 4.0f};
    float reach = game::SnapShadowDistance(game::Opt().shadow_distance);
    int shadow = 0;
    for (int i = 0; i < 4; i++)
        if (kShadow[i] == reach) shadow = i;
    if (Combo("Shadow distance", shadow, "1x\0" "2x\0" "3x\0" "4x\0",
              "How far player and opponent car shadows stay visible. 1x matches the original game. Does not change track or prop shadows.\n\nDefault: 1x")) {
        game::Opt().shadow_distance = kShadow[shadow];
        app::Save();
    }
}

void OverlayScale() {
    static const float kSteps[] = {0.5f, 1.0f, 1.5f, 2.0f, 2.5f, 3.0f, 3.5f, 4.0f};
    float scale = game::SnapOverlayScale(game::Opt().overlay_scale);
    int index = int(std::lround(scale * 2.0f)) - 1;
    index = std::clamp(index, 0, 7);
    if (Combo("Overlay scale", index, "0.5x\0" "1x\0" "1.5x\0" "2x\0" "2.5x\0" "3x\0" "3.5x\0" "4x\0",
              "Size of this settings panel. 1x is the normal layout size.\n\nDefault: 1x")) {
        game::Opt().overlay_scale = kSteps[index];
        app::Save();
    }
}

void GeneralPage(app::Settings& s) {
    ImGui::Spacing();
    OverlayScale();
    int output = int(s.audio_output);
    if (Combo("Audio output", output, "Automatic\0Stereo\0" "5.1\0" "Mono\0",
              "Speaker layout for game audio. Automatic follows your system.\n\nDefault: Automatic")) {
        s.audio_output = uint32_t(std::clamp(output, 0, int(audio::kOutputMono)));
        audio::SetOutputMode(s.audio_output);
        app::Save();
    }
    Check("Pause game when overlay opens", &game::Opt().pause_on_overlay,
          "Pauses a live race when you open this panel. Does nothing in menus, or if the race is already paused.\n\nDefault: Off");
}

void EnhancementsPage() {
    ImGui::Spacing();
    Check("Apply saved volume at startup", &game::Opt().startup_volume,
          "Vanilla bug fix: Applies the saved volume levels for music, announcer, effects, and sound mode when the game starts.\n\nDefault: On");
    Check("Feats in career races", &game::Opt().career_feats,
          "Allow feats (unlockable gameplay modifiers) in career mode races. Enable them in the main menu.\n\nDefault: Off");
    Check("Remember equipped feats", &game::Opt().remember_feats,
          "Remembers which feats you had equipped and restores them when the game starts and whenever a profile loads. Does nothing if none were saved.\n\nDefault: Off");
    Check("Skip intro movies", &game::Opt().skip_intro,
          "Skips the logo reel and the random clip after it. The short menu intro still plays.\n\nDefault: Off");
    Check("Custom camera", &game::Opt().custom_camera,
          "Replaces the Far camera with a camera you can position and aim anywhere relative to the player car. The car is still drawn, so the driver's head and roof may block the view. The default values give the driver's point of view in the 'Top' vehicle.\n\nDefault: Off");
    if (!game::Opt().custom_camera) return;
    Check("Show driver", &game::Opt().camera_show_driver,
          "When looking forward, show the player car's driver. The steering wheel always stays. Other cars keep their drivers. Looking behind uses its own setting.\n\nDefault: On");
    Check("Show driver when looking behind", &game::Opt().camera_show_driver_behind,
          "When looking behind, show the player car's driver. Looking forward still uses Show driver. The steering wheel always stays.\n\nDefault: Off");
    auto tune = [](const char* label, float& value, const char* tip) {
        if (ImGui::SliderFloat(label, &value, -4.0f, 4.0f, "%.2f m")) value = std::clamp(value, -4.0f, 4.0f);
        if (ImGui::IsItemDeactivatedAfterEdit()) app::Save();
        Tip(tip);
    };
    auto aim = [](const char* label, float& value, const char* tip) {
        if (ImGui::SliderFloat(label, &value, -90.0f, 90.0f, "%.1f deg")) value = std::clamp(value, -90.0f, 90.0f);
        if (ImGui::IsItemDeactivatedAfterEdit()) app::Save();
        Tip(tip);
    };
    tune("Camera X", game::Opt().camera_x, "Meters to the car's right. Zero is no extra shift. Also camera_x in settings.toml.\n\nDefault: -0.02");
    tune("Camera Y", game::Opt().camera_y, "Meters up. Zero is no extra shift. Also camera_y in settings.toml.\n\nDefault: 0.03");
    tune("Camera Z", game::Opt().camera_z, "Meters forward. Zero is no extra shift. Also camera_z in settings.toml.\n\nDefault: 0.02");
    aim("Pan", game::Opt().camera_pan, "Yaw in degrees about the car's up axis. Positive looks toward the car's right. Zero is no extra turn. Also camera_pan in settings.toml.\n\nDefault: 0");
    aim("Tilt", game::Opt().camera_tilt, "Pitch in degrees about the car's right axis. Positive looks up. Zero is no extra pitch. Also camera_tilt in settings.toml.\n\nDefault: -0.1");
    aim("Rotate", game::Opt().camera_roll, "Rolls the view in degrees about the look direction. Positive rolls counter-clockwise. Zero is no extra roll. Also camera_roll in settings.toml.\n\nDefault: 0");
    Check("Lock camera to car", &game::Opt().camera_lock,
          "Locks the custom camera to the car when looking forward. Off uses the Far camera's default acceleration and rotation. The Look behind camera is always locked to the car regardless of this setting.\n\nDefault: On");
    if (ImGui::SliderFloat("Field of view", &game::Opt().camera_fov, 0.75f, 1.5f, "%.2f x"))
        game::Opt().camera_fov = std::clamp(game::Opt().camera_fov, 0.75f, 1.5f);
    if (ImGui::IsItemDeactivatedAfterEdit()) app::Save();
    Tip("Scales the view angle of the whole scene. 1 matches the game. Higher is wider. Also camera_fov in settings.toml.\n\nDefault: 0.96");
    if (ImGui::SliderFloat("Near clip", &game::Opt().camera_near, 0.0f, 1.0f, "%.2f m"))
        game::Opt().camera_near = std::clamp(game::Opt().camera_near, 0.0f, 1.0f);
    if (ImGui::IsItemDeactivatedAfterEdit()) app::Save();
    Tip("Near clip distance for the player car, in meters. 0 keeps the car's own value. Does not change the ground or other cars. Also camera_near in settings.toml.\n\nDefault: 0.20");
}

// ImGui truncates a constrained window size. At 1.5x, 2.5x and 3.5x the font height
// is a half pixel, so that truncation makes the content a fraction taller than the
// client area and a scrollbar appears. Rounding the size up covers that fraction.
void RoundWindowUp(ImGuiSizeCallbackData* data) {
    data->DesiredSize.x = std::ceil(data->DesiredSize.x);
    data->DesiredSize.y = std::ceil(data->DesiredSize.y);
}

void KeepOnScreen() {
    ImVec2 display = ImGui::GetIO().DisplaySize;
    ImVec2 size = ImGui::GetWindowSize();
    // A fraction past the edge is the same rounding. Shrinking it back would bring the scrollbar.
    bool overflow = size.x > display.x + 1.0f || size.y > display.y + 1.0f;
    float w = overflow ? std::min(size.x, display.x) : size.x;
    float h = overflow ? std::min(size.y, display.y) : size.y;
    if (w != size.x || h != size.y) ImGui::SetWindowSize(ImVec2(w, h));
    ImVec2 pos = ImGui::GetWindowPos();
    float x = std::clamp(pos.x, 0.0f, std::max(0.0f, display.x - w));
    float y = std::clamp(pos.y, 0.0f, std::max(0.0f, display.y - h));
    if (x != pos.x || y != pos.y) ImGui::SetWindowPos(ImVec2(x, y));
}

void Panel(double fps) {
    float scale = game::SnapOverlayScale(game::Opt().overlay_scale);
    UseScale(scale);
    ImGuiIO& io = ImGui::GetIO();
    float max_w = std::max(80.0f, io.DisplaySize.x - 8.0f);
    float max_h = std::max(60.0f, io.DisplaySize.y - 8.0f);
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x, 0.0f), ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(420.0f * scale, max_w), 0.0f), ImVec2(max_w, max_h), RoundWindowUp);
    PushStyle();
    if (ImGui::Begin("Settings", &g_open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse)) {
        KeepOnScreen();
        ImGui::PushStyleColor(ImGuiCol_Text, Rgb(palette::kLogoYellow));
        ImGui::TextUnformatted("SETTINGS");
        ImGui::PopStyleColor();
        ImGui::TextDisabled("F10 closes this panel. %.0f fps", fps);
        ImGui::Spacing();
        if (ImGui::BeginTabBar("overlay-tabs", ImGuiTabBarFlags_NoTooltip | ImGuiTabBarFlags_FittingPolicyResizeDown |
                                                    ImGuiTabBarFlags_DrawSelectedOverline)) {
            if (ImGui::BeginTabItem("General")) {
                GeneralPage(app::Get());
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Display")) {
                DisplayPage(app::Get());
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Controls")) {
                ImGui::Spacing();
                ImGui::TextDisabled("No options yet");
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Enhancements")) {
                EnhancementsPage();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
    PopStyle();
}

bool Focused() {
    HWND hwnd = static_cast<HWND>(app::Window());
    return hwnd && GetForegroundWindow() == hwnd;
}

}  // namespace

bool Open() { return g_open; }

void Draw(double fps) {
    // F10 is read here, not through ImGui, so a closed panel never takes a key.
    // The check is skipped while another window is in front, or that app's F10 would open it.
    bool down = Focused() && (GetAsyncKeyState(VK_F10) & 0x8000) != 0;
    static bool held = false;
    if (down && !held) g_open = !g_open;
    held = down;
    if (!g_open) {
        UseScale(1.0f);
        return;
    }
    Panel(fps);
}

}  // namespace menu
