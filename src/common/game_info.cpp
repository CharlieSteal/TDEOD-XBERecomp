#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "app/app.h"
#include "common/menu.h"
#include "common/options.h"
#include "core/input.h"
#include "kernel/kernel.h"

namespace {

// Xbox digital buttons, in the order the host report stores them.
constexpr uint16_t kDpadUp = 0x01;
constexpr uint16_t kDpadDown = 0x02;
constexpr uint16_t kDpadLeft = 0x04;
constexpr uint16_t kDpadRight = 0x08;
constexpr uint16_t kStart = 0x10;  // XINPUT_GAMEPAD_START. The menu stores this bit as the start press.
constexpr uint16_t kBack = 0x20;   // XINPUT_GAMEPAD_BACK, the Xbox Select button.

// analog[8] is A, B, X, Y, black, white, left trigger, right trigger.
constexpr int kA = 0, kB = 1, kX = 2, kY = 3, kBlack = 4, kWhite = 5, kLeftTrigger = 6, kRightTrigger = 7;

bool KeyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

// The game window has to be the foreground window. GetAsyncKeyState is process-wide, so a key
// held in another app would otherwise reach the guest.
bool GameFocused() {
    HWND hwnd = static_cast<HWND>(app::Window());
    return hwnd && GetForegroundWindow() == hwnd;
}

void Hold(uint8_t& analog) { analog = 0xFF; }

// Port 1. A controller on that port is left as SDL read it; these keys are added.
// With no controller, the keyboard is the port, so the title opens it.
// Each SDL pad stays on its own port. Folding them together broke menus and would
// break split-screen. W is the right trigger and also d-pad up. S is the left
// trigger and also d-pad down. A and D are d-pad left and right. The sticks have no keys.
void Pad(int port, input::Pad& pad) {
    if (port != 0) return;
    // The settings panel is using the keyboard. Leave the controller as SDL read it.
    if (menu::Open()) return;
    if (!pad.connected) pad.connected = true;
    if (!GameFocused()) return;
    if (KeyDown(VK_RETURN) || KeyDown(VK_ESCAPE)) pad.buttons |= kStart;
    if (KeyDown(VK_RSHIFT)) pad.buttons |= kBack;
    if (KeyDown(VK_UP) || KeyDown('W')) pad.buttons |= kDpadUp;
    if (KeyDown(VK_DOWN) || KeyDown('S')) pad.buttons |= kDpadDown;
    if (KeyDown(VK_LEFT) || KeyDown('A')) pad.buttons |= kDpadLeft;
    if (KeyDown(VK_RIGHT) || KeyDown('D')) pad.buttons |= kDpadRight;
    if (KeyDown(VK_SPACE)) Hold(pad.analog[kA]);
    if (KeyDown(VK_BACK)) Hold(pad.analog[kB]);
    if (KeyDown(VK_LSHIFT)) Hold(pad.analog[kX]);
    if (KeyDown('C')) Hold(pad.analog[kY]);
    if (KeyDown('Q')) Hold(pad.analog[kBlack]);
    if (KeyDown('E')) Hold(pad.analog[kWhite]);
    if (KeyDown('S')) Hold(pad.analog[kLeftTrigger]);
    if (KeyDown('W')) Hold(pad.analog[kRightTrigger]);
}

// E: is the save partition (UDATA and TDATA). It is the saves folder beside the executable.
void Loaded() {
    std::string name = "saves";
    if (app::Instance() > 1) name += std::to_string(app::Instance());
    kernel::SetSaveRoot((app::ExeDir() / name).string());
}

}  // namespace

// what the runtime asks of the game; strings must be set, hooks may stay null
const app::GameInfo app::kGame = {
    .title = L"Test Drive: Eve of Destruction - XBE Recomp", // window and splash
    .short_title = L"TDEOD", // message boxes
    .name = L"TDEOD", // window classes, crash dumps, handover event
    .log = "tdeod", // log file prefix
    .settings = "settings.toml", // settings file beside the exe
    .splash = L"splash", // optional splash.png or splash.bmp beside the exe
    .missing = L"Put the game in the assets folder: its disc image (.iso), or default.xbe with its folders beside it.",
    .images = {{"default.xbe", "TDEOD"}}, // each recompiled xbe and its exe, for title launches
    .options = {}, // bool and uint32 fields on game::Options, one entry each
    .load = game::Load, // floats, strings, and tables in settings.toml
    .save = game::Save, // writes those keys back; display and audio stay with the SDK
    .init = game::WriteDefaults, // settings.toml beside the exe, when the startup load found none
    .loaded = Loaded, // E: saves beside the executable
    .window = nullptr, // the game window is up
    .message = nullptr, // window messages first; true takes one
    .ui = menu::Draw, // F10 settings, ImGui. Closed, this only watches for the key.
    .pad = Pad, // keyboard added on port 1 while the game window is in front
    .rumble = nullptr, // changes a rumble before it is set
};
