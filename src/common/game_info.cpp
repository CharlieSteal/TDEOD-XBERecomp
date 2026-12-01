#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "app/app.h"
#include "core/input.h"
#include "kernel/kernel.h"

namespace {

// XINPUT_GAMEPAD_START. The menu stores this bit as the start press.
constexpr uint16_t kStart = 0x10;

// Enter is the guest START button. With no controller on port 1, the keyboard is that port,
// so the title opens it and the attract screen can be advanced.
void Pad(int port, input::Pad& pad) {
    if (port != 0) return;
    if (!pad.connected) pad.connected = true;
    if (GetAsyncKeyState(VK_RETURN) & 0x8000) pad.buttons |= kStart;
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
    .options = {}, // game settings kept in the settings file
    .load = nullptr, // reads more from the settings file's toml::table
    .save = nullptr, // writes more into it
    .init = nullptr, // after the settings load, before the window and boot
    .loaded = Loaded, // E: saves beside the executable
    .window = nullptr, // the game window is up
    .message = nullptr, // window messages first; true takes one
    .ui = nullptr, // ImGui drawing each frame
    .pad = Pad, // Enter is START on port 1
    .rumble = nullptr, // changes a rumble before it is set
};
