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

// Pushed only while the panel is open. The title is the one yellow element. Controls
// are the green-grey plate. The logo red is not used here.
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
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    float scale = g_scale.applied;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * scale, 14.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f * scale, 8.0f * scale));
}

void PopStyle() {
    ImGui::PopStyleVar(4);
    ImGui::PopStyleColor(21);
}

void Heading(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, Rgb(palette::kChrome));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::Separator();
}

bool Combo(const char* label, int& index, const char* items) {
    return ImGui::Combo(label, &index, items);
}

void DisplayPage(app::Settings& s) {
    Heading("DISPLAY");
    int mode = int(s.display_mode);
    if (Combo("Window", mode, "Fullscreen\0Borderless\0Windowed\0")) {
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
    if (ImGui::InputInt("Height", &height)) s.height = uint32_t(std::clamp(height, 0, 16384));
    size = ImGui::IsItemDeactivatedAfterEdit() || size;
    if (size) {
        app::ApplyDisplay();
        app::Save();
    }
    ImGui::TextDisabled("0 by 0 uses the desktop size.");
    int scale = int(s.render_percent);
    if (ImGui::SliderInt("Render scale", &scale, 20, 200, "%d%%")) s.render_percent = uint32_t(scale);
    if (ImGui::IsItemDeactivatedAfterEdit()) app::Save();
    int cap = int(s.fps_cap);
    if (ImGui::InputInt("Frame cap", &cap)) s.fps_cap = uint32_t(std::max(cap, 0));
    if (ImGui::IsItemDeactivatedAfterEdit()) app::Save();
    ImGui::TextDisabled("0 is unlimited. 1 follows the monitor.");
    if (ImGui::Checkbox("VSync", &s.vsync)) app::Save();
    int aspect = int(s.aspect);
    if (Combo("Aspect", aspect, "4:3\0" "16:9\0")) {
        s.aspect = app::Aspect(aspect);
        app::Save();
    }
    ImGui::TextDisabled("The game's own layout. It reads this at launch.");
    if (ImGui::Checkbox("Stretch", &s.stretch)) app::Save();
    ImGui::TextDisabled("Fills the window. Off keeps the aspect and adds bars.");
    int fmv = int(s.fmv_aspect);
    if (Combo("FMV aspect", fmv, "Stretch\0" "4:3\0")) {
        s.fmv_aspect = app::FmvAspect(fmv);
        app::Save();
    }
    ImGui::TextDisabled("Videos are 4:3. Stretch fills the game picture, as 16:9 mode did.");
    int aa = int(s.anti_alias);
    if (Combo("Anti-aliasing", aa, "Off\0SMAA\0FXAA\0")) {
        s.anti_alias = app::AntiAlias(aa);
        app::Save();
    }
    ImGui::TextDisabled("Smooths the frame before it is scaled. Off is the game.");
    static const uint32_t kAniso[] = {0, 2, 4, 8, 16};
    int aniso = -1;
    for (int i = 0; i < 5; i++)
        if (kAniso[i] == s.aniso) aniso = i;
    if (aniso < 0) {
        int value = int(s.aniso);
        if (ImGui::InputInt("Anisotropic filtering", &value)) {
            s.aniso = uint32_t(std::max(value, 0));
            app::Save();
        }
    } else if (Combo("Anisotropic filtering", aniso, "As the game asks\0" "2x\0" "4x\0" "8x\0" "16x\0")) {
        s.aniso = kAniso[aniso];
        app::Save();
    }
    int renderer = int(s.renderer);
    if (Combo("Renderer", renderer, "Direct3D 11\0Direct3D 12\0Vulkan\0")) {
        s.renderer = app::Renderer(renderer);
        app::Save();
    }
}

void AudioPage(app::Settings& s) {
    Heading("AUDIO");
    int output = int(s.audio_output);
    if (Combo("Output", output, "Automatic\0Stereo\0" "5.1\0" "Mono\0")) {
        s.audio_output = uint32_t(std::clamp(output, 0, int(audio::kOutputMono)));
        audio::SetOutputMode(s.audio_output);
        app::Save();
    }
}

void OverlayScale() {
    static const float kSteps[] = {0.5f, 1.0f, 1.5f, 2.0f, 2.5f, 3.0f, 3.5f, 4.0f};
    float scale = game::SnapOverlayScale(game::Opt().overlay_scale);
    int index = int(std::lround(scale * 2.0f)) - 1;
    index = std::clamp(index, 0, 7);
    if (Combo("Overlay scale", index, "0.5x\0" "1x\0" "1.5x\0" "2x\0" "2.5x\0" "3x\0" "3.5x\0" "4x\0")) {
        game::Opt().overlay_scale = kSteps[index];
        app::Save();
    }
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
        ImGui::TextDisabled("F10 closes this panel.  %.0f fps", fps);
        OverlayScale();
        ImGui::Spacing();
        DisplayPage(app::Get());
        ImGui::Spacing();
        AudioPage(app::Get());
        ImGui::Spacing();
        Heading("ENHANCEMENTS");
        if (ImGui::Checkbox("Vehicle LOD", &game::Opt().vehicle_lod)) app::Save();
        ImGui::TextDisabled("Cars on screen use their finest loaded mesh.");
        static const float kShadow[] = {1.0f, 2.0f, 3.0f, 4.0f};
        float reach = game::SnapShadowDistance(game::Opt().shadow_distance);
        int shadow = 0;
        for (int i = 0; i < 4; i++)
            if (kShadow[i] == reach) shadow = i;
        if (Combo("Shadow distance", shadow, "1x\0" "2x\0" "3x\0" "4x\0")) {
            game::Opt().shadow_distance = kShadow[shadow];
            app::Save();
        }
        ImGui::TextDisabled("Blob and track shadows stay visible farther. 1x is the game.");
        if (ImGui::Checkbox("Pause game when overlay opens", &game::Opt().pause_on_overlay)) app::Save();
        ImGui::TextDisabled("Sends Start once, only in a race that is not already paused.");
        if (ImGui::Checkbox("Apply saved volume at startup", &game::Opt().startup_volume)) app::Save();
        ImGui::TextDisabled("Pushes the saved music and announcer levels when the profile loads.");
        if (ImGui::Checkbox("Feats in career races", &game::Opt().career_feats)) app::Save();
        ImGui::TextDisabled("Allow feats (unlockable gameplay modifiers) in career mode races. Enable them in the main menu.");
        if (ImGui::Checkbox("Skip intro FMVs", &game::Opt().skip_intro)) app::Save();
        ImGui::TextDisabled("Skips the logo reel and the clip after it. The menu eye-catch still plays.");
        if (ImGui::Checkbox("Remember equipped feats", &game::Opt().remember_feats)) app::Save();
        ImGui::TextDisabled("Stores the eight feat slots in settings.toml and puts them back.");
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
