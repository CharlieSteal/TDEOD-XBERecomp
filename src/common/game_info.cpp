#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <chrono>
#include <cstring>
#include <mutex>

#include "app/app.h"
#include "common/menu.h"
#include "common/options.h"
#include "core/input.h"
#include "core/log.h"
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

// Buttons and triggers that were down while the panel was open stay hidden until they
// come back up. Reporting them again on close would be a new press. Sticks are a
// position, so they go back to where the player is holding them.
struct Quiet {
    uint16_t buttons = 0;
    uint8_t analog[8] = {};
};

std::mutex g_quiet_lock;
Quiet g_quiet[4];

// A live race has a world loaded and physics running. Menus, movies and the front end
// leave the world pointer clear; the session log shows it go non-zero only for a race
// and clear again at the race-end unload. 0x24B670 is the physics pause.
// 0x2AE328 is initialised to -1 (every pad is posted). A race locks one port only when
// 0x234F54 is 1. Career and action leave it at -1, so Start goes to the first pad,
// which is the pad the poller still reads. A locked port gets Start on that port only.
bool LiveRace(int& port) {
    if (*static_cast<uint8_t*>(kernel::HostPtr(0x24B670)) != 0) return false;
    if (kernel::R32(0x2BED4C) == 0 && *static_cast<uint8_t*>(kernel::HostPtr(0x22B674)) == 0) return false;
    int32_t owner = static_cast<int32_t>(kernel::R32(0x2AE328));
    port = (owner >= 0 && owner <= 3) ? owner : 0;
    return true;
}

bool g_was_open = false;
int g_start_port = -1;
std::chrono::steady_clock::time_point g_start_until{};

void HideHeld(int port, input::Pad& pad, bool open) {
    Quiet& q = g_quiet[port];
    if (open) {
        q.buttons |= pad.buttons;
        for (int i = 0; i < 8; i++)
            if (pad.analog[i]) q.analog[i] = 1;
        pad.buttons = 0;
        std::memset(pad.analog, 0, sizeof(pad.analog));
        pad.lx = pad.ly = pad.rx = pad.ry = 0;
        return;
    }
    uint16_t physical = pad.buttons;
    pad.buttons &= uint16_t(~q.buttons);
    q.buttons &= physical;
    for (int i = 0; i < 8; i++) {
        if (!q.analog[i]) continue;
        if (pad.analog[i]) pad.analog[i] = 0;
        else q.analog[i] = 0;
    }
}

// Port 1. A controller on that port is left as SDL read it; these keys are added.
// With no controller, the keyboard is the port, so the title opens it.
// Each SDL pad stays on its own port. Folding them together broke menus and would
// break split-screen. W is the right trigger and also d-pad up. S is the left
// trigger and also d-pad down. A and D are d-pad left and right. The sticks have no keys.
// While the settings panel is open every port reports a released pad. The panel's own
// controller navigation reads the host pad, not this report.
void Pad(int port, input::Pad& pad) {
    if (port < 0 || port > 3) return;
    bool open = menu::Open();
    {
        std::lock_guard<std::mutex> lock(g_quiet_lock);
        if (open && !g_was_open && game::Opt().pause_on_overlay) {
            uint32_t loop = *static_cast<uint8_t*>(kernel::HostPtr(0x22B6F8));
            uint32_t paused = *static_cast<uint8_t*>(kernel::HostPtr(0x24B670));
            uint32_t owner = kernel::R32(0x2AE328);
            uint32_t world = kernel::R32(0x2BED4C);
            uint32_t loaded = *static_cast<uint8_t*>(kernel::HostPtr(0x22B674));
            int target = -1;
            bool race = LiveRace(target);
            if (race) {
                g_start_port = target;
                // The poller posts Start on the rising edge against the latch at pad+0xC8.
                // Holding it across a few frames is one press; the release is the latch clearing.
                g_start_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
            } else {
                g_start_port = -1;
            }
            LOGR("pause: open loop %u paused %u port %08X world %08X loaded %u start %d", loop, paused, owner, world,
                 loaded, g_start_port);
        }
        if (!open) g_start_port = -1;
        g_was_open = open;
        HideHeld(port, pad, open);
        if (open && port == g_start_port && std::chrono::steady_clock::now() < g_start_until) {
            pad.connected = true;
            pad.buttons |= kStart;
        }
    }
    if (open || port != 0) return;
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
    .options = {{"vehicle_lod", &game::Opt().vehicle_lod, nullptr},
                {"pause_on_overlay", &game::Opt().pause_on_overlay, nullptr},
                {"startup_volume", &game::Opt().startup_volume, nullptr},
                {"career_feats", &game::Opt().career_feats, nullptr},
                {"skip_intro", &game::Opt().skip_intro, nullptr},
                {"remember_feats", &game::Opt().remember_feats, nullptr},
                {"custom_camera", &game::Opt().custom_camera, nullptr},
                {"camera_lock", &game::Opt().camera_lock, nullptr},
                {"camera_show_driver", &game::Opt().camera_show_driver, nullptr},
                {"camera_show_driver_behind", &game::Opt().camera_show_driver_behind, nullptr},
                {"ambient_occlusion", nullptr, &game::Opt().ambient_occlusion}}, // bools and the occlusion mode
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
