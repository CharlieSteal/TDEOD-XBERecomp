#include "app/app.h"
#include "common/options.h"
#include "core/log.h"
#include "cpu/x86_ops.h"
#include "gpu/texture.h"
#include "kernel/kernel.h"
#include "xdk/d3d8.h"
#include "xdk/dsound.h"

#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

namespace {

// Set when a frame is shown. The player's next busy check takes it, which is the
// signal to decode into the other surface. The hardware raises that signal when
// the field count moves on; the check runs in the same call, before any field can.
std::atomic<uint32_t> g_overlay_busy{0};

// GetDisplayFieldStatus (0x1C9260) reads the field counter at device + 0x1DE8.
// The overlay update stores that count at +0x2410, and the player calls the overlay
// busy while the two differ, which is how it gets its other surface back. Nothing
// else advances the counter, so the movie stays on the frame it has already shown.
void StartMovieClock() {
    static std::once_flag once;
    std::call_once(once, [] {
        constexpr uint32_t kDevicePtr = 0x1DAC98;
        uint32_t dev = kernel::R32(kDevicePtr);
        bool hz60 = dev && (kernel::R32(dev + 0x1DDC) & 0x400000);
        std::thread([hz60] {
            auto period = std::chrono::microseconds(hz60 ? 16667 : 20000);
            auto next = std::chrono::steady_clock::now();
            for (;;) {
                next += period;
                std::this_thread::sleep_until(next);
                if (std::chrono::steady_clock::now() - next > std::chrono::milliseconds(50))
                    next = std::chrono::steady_clock::now();
                uint32_t dev = kernel::R32(kDevicePtr);
                if (!dev) continue;
                kernel::W32(dev + 0x1DE8, kernel::R32(dev + 0x1DE8) + 1);
            }
        }).detach();
    });
}

// The slider and the voice are different stores. Load fills the slider. The music stream is told
// only when the setting changes, and the create-time call looks at object + 0x8012C, which is still
// null (the stream itself is at + 0x80124). The announcer stream reads the spotter slider.
// The saved announcer level is sound_mode. spotter_volume is not a volume setting.
constexpr uint32_t kMusicSlider = 0x290D84;
constexpr uint32_t kMusicLevel = 0x21E924;
constexpr uint32_t kMusicObj = 0x289520;
constexpr uint32_t kSpotterSlider = 0x290D78;
constexpr uint32_t kSpotterObj = 0x2BF928;
constexpr uint32_t kEffectsSlider = 0x290D98;
constexpr uint32_t kMusicKey = 0x2073EC;
constexpr uint32_t kSpotterKey = 0x203D5C;
constexpr uint32_t kEffectsKey = 0x1E35D8;
constexpr uint32_t kEnabledKey = 0x20D81C;
constexpr uint32_t kSoundKey = 0x207A48;   // announcer level, one tenth per step, saved as sound_mode
constexpr uint32_t kEffectsLevel = 0x21E934;
constexpr uint32_t kFidelityKey = 0x20D810;
constexpr uint32_t kQualityKey = 0x207A54;
constexpr uint32_t kTireKey = 0x20D804;
constexpr uint32_t kVideoKey = 0x203D6C;
constexpr uint32_t kRaceKey = 0x207E4C;
constexpr uint32_t kFidelity = 0x290D7C;
constexpr uint32_t kQuality = 0x290D94;
constexpr uint32_t kTireSlider = 0x290D90;
constexpr uint32_t kVideoSlider = 0x290D8C;
constexpr uint32_t kRaceEnabled = 0x290D88;
constexpr uint32_t kRaceGain = 0x21FB84;     // what a race start copies into the race stream
constexpr uint32_t kRaceEnabledLive = 0x21FB80;

bool g_volumes_loaded = false;

void LevelOn(uint32_t stream, float gain) {
    if (stream) dsound::SetLevel(stream, gain);
}

void ApplyMusic() {
    uint8_t enabled = *static_cast<uint8_t*>(kernel::HostPtr(0x290D80));
    // The game turns a gain above 1 into full volume, so 2 and 1 sound the same. Off is silence.
    float gain = enabled ? std::bit_cast<float>(kernel::R32(kMusicSlider)) : 0.0f;
    kernel::W32(kMusicLevel, std::bit_cast<uint32_t>(gain));
    uint32_t obj = kernel::R32(kMusicObj);
    if (!obj) return;
    LevelOn(kernel::R32(obj + 0x80124), gain);
    for (uint32_t i = 0; i < 4; i++) LevelOn(kernel::R32(obj + 0x80128 + i * 4), gain);
}

void ApplySpotter() {
    uint32_t obj = kernel::R32(kSpotterObj);
    if (!obj) return;
    LevelOn(kernel::R32(obj + 4), std::bit_cast<float>(kernel::R32(kSpotterSlider)));
}

}  // namespace

// Boot plays logos.xmv, then one random event clip, from sub_00011100. Those two calls
// return to 0x114D7 and 0x114E4. The menu eye-catch and a clip picked from a menu use other callers.
X86_EXTERN_FUNC(__imp__sub_0010B490);
X86_FUNC(sub_0010B490) {
    uint32_t back = kernel::R32(ctx.esp);
    if (game::Opt().skip_intro && (back == 0x114D7u || back == 0x114E4u)) {
        LOGR("movie: skipped intro at %08X", back);
        kernel::Return(ctx, 1, 0);
        return;
    }
    __imp__sub_0010B490(ctx, base);
}

// The title's debug print ends in int 0x2D / int3. A release run has no
// debugger to swallow that, so the recompiler treats it as a fatal trap.
// Log the string and return.
X86_FUNC(sub_0016F269) {
    (void)base;
    std::string text = kernel::ReadCString(kernel::R32(ctx.esp + 4));
    LOGR("debug: %s", text.c_str());
    kernel::Return(ctx, 0, 1);
}

// The decoder decodes the next picture as soon as it is asked, and if that picture is not due yet
// it throws the picture away and decodes the one after. The player asks every few milliseconds, so
// most pictures never reach the screen. Hold the call until the picture it already parsed is due.
X86_EXTERN_FUNC(__imp__sub_001A1312);

static uint32_t MovieMs(uint32_t movie) {
    uint64_t start = (uint64_t(kernel::R32(movie + 0xB4)) << 32) | kernel::R32(movie + 0xB0);
    if (!start) return 0;
    uint64_t now = x86_rdtsc();
    if (now < start) return 0;
    uint32_t div = kernel::R32(0x1C87F0);
    if (!div) div = 733000;
    return uint32_t((now - start) / div);
}

X86_FUNC(sub_001A1312) {
    uint32_t movie = kernel::R32(ctx.esp + 4);
    uint32_t status_ptr = kernel::R32(ctx.esp + 12);
    // The clock starts inside this call, so holding before that leaves the movie at the first picture.
    bool clock = kernel::R32(movie + 0xB0) || kernel::R32(movie + 0xB4);
    if (clock && kernel::R32(movie + 0xE8) == 1) {
        uint32_t next = kernel::R32(movie + 0xF8);
        if (next == 0xFFFFFFFFu) next = kernel::R32(movie + 0xE4) + 33;
        // A normal frame. logos.xmv also stamps pictures for much longer (the Monster Games
        // section, up to 2169 ms). Holding those waits out the gap with nothing on screen.
        int32_t wait = int32_t(next) - int32_t(MovieMs(movie));
        if (wait > 4 && wait < 80) {
            if (status_ptr) kernel::W32(status_ptr, 0);
            kernel::Return(ctx, 0, 4);
            return;
        }
    }
    __imp__sub_001A1312(ctx, base);
}

// Picture clock. The game DLL from the previous link still imports it. The only caller
// is the show loop at 0x1A10B6. The queued time is
// [ebp-0x10]. The loop compares it unsigned with the clock: a negative time, which is
// what a frame gets once the audio sync offset at movie + 0xC8 pulls a stamp below
// zero, looks like it is not due for another 49 days. The frame stays the pending
// surface, the next decode is handed no surface, and the clip stops. A negative time
// is already due. Put the clock there so this call shows it.
X86_EXTERN_FUNC(__imp__sub_001A198F);
X86_FUNC(sub_001A198F) {
    uint32_t back = kernel::R32(ctx.esp);
    uint32_t frame = ctx.ebp;
    int32_t next = back == 0x1A10BBu ? int32_t(kernel::R32(frame - 0x10)) : 0;
    __imp__sub_001A198F(ctx, base);
    if (back != 0x1A10BBu || next >= 0) return;
    kernel::W32(frame - 0x10, ctx.eax);
    static bool logged = false;
    if (!logged) {
        logged = true;
        LOGR("movie: frame time %d shown at %u", next, ctx.eax);
    }
}

// The panel record's first four integers are a rectangle on the 512x256 paint canvas
// (the decklid is 27,6,111,28), not a position on the 640x480 screen. The shop camera
// frames that panel in the view above the bottom bar, so the cursor's fraction of the
// panel is that fraction of the view. The draw then treats +4 and +8 as screen pixels.
constexpr int kPaintViewL = 170;
constexpr int kPaintViewT = 36;
constexpr int kPaintViewR = 470;
constexpr int kPaintViewB = 330;

int32_t RoundHalf(float v) { return int32_t(std::trunc(v >= 0.0f ? v + 0.5f : v - 0.5f)); }

float StickFraction(float offset, int32_t span) {
    float f = span > 0 ? offset / float(span) : 0.0f;
    if (f < 0.0f) return 0.0f;
    if (f > 1.0f) return 1.0f;
    return f;
}

// screen_x = (+4 - width/2) + size/2, screen_y = (height/2 - +8) - size/2.
// Size stays 0, so +4/+8 are the screen pixel shifted by half the guest resolution.
void WriteCursorScreen(uint32_t obj, int32_t sx, int32_t sy) {
    int32_t gw = int32_t(kernel::R32(0x2972F8));
    int32_t gh = int32_t(kernel::R32(0x297304));
    if (gw < 2) gw = 640;
    if (gh < 2) gh = 480;
    kernel::W32(obj + 4, uint32_t(sx + gw / 2));
    kernel::W32(obj + 8, uint32_t(gh / 2 - sy));
    kernel::W32(obj + 0xC, 0);
    kernel::W32(obj + 0x10, 0);
}

// SprayControl::Draw. +4/+8 are the screen pixel the arrows and the brush picture use.
void PlacePaintCursor(uint32_t spray) {
    uint32_t kit = kernel::R32(0x2BF6AC);
    uint32_t loc = kit ? kernel::R32(kit + 0xEC) : 0;
    uint32_t index = loc ? kernel::R32(loc + 0x170) : 0;
    if (!loc || index >= 16) return;
    uint32_t rec = loc + 4 + index * 0x34;
    int32_t x0 = int32_t(kernel::R32(rec));
    int32_t y0 = int32_t(kernel::R32(rec + 4));
    int32_t x1 = int32_t(kernel::R32(rec + 8));
    int32_t y1 = int32_t(kernel::R32(rec + 12));
    float cx = std::bit_cast<float>(kernel::R32(spray + 0x1C));
    float cy = std::bit_cast<float>(kernel::R32(spray + 0x20));
    // 0x109240 paints at panel origin + this float. The fraction is across the panel.
    float fx = StickFraction(cx, x1 - x0);
    float fy = StickFraction(cy, y1 - y0);
    int32_t sx = kPaintViewL + RoundHalf((kPaintViewR - kPaintViewL) * fx);
    int32_t sy = kPaintViewT + RoundHalf((kPaintViewB - kPaintViewT) * fy);
    // The draw subtracts half of 640x480 from +4 and +8, so the stored integers
    // are the screen pixel plus that half.
    WriteCursorScreen(spray, sx, sy);
    static int logged = 0;
    if (logged < 4) {
        logged++;
        LOGR("paint cursor: images %08X %08X brush %08X panel %d,%d,%d,%d at %d,%d",
             kernel::R32(spray + 0x100), kernel::R32(spray + 0x104), kernel::R32(spray + 0xF8), x0, y0, x1, y1, sx,
             sy);
    }
}

X86_EXTERN_FUNC(__imp__sub_00108120);
X86_FUNC(sub_00108120) {
    static int seen = 0;
    if (seen < 2) {
        seen++;
        LOGR("paint spraycontrol draw ecx %08X", ctx.ecx);
    }
    uint32_t spray = ctx.ecx;
    uint32_t saved_x = kernel::R32(spray + 4);
    uint32_t saved_y = kernel::R32(spray + 8);
    uint32_t saved_w = kernel::R32(spray + 0xC);
    uint32_t saved_h = kernel::R32(spray + 0x10);
    PlacePaintCursor(spray);
    __imp__sub_00108120(ctx, base);
    kernel::W32(spray + 4, saved_x);
    kernel::W32(spray + 8, saved_y);
    kernel::W32(spray + 0xC, saved_w);
    kernel::W32(spray + 0x10, saved_h);
}

// SprayControl::Update. The spray test reads pad sample +0x10 and compares it with -0.95.
// That slot is the A button, which rests at 0, so the test always passes and the arming flag
// at +0x50 is never set. Pixels are written only when both flags are set, so nothing is painted.
// The prompt's R is the right trigger, stored at sample +0x1C, resting at -1 and rising when held.
X86_EXTERN_FUNC(__imp__sub_001086A0);
X86_FUNC(sub_001086A0) {
    static int seen = 0;
    if (seen < 2) {
        seen++;
        LOGR("paint spraycontrol update ecx %08X", ctx.ecx);
    }
    uint32_t spray = ctx.ecx;
    uint32_t port = kernel::R16(0x2352F0) >> 12;
    uint32_t sample = 0;
    uint32_t saved = 0;
    bool patched = false;
    if (port < 4) {
        uint32_t block = 0x2AE330 + port * 0xEC;
        if (kernel::R32(block)) {
            sample = block + 8;
            saved = kernel::R32(sample + 0x10);
            kernel::W32(sample + 0x10, kernel::R32(sample + 0x1C));
            patched = true;
        }
    }
    __imp__sub_001086A0(ctx, base);
    if (patched) kernel::W32(sample + 0x10, saved);
    static int logged = 0;
    if (logged < 6 && spray) {
        if (kernel::G<uint8_t>(spray + 0x48)) {
            logged++;
            uint32_t pixels = kernel::R32(spray + 0x28);
            uint32_t sample_px = pixels ? kernel::R32(pixels) : 0;
            LOGR("paint spray: armed %u writing %u canvas %08X first %08X", kernel::G<uint8_t>(spray + 0x50),
                 kernel::G<uint8_t>(spray + 0x48), pixels, sample_px);
        }
    }
}

// Slot +0x18 is the game's texture wrapper, not the D3D header. SetTexture is given
// [[wrapper + 0x54] + 0xC]. A texture over 64KB is reuploaded only when one of 64
// samples of its bytes changes, so the box and the strokes stay off the car until a
// write lands on a sample, and that upload decodes the whole image (the frametime spike).
uint32_t TextureHeader(uint32_t p) {
    if (!p) return 0;
    uint32_t kind = kernel::R32(p) & 0x70000u;
    return kind == 0x40000u || kind == 0x50000u ? p : 0;
}

uint32_t CommittedPaintHeader(uint32_t handle) {
    uint32_t table = kernel::R32(0x29B734);
    if (!table || handle == 0 || handle >= 0x200) return 0;
    uint32_t wrap = kernel::R32(table + handle * 0x3C + 0x18);
    if (!wrap) return 0;
    uint32_t mid = kernel::R32(wrap + 0x54);
    if (uint32_t header = TextureHeader(mid)) return header;
    return mid ? TextureHeader(kernel::R32(mid + 0xC)) : 0;
}

X86_EXTERN_FUNC(__imp__sub_001373E0);
X86_FUNC(sub_001373E0) {
    uint32_t handle = kernel::R32(0x221F00);
    __imp__sub_001373E0(ctx, base);
    uint32_t header = CommittedPaintHeader(handle);
    if (!header) header = CommittedPaintHeader(kernel::R32(0x22016C));
    if (!header) return;
    gpu::MarkDirty(header);
    static int logged = 0;
    if (logged < 2) {
        logged++;
        LOGR("paint texture: handle %X header %08X", handle, header);
    }
}

// 0xEB160 runs once per dialog frame, before the frame renders the car. The paint
// screen is the dialog that leaves 0x2222B4 clear. Running the view update here
// writes this frame's strokes and the white box before the car samples the texture.
X86_EXTERN_FUNC(__imp__sub_000EB160);
X86_EXTERN_FUNC(__imp__sub_001056A0);
X86_FUNC(sub_000EB160) {
    static bool busy = false;
    uint32_t view = kernel::R32(0x2BF6C8);
    if (!busy && view && kernel::G<uint8_t>(0x2222B4) == 0) {
        busy = true;
        uint32_t ecx = ctx.ecx;
        uint32_t eax = ctx.eax;
        ctx.ecx = view;
        kernel::CallGuest(ctx, 0x1056A0, nullptr, 0);
        ctx.ecx = ecx;
        ctx.eax = eax;
        static int logged = 0;
        if (logged < 4) {
            logged++;
            uint32_t port = kernel::R16(0x2352F0) >> 12;
            uint32_t block = port < 4 ? 0x2AE330 + port * 0xEC : 0;
            uint32_t sample = block && kernel::R32(block) ? block + 8 : 0;
            float rt = sample ? std::bit_cast<float>(kernel::R32(sample + 0x1C)) : 0.0f;
            unsigned a = sample ? kernel::G<uint8_t>(sample + 0x20) : 0;
            LOGR("paint view: spray %u arm %u A %u RT %.2f", kernel::G<uint8_t>(view + 0x188),
                 kernel::G<uint8_t>(view + 0x189), a, rt);
        }
        busy = false;
    }
    __imp__sub_000EB160(ctx, base);
}

// Overlay busy, no arguments. The original compares the field count with the stamp the
// last update stored. One busy result after each shown frame hands back the other surface.
X86_FUNC(sub_001D6EC0) {
    (void)base;
    kernel::Return(ctx, g_overlay_busy.exchange(0), 0);
}

// XMV's overlay update, ret 0x14: surface, source rect, destination rect, then two unused.
// The original writes NV2A registers through device + 0x934, which CreateDevice leaves null,
// and records the current field count at device + 0x2410. The decoded frame is presented as
// its own layer, not written into the picture. The field count itself advances on the movie clock.
X86_FUNC(sub_001D6CE0) {
    (void)base;
    StartMovieClock();
    uint32_t dev = kernel::R32(0x1DAC98);
    if (dev) kernel::W32(dev + 0x2410, kernel::R32(dev + 0x1DE8));
    d3d::ShowMovie(kernel::R32(ctx.esp + 4), kernel::R32(ctx.esp + 8), kernel::R32(ctx.esp + 12));
    g_overlay_busy.store(1);
    kernel::Return(ctx, 0, 5);
}

// Loads music_volume into the slider and spotter_volume into the announcer slider, then does not
// tell the voices. Push both once the saved values are in.
X86_EXTERN_FUNC(__imp__sub_000FFEE0);
X86_FUNC(sub_000FFEE0) {
    __imp__sub_000FFEE0(ctx, base);
    g_volumes_loaded = true;
    ApplyMusic();
    ApplySpotter();
    static bool logged = false;
    if (!logged && game::Opt().startup_volume) {
        logged = true;
        float music = std::bit_cast<float>(kernel::R32(kMusicSlider));
        float spot = std::bit_cast<float>(kernel::R32(kSpotterSlider));
        uint32_t enabled = *static_cast<uint8_t*>(kernel::HostPtr(0x290D80));
        LOGR("volume: keys loaded music %.2f announcer %.2f enabled %u", music, spot, enabled);
    }
}

// The save lookup 0x32580 reads the slot at 0x2BEE68. A zero slot, or an empty table, is not a save.
bool VolumeKeysLive() {
    uint32_t slot = kernel::R32(0x2BEE68);
    if (slot == 0) return false;
    return kernel::R32(slot * 8 - 8 + 0x237E2C) != 0;
}

// The record float is 0x14 bytes before the key name, and its decimal text is there too.
// The decimal after the name belongs to the next key. effects_volume 5/10 is 0.5 in front
// of that name; the "1.000000" after the name stays at the default.
bool SavedRecordFloat(const std::vector<uint8_t>& file, const char* key, float& out) {
    const uint8_t* name = reinterpret_cast<const uint8_t*>(key);
    size_t n = std::strlen(key);
    for (size_t i = 0x14; i + n < file.size(); i++) {
        if (std::memcmp(file.data() + i, name, n) != 0 || file[i + n] != 0) continue;
        float v = 0.0f;
        std::memcpy(&v, file.data() + (i - 0x14), 4);
        if (v < 0.0f || v > 4.0f) return false;
        out = v;
        return true;
    }
    return false;
}

// A float in the save sits immediately in front of its own decimal text ("1.000000", "2").
bool SavedFloat(const std::vector<uint8_t>& file, const char* key, float& out) {
    const uint8_t* name = reinterpret_cast<const uint8_t*>(key);
    size_t n = std::strlen(key);
    for (size_t i = 0; i + n + 8 < file.size(); i++) {
        if (std::memcmp(file.data() + i, name, n) != 0 || file[i + n] != 0) continue;
        size_t end = std::min(file.size(), i + n + 64);
        for (size_t p = i + n + 1; p + 4 < end; p++) {
            if (file[p + 4] < '0' || file[p + 4] > '9') continue;
            float v = 0.0f;
            std::memcpy(&v, file.data() + p, 4);
            if (v < 0.0f || v > 4.0f) continue;
            out = v;
            return true;
        }
        return false;
    }
    return false;
}

// 0x31E90 and 0x31F00 write the key the menu looks up. The slider globals are a second copy.
void SetFloatKey(X86Context& ctx, uint32_t name, float value) {
    uint32_t eax = ctx.eax, ebx = ctx.ebx;
    ctx.eax = name;
    ctx.ebx = 4;
    kernel::CallGuest(ctx, 0x31E90, {std::bit_cast<uint32_t>(value)});
    ctx.eax = eax;
    ctx.ebx = ebx;
}

void SetByteKey(X86Context& ctx, uint32_t name, uint8_t value) {
    uint32_t eax = ctx.eax, ebx = ctx.ebx;
    ctx.eax = name;
    ctx.ebx = 4;
    kernel::CallGuest(ctx, 0x31F00, {uint32_t(value)});
    ctx.eax = eax;
    ctx.ebx = ebx;
}

// Same folder Loaded() gives E:. Instance 0 and 1 use saves. --instance N uses savesN.
std::string SaveFolder() {
    std::string name = "saves";
    if (app::Instance() > 1) name += std::to_string(app::Instance());
    return name;
}

struct SavedLevels {
    float music = 1, spotter = 1, effects = 1, sound = 0;
    float tire = 1, video = 1, fidelity = 1, quality = 0, race = 1;
    uint8_t enabled = 1;
    bool have_enabled = false, have_sound = false;
    bool have_tire = false, have_video = false, have_fidelity = false, have_quality = false, have_race = false;
    std::string label;
};

// Newest gameinfo.dat under this instance's UDATA. Reading the file does not open the console save device.
bool ReadSavedVolumes(SavedLevels& out) {
    std::string folder = SaveFolder();
    std::filesystem::path root = app::ExeDir() / folder / "UDATA";
    std::error_code walk;
    std::filesystem::path best;
    std::filesystem::file_time_type newest{};
    for (const auto& title : std::filesystem::directory_iterator(root, walk)) {
        if (walk) break;
        for (const auto& profile : std::filesystem::directory_iterator(title, walk)) {
            std::filesystem::path info = profile.path() / "gameinfo.dat";
            if (!std::filesystem::is_regular_file(info)) continue;
            auto when = std::filesystem::last_write_time(info, walk);
            if (walk) {
                walk.clear();
                continue;
            }
            if (best.empty() || when > newest) {
                best = info;
                newest = when;
                    out.label = folder + "/" + profile.path().filename().string();
            }
        }
    }
    if (best.empty()) return false;
    std::ifstream in(best, std::ios::binary);
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(in)), {});
    if (file.size() < 64) return false;
    bool music_ok = SavedFloat(file, "music_volume", out.music);
    bool spot_ok = SavedFloat(file, "spotter_volume", out.spotter);
    bool fx_ok = SavedRecordFloat(file, "effects_volume", out.effects);
    out.have_sound = SavedFloat(file, "sound_mode", out.sound);
    out.have_tire = SavedFloat(file, "tire_volume", out.tire);
    out.have_video = SavedFloat(file, "video_volume", out.video);
    out.have_fidelity = SavedFloat(file, "fidelity", out.fidelity);
    out.have_quality = SavedFloat(file, "quality", out.quality);
    out.have_race = SavedFloat(file, "race_music_enabled", out.race);
    float on = 1.0f;
    out.have_enabled = SavedFloat(file, "music_enabled", on);
    out.enabled = on >= 0.5f ? 1 : 0;
    return music_ok || spot_ok || fx_ok || out.have_sound;
}

// The same bits 0xFFEE0 writes, plus the live race-music copies a race start reads.
bool g_startup_ok = false;
// Set once the profile load has filled the sliders. Until then the announcer start must
// not be left on the default, because it does not read sound_mode.
bool g_profile_volume = false;
SavedLevels g_saved;

float AnnouncerLevel() {
    return g_saved.have_sound ? g_saved.sound : 1.0f;
}

void StoreFloat(X86Context& ctx, uint32_t key, uint32_t slot, float value) {
    SetFloatKey(ctx, key, value);
    kernel::W32(slot, std::bit_cast<uint32_t>(value));
}

void ApplyVolumeBits(X86Context& ctx) {
    if (!g_startup_ok) return;
    // 1 is 10/10, the default and the maximum. A music slider at 0 is stored as
    // music_volume 2 with music_enabled false, so that pair is silence. The announcer
    // slider is sound_mode, one tenth per step. spotter_volume stays at 1 and is not it.
    float music = (g_saved.have_enabled && g_saved.enabled == 0) ? 0.0f : g_saved.music;
    float announcer = AnnouncerLevel();
    StoreFloat(ctx, kMusicKey, kMusicSlider, music);
    StoreFloat(ctx, kEffectsKey, kEffectsSlider, g_saved.effects);
    // The slider, the voice, and the duck check still read spotter_volume.
    // Copy the saved announcer level there. sound_mode remains the stored slider.
    StoreFloat(ctx, kSpotterKey, kSpotterSlider, announcer);
    if (g_saved.have_sound) SetFloatKey(ctx, kSoundKey, announcer);
    if (g_saved.have_enabled) {
        SetByteKey(ctx, kEnabledKey, g_saved.enabled);
        *static_cast<uint8_t*>(kernel::HostPtr(0x290D80)) = g_saved.enabled;
    }
    if (g_saved.have_fidelity) StoreFloat(ctx, kFidelityKey, kFidelity, g_saved.fidelity);
    if (g_saved.have_quality) StoreFloat(ctx, kQualityKey, kQuality, g_saved.quality);
    if (g_saved.have_tire) StoreFloat(ctx, kTireKey, kTireSlider, g_saved.tire);
    if (g_saved.have_video) StoreFloat(ctx, kVideoKey, kVideoSlider, g_saved.video);
    if (g_saved.have_race) StoreFloat(ctx, kRaceKey, kRaceEnabled, g_saved.race);
    kernel::W32(kMusicLevel, std::bit_cast<uint32_t>(music));
    kernel::W32(kRaceGain, std::bit_cast<uint32_t>(music));
    if (g_saved.have_race) *static_cast<uint8_t*>(kernel::HostPtr(kRaceEnabledLive)) = g_saved.race >= 0.5f ? 1 : 0;
    kernel::W32(kEffectsLevel, std::bit_cast<uint32_t>(g_saved.effects));
    kernel::CallGuest(ctx, 0xAFBF0, {std::bit_cast<uint32_t>(g_saved.effects)});
    ApplyMusic();
    ApplySpotter();
    // 0xCD310 reads spotter_volume and sets the duck flag. Run it after the key is updated.
    kernel::CallGuest(ctx, 0xCD310, nullptr, 0);
}

// Same call the load screen makes. The hook on 0xFFEE0 then pushes the sliders to the voices.
void ApplyStartupVolume(X86Context& ctx, const char* why) {
    if (!game::Opt().startup_volume || g_volumes_loaded) return;
    if (!VolumeKeysLive()) {
        static bool logged = false;
        if (!logged) {
            logged = true;
            LOGR("volume: %s, volume table not open", why);
        }
        return;
    }
    kernel::CallGuest(ctx, 0xFFEE0, nullptr, 0);
    g_saved.music = std::bit_cast<float>(kernel::R32(kMusicSlider));
    g_saved.spotter = std::bit_cast<float>(kernel::R32(kSpotterSlider));
    g_saved.effects = std::bit_cast<float>(kernel::R32(kEffectsSlider));
    g_saved.enabled = *static_cast<uint8_t*>(kernel::HostPtr(0x290D80));
    g_saved.have_enabled = true;
    g_startup_ok = true;
    g_profile_volume = true;
    LOGR("volume: applied saved levels at %s music %.2f announcer %.2f effects %.2f enabled %u", why, g_saved.music,
         g_saved.spotter, g_saved.effects, g_saved.enabled);
}

// Creates the menu music. The save device is not open yet: Press Start does that itself.
// The levels are read from gameinfo.dat and written to the sliders, with no guest save call.
X86_EXTERN_FUNC(__imp__sub_000AEBC0);
X86_FUNC(sub_000AEBC0) {
    __imp__sub_000AEBC0(ctx, base);
    if (!game::Opt().startup_volume) return;
    // The main menu creates music again and writes the defaults back into the keys.
    // Put the saved levels back after every create, not only the first.
    if (!g_startup_ok) {
        if (ReadSavedVolumes(g_saved)) {
            g_startup_ok = true;
            LOGR("volume: read %s music %.2f announcer %.2f effects %.2f spotter %.2f race %.2f enabled %u",
                 g_saved.label.c_str(), g_saved.music, AnnouncerLevel(), g_saved.effects, g_saved.spotter, g_saved.race,
                 g_saved.enabled);
        } else {
            static bool logged = false;
            if (!logged) {
                logged = true;
                LOGR("volume: no saved levels");
            }
        }
    }
    if (!g_startup_ok) return;
    ApplyVolumeBits(ctx);
    g_volumes_loaded = true;
}

// Press Start returns into this. It stops the title music and reloads sound from the live globals,
// which are still the defaults, so the reload writes those defaults over the saved keys.
X86_EXTERN_FUNC(__imp__sub_00011510);
X86_FUNC(sub_00011510) {
    __imp__sub_00011510(ctx, base);
    if (!game::Opt().startup_volume || !g_startup_ok) return;
    ApplyVolumeBits(ctx);
    LOGR("volume: menu bits music %.2f announcer %.2f effects %.2f spotter %.2f race %.2f enabled %u", g_saved.music,
         AnnouncerLevel(), g_saved.effects, g_saved.spotter, g_saved.race, g_saved.enabled);
}

// Starts the announcer from spotter_volume, which stays at 1. The slider the player set
// is sound_mode. Until a profile load has filled the sliders, put that level on the
// announcer slider and the stream. After a profile load, keep the slider the load left.
X86_EXTERN_FUNC(__imp__sub_000CC8F0);
X86_FUNC(sub_000CC8F0) {
    __imp__sub_000CC8F0(ctx, base);
    if (game::Opt().startup_volume && g_startup_ok && !g_profile_volume) {
        float announcer = AnnouncerLevel();
        // This function just stored the default into spotter_volume when the lookup missed.
        // Put the saved level back before the caller sets the duck flag from that key.
        StoreFloat(ctx, kSpotterKey, kSpotterSlider, announcer);
        ApplySpotter();
        static bool logged = false;
        if (!logged) {
            logged = true;
            uint32_t obj = kernel::R32(kSpotterObj);
            uint32_t stream = obj ? kernel::R32(obj + 4) : 0;
            LOGR("volume: announcer start %.2f obj %08x stream %08x", announcer, obj, stream);
        }
        return;
    }
    if (g_volumes_loaded) ApplySpotter();
}

void RestoreFeats(X86Context& ctx, const char* why, bool force);

// Parses gameinfo.dat. Career state lands here. Volume stays at the slider default until 0xFFEE0.
// Only the game calls this, once it has opened the save device itself.
X86_EXTERN_FUNC(__imp__sub_0002A8E0);
X86_FUNC(sub_0002A8E0) {
    __imp__sub_0002A8E0(ctx, base);
    if ((ctx.eax & 0xFF) == 0) {
        static bool logged = false;
        if (!logged && game::Opt().startup_volume) {
            logged = true;
            LOGR("volume: profile load failed");
        }
        return;
    }
    if (game::Opt().startup_volume && VolumeKeysLive()) {
        g_volumes_loaded = false;
        ApplyStartupVolume(ctx, "profile load");
    } else if (game::Opt().startup_volume) {
        LOGR("volume: profile loaded, volume table not open");
    }
    RestoreFeats(ctx, "load", true);
}

// Feat tracing. These run only when the guest calls the hooked function. The world
// value is written by the track load (0x18000) and the track unload (0x18110).
constexpr uint32_t kFeatMask = 0x22B838;
constexpr uint32_t kFeatLoaded = 0x22B674;
constexpr uint32_t kFeatWorld = 0x2BED4C;
constexpr uint32_t kFeatSlots = 0x290D70;

const char* g_feat_mode = "menu";
int g_career_race = 0;
bool g_feats_restored = false;

void ReadFeatSlots(uint8_t out[8]) {
    for (int i = 0; i < 8; i++) out[i] = *static_cast<uint8_t*>(kernel::HostPtr(kFeatSlots + i));
}

void WriteFeatSlots(const uint8_t in[8]) {
    for (int i = 0; i < 8; i++) *static_cast<uint8_t*>(kernel::HostPtr(kFeatSlots + i)) = in[i];
}

bool FeatsReady(const uint8_t slots[8]) {
    if (!kernel::R32(0x24AE04)) return false;
    for (int i = 0; i < 8; i++) {
        if (slots[i] && !kernel::R32(0x24AE04 + uint32_t(i) * 8)) return false;
    }
    return true;
}

// Writes the saved slots and rebuilds the mask. force is the profile load, which clears the slots again.
void RestoreFeats(X86Context& ctx, const char* why, bool force) {
    if (!game::Opt().remember_feats || !game::Opt().have_equipped_feats) return;
    if (g_feats_restored && !force) return;
    if (!FeatsReady(game::Opt().equipped_feats)) {
        static bool logged = false;
        if (!logged) {
            logged = true;
            LOGR("feats: %s waited, feat objects are not registered yet", why);
        }
        return;
    }
    WriteFeatSlots(game::Opt().equipped_feats);
    g_feats_restored = true;
    kernel::CallGuest(ctx, 0xFF280, nullptr, 0);
    const uint8_t* s = game::Opt().equipped_feats;
    LOGR("feats: restored %02X%02X%02X%02X%02X%02X%02X%02X at %s mask %08X", s[0], s[1], s[2], s[3], s[4], s[5], s[6],
         s[7], why, kernel::R32(kFeatMask));
}

void CaptureFeats() {
    if (!game::Opt().remember_feats) return;
    uint8_t now[8];
    ReadFeatSlots(now);
    if (game::Opt().have_equipped_feats && std::memcmp(now, game::Opt().equipped_feats, 8) == 0) return;
    std::memcpy(game::Opt().equipped_feats, now, 8);
    game::Opt().have_equipped_feats = true;
    app::Save();
    LOGR("feats: saved %02X%02X%02X%02X%02X%02X%02X%02X", now[0], now[1], now[2], now[3], now[4], now[5], now[6],
         now[7]);
}

void NoteFeatMode(uint32_t ret) {
    if (ret == 0x10D77Fu) g_feat_mode = "career";
    else if (ret == 0xEDA03u) g_feat_mode = "action";
    else if (ret == 0x1410C0u) g_feat_mode = "track";
}

// The car stores the chosen body mesh at +0x4C8. +0x4CC is the finest index that was
// actually loaded, so this never asks for a mesh the car does not have. The caller
// already decided the car is active; this does not add cars to the list.
X86_EXTERN_FUNC(__imp__sub_0009F870);
X86_FUNC(sub_0009F870) {
    __imp__sub_0009F870(ctx, base);
    if (!game::Opt().vehicle_lod) return;
    uint32_t car = ctx.ecx;
    if (!car) return;
    uint32_t finest = kernel::R32(car + 0x4CC);
    uint32_t count_at = kernel::R32(car + 0x1A4);
    if (!count_at || finest >= kernel::R32(count_at)) return;
    kernel::W32(car + 0x4C8, finest);
}

// Part meshes (the same car) return a lod index. 0 is the nearest bucket. A negative
// result means the part has no lod table, and that result is left alone.
X86_EXTERN_FUNC(__imp__sub_000A3420);
X86_FUNC(sub_000A3420) {
    __imp__sub_000A3420(ctx, base);
    if (game::Opt().vehicle_lod && static_cast<int32_t>(ctx.eax) > 0) ctx.eax = 0;
}

// Blob shadows (0x9AE20) and track decals (0x111F20) fade with (distance - radius) * 0.2,
// so they vanish five units past the radius. 0.2 lives in a pool the rest of the game
// also reads, so it is replaced only for these two calls and put back before they return.
// At 1x the pool is not touched. Car stencil shadows do not use this fade.
constexpr uint32_t kShadowFade = 0x218674;
constexpr float kShadowFadeRate = 0.2f;

float GuestFloat(uint32_t va) {
    float v = 0.0f;
    std::memcpy(&v, kernel::HostPtr(va), sizeof(v));
    return v;
}

void GuestFloat(uint32_t va, float v) { std::memcpy(kernel::HostPtr(va), &v, sizeof(v)); }

template <class Call>
void WithShadowReach(Call&& call) {
    float reach = game::SnapShadowDistance(game::Opt().shadow_distance);
    if (reach == 1.0f) {
        call();
        return;
    }
    float saved = GuestFloat(kShadowFade);
    GuestFloat(kShadowFade, kShadowFadeRate / reach);
    call();
    GuestFloat(kShadowFade, saved);
}

// The fade body sits inside these two virtual methods. Each one is only that fade.
X86_EXTERN_FUNC(__imp__sub_0009B010);
X86_FUNC(sub_0009B010) {
    WithShadowReach([&] { __imp__sub_0009B010(ctx, base); });
}

X86_EXTERN_FUNC(__imp__sub_0009B110);
X86_FUNC(sub_0009B110) {
    WithShadowReach([&] { __imp__sub_0009B110(ctx, base); });
}

X86_EXTERN_FUNC(__imp__sub_00111F20);
X86_FUNC(sub_00111F20) {
    WithShadowReach([&] { __imp__sub_00111F20(ctx, base); });
}

// Camera globals the occlusion pass reads. The multiply runs once, after the vehicle meshes.
constexpr uint32_t kAoScaleX = 0x2972C0;
constexpr uint32_t kAoScaleY = 0x2972BC;
constexpr uint32_t kAoNear = 0x297274;
constexpr uint32_t kAoFar = 0x2972D4;

void ApplyAmbientOcclusion() {
    uint32_t mode = game::Opt().ambient_occlusion;
    if (mode == 0 || mode > 2) return;
    float scale_x = GuestFloat(kAoScaleX);
    float scale_y = GuestFloat(kAoScaleY);
    float near_z = GuestFloat(kAoNear);
    float far_z = GuestFloat(kAoFar);
    if (!std::isfinite(scale_x) || !std::isfinite(scale_y) || std::fabs(scale_x) < 1.0e-4f ||
        std::fabs(scale_y) < 1.0e-4f)
        return;
    if (!std::isfinite(near_z) || !std::isfinite(far_z) || !(near_z > 0.0f) || !(far_z > near_z)) return;
    float depth_scale = far_z / (far_z - near_z);
    float depth_offset = -near_z * depth_scale;
    float strength = std::clamp(game::Opt().ao_strength, 0.0f, 2.0f);
    if (!(strength > 0.0f)) return;
    const float p[12] = {1.0f / scale_x, 1.0f / scale_y, 0, 0, depth_offset, depth_scale, 0, 0, 0,
                         mode == 2 ? 1.0f : 0.0f, 1.0f, strength};
    static bool logged = false;
    if (!logged) {
        logged = true;
        LOGR("occlusion: scale %.3f %.3f near %.2f far %.2f mode %u", scale_x, scale_y, near_z, far_z, mode);
    }
    d3d::Occlusion(p);
}

// The live button is the camera state's +0x0C, logged in order while cycling:
// 4 close, 5 far, 2 chassis, 1 bumper, 0 cockpit. The group-3 cursor never moves.
constexpr uint32_t kCamera = 0x2223E8;
constexpr uint32_t kNeckName = 0x205A40;
constexpr uint32_t kButtName = 0x205A38;
constexpr uint32_t kCycleTable = 0x24BA18;
constexpr uint32_t kCycleStride = 20;
constexpr uint32_t kCamRecords = 0x21E5F0;
constexpr uint32_t kCamRecordStride = 40;
constexpr uint32_t kFarType = 5;
const char* kCameraLabels[] = {"Cockpit", "Bumper", "Chassis", "Rear",     "NearChase", "Chase",
                                "FarChase", "RearChase", "Overhead", "Aerial", "Blimp",     "TV"};
const char* kSlotLabels[] = {"close", "far", "chassis", "bumper", "cockpit"};

bool Readable(uint32_t p) { return p >= 0x10000 && (p & 3) == 0 && mem::IsCommitted(p); }

uint32_t CameraNameIndex() {
    uint32_t cam = kernel::R32(kCamera);
    if (!Readable(cam)) return 0xFFFFFFFFu;
    uint32_t list = kernel::R32(cam + 0x0C);
    if (!Readable(list)) return 0xFFFFFFFFu;
    return kernel::R32(list + 0x20);
}

const char* CameraLabel(uint32_t index) {
    return index < 12 ? kCameraLabels[index] : "?";
}

// Used only when the loaded model has neither a neck, a butt, nor a head_pos.
// The car files put the driver near X -0.45. Y 1.05 is head height, Z 0.15 is in the seat rather than behind it.
constexpr float kSeatLeft = -0.45f;
constexpr float kSeatUp = 1.05f;
constexpr float kSeatBack = 0.15f;
constexpr float kNeckRise = 0.12f;
constexpr float kButtRise = 0.75f;

bool AxisOk(float x, float y, float z) {
    float n = x * x + y * y + z * z;
    return n > 0.25f && n < 4.0f;
}

bool NodeNamed(uint32_t node, const char* name) {
    if ((node & 3) || !mem::IsCommitted(node)) return false;
    const auto* s = static_cast<const char*>(kernel::HostPtr(node));
    for (int i = 0; name[i]; i++) {
        if (s[i] != name[i]) return false;
    }
    char end = s[std::strlen(name)];
    return end == 0 || end == ' ';
}

// The node starts with its name. At +0x20 is the 3x4 the game copies onto the runtime
// bone: three axes, then the position in the car. That position is the neck or the hips.
bool NodePose(uint32_t node, float m[12]) {
    if (!Readable(node + 0x20) || !Readable(node + 0x4C)) return false;
    std::memcpy(m, kernel::HostPtr(node + 0x20), 12 * sizeof(float));
    if (!AxisOk(m[0], m[1], m[2]) || !AxisOk(m[3], m[4], m[5]) || !AxisOk(m[6], m[7], m[8])) return false;
    if (!std::isfinite(m[9]) || !std::isfinite(m[10]) || !std::isfinite(m[11])) return false;
    float reach = std::max(std::fabs(m[9]), std::max(std::fabs(m[10]), std::fabs(m[11])));
    return reach < 6.0f;
}

void BonePoint(const float m[12], float along_up, float out[3]) {
    out[0] = m[9] + along_up * m[3];
    out[1] = m[10] + along_up * m[4];
    out[2] = m[11] + along_up * m[5];
}

bool ModelNode(uint32_t model, uint32_t name_va, float out[12]) {
    if (model >= 0x800) return false;
    uint32_t table = kernel::R32(0x29AF14);
    if (!Readable(table)) return false;
    uint32_t rec = table + model * 20;
    if (!Readable(rec + 8)) return false;
    uint32_t blob = kernel::R32(rec + 8);
    if (!Readable(blob + 0x0C)) return false;
    uint32_t nchunks = kernel::R32(blob + 8);
    uint32_t arr = kernel::R32(blob + 0x0C);
    if (nchunks == 0 || nchunks > 64 || !Readable(arr)) return false;
    const char* want = static_cast<const char*>(kernel::HostPtr(name_va));
    for (uint32_t c = 0; c < nchunks; c++) {
        uint32_t chunk = kernel::R32(arr + c * 4);
        if (!Readable(chunk) || kernel::R32(chunk) != 0x4D524A54) continue;
        uint32_t n = kernel::R32(chunk + 8);
        if (n == 0 || n > 256) continue;
        uint32_t node = chunk + 0x0C;
        for (uint32_t i = 0; i < n; i++, node += 0x50) {
            if (!NodeNamed(node, want)) continue;
            if (NodePose(node, out)) return true;
        }
    }
    return false;
}

bool CarNode(uint32_t car, uint32_t name_va, float out[12]) {
    uint32_t count = kernel::R32(car + 0x178);
    if (count > 0 && count <= 8 && Readable(car + 0x74)) {
        for (uint32_t i = 0; i < count; i++) {
            if (ModelNode(kernel::R32(car + 0x74 + i * 4), name_va, out)) return true;
        }
    }
    if (ModelNode(kernel::R32(car + 8), name_va, out)) return true;
    if (ModelNode(kernel::R32(car + 0x78), name_va, out)) return true;
    return ModelNode(kernel::R32(car + 0x4C8), name_va, out);
}

void BasisPoint(const float m[12], float lx, float ly, float lz, float out[3]) {
    out[0] = m[9] + lx * m[0] + ly * m[3] + lz * m[6];
    out[1] = m[10] + lx * m[1] + ly * m[4] + lz * m[7];
    out[2] = m[11] + lx * m[2] + ly * m[5] + lz * m[8];
}

struct Vec3 {
    bool ok = false;
    float v[3]{};
};

Vec3 LoadVec(uint32_t at) {
    Vec3 r;
    if (!Readable(at) || !Readable(at + 8)) return r;
    std::memcpy(r.v, kernel::HostPtr(at), sizeof(r.v));
    r.ok = std::isfinite(r.v[0]) && std::isfinite(r.v[1]) && std::isfinite(r.v[2]);
    return r;
}

float Dist(const float a[3], const float b[3]) {
    float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// head_pos in the car file is inches. A value already in meters is left alone.
bool HeadLocal(uint32_t car, float local[3]) {
    Vec3 head = LoadVec(car + 0x494);
    if (!head.ok) return false;
    float reach = std::max(std::fabs(head.v[0]), std::max(std::fabs(head.v[1]), std::fabs(head.v[2])));
    if (reach < 0.2f || reach > 250.0f) return false;
    float scale = reach > 4.0f ? (1.0f / 39.37f) : 1.0f;
    local[0] = head.v[0] * scale;
    local[1] = head.v[1] * scale;
    local[2] = head.v[2] * scale;
    return true;
}

// What the Far solver was given this frame, so the pass log can tell a moved camera from the chase camera.
struct SeatFeed {
    bool fed = false;
    const char* how = "stock";
    float neck[3]{};
    float far[3]{};
    bool neck_ok = false;
    bool far_ok = false;
    int back = 0;
};
SeatFeed g_feed;

// Restored after the solver so the car position and the look-back flag are not left changed.
struct FarHold {
    bool fed = false;
    uint8_t pose_flag = 0;
    uint8_t look_flag = 0;
    bool held_look = false;
    uint32_t car = 0;
    float anchor[3]{};
    bool held_anchor = false;
};
FarHold g_hold;
float g_publish[12]{};
bool g_publish_ok = false;
bool g_camera_live = false;
bool g_scene_fov = false;
uint32_t g_camera_state = 0;
// The car the custom camera is attached to. The empty-driver draw is applied to this car only.
uint32_t g_player_car = 0;
// The car whose meshes are being submitted. Mesh skips compare this with the viewed car.
uint32_t g_draw_car = 0;
// Set while sub_000A6D80 is posing the player car. The wheel submit in that call stays.
bool g_player_rig = false;

// The stock Far camera, in car space, learned while the option is off or from the first solve
// before the neck pose replaces it. Later frames rebuild it so it turns with the car.
struct ChaseRef {
    bool have = false;
    float local[3]{};
};
ChaseRef g_chase;

bool LearnChase(const float carm[12], const float view[3]) {
    float off[3] = {view[0] - carm[9], view[1] - carm[10], view[2] - carm[11]};
    float reach = std::sqrt(off[0] * off[0] + off[1] * off[1] + off[2] * off[2]);
    if (reach < 3.0f || reach > 40.0f) return false;
    g_chase.local[0] = off[0] * carm[0] + off[1] * carm[1] + off[2] * carm[2];
    g_chase.local[1] = off[0] * carm[3] + off[1] * carm[4] + off[2] * carm[5];
    g_chase.local[2] = off[0] * carm[6] + off[1] * carm[7] + off[2] * carm[8];
    g_chase.have = true;
    return true;
}

void StockChase(uint32_t state) {
    if (game::Opt().custom_camera) return;
    if (!Readable(state + 0x88) || !Readable(state + 0xB0)) return;
    float carm[12];
    std::memcpy(carm, kernel::HostPtr(state + 0x88), sizeof(carm));
    if (!AxisOk(carm[0], carm[1], carm[2]) || !AxisOk(carm[3], carm[4], carm[5]) || !AxisOk(carm[6], carm[7], carm[8]))
        return;
    Vec3 view = LoadVec(state + 0x78);
    if (view.ok) LearnChase(carm, view.v);
}

float Dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

void Cross3(const float a[3], const float b[3], float out[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

bool Unit(float v[3]) {
    float n = std::sqrt(Dot3(v, v));
    if (!(n > 1.0e-4f)) return false;
    v[0] /= n;
    v[1] /= n;
    v[2] /= n;
    return true;
}

void Column(const float m[12], int at, float out[3]) {
    out[0] = m[at];
    out[1] = m[at + 1];
    out[2] = m[at + 2];
}

void PutColumn(float m[12], int at, const float v[3]) {
    m[at] = v[0];
    m[at + 1] = v[1];
    m[at + 2] = v[2];
}

// sub_0001C9D0 builds right = up × forward, then up = forward × right. The cockpit camera
// copies the car matrix straight into the view, so those columns already look out the windshield.
void AimPose(const float carm[12], float pose[12]) {
    float right[3], up[3], fwd[3];
    Column(carm, 0, right);
    Column(carm, 3, up);
    Column(carm, 6, fwd);
    PutColumn(pose, 0, right);
    PutColumn(pose, 3, up);
    PutColumn(pose, 6, fwd);
}

// Right-hand spin of v around a unit axis.
void Spin(const float axis[3], float rad, float v[3]) {
    float c = std::cos(rad);
    float s = std::sin(rad);
    float cross[3];
    Cross3(axis, v, cross);
    float along = Dot3(axis, v) * (1.0f - c);
    v[0] = v[0] * c + cross[0] * s + axis[0] * along;
    v[1] = v[1] * c + cross[1] * s + axis[1] * along;
    v[2] = v[2] * c + cross[2] * s + axis[2] * along;
}

// Pan, tilt, and roll are degrees on the pose axes. Positive pan looks right, positive tilt looks up,
// and positive roll is clockwise as seen along the view. extra_pan is the look-behind half turn.
void ApplySeatAim(float pose[12], float extra_pan) {
    float pan = game::Opt().camera_pan + extra_pan;
    float tilt = game::Opt().camera_tilt;
    float roll = game::Opt().camera_roll;
    if (pan == 0.0f && tilt == 0.0f && roll == 0.0f) return;
    constexpr float kDeg = 0.01745329252f;
    float right[3], up[3], fwd[3];
    Column(pose, 0, right);
    Column(pose, 3, up);
    Column(pose, 6, fwd);
    if (pan != 0.0f && Unit(up)) {
        Spin(up, pan * kDeg, right);
        Spin(up, pan * kDeg, fwd);
    }
    if (tilt != 0.0f && Unit(right)) {
        Spin(right, -tilt * kDeg, up);
        Spin(right, -tilt * kDeg, fwd);
    }
    if (roll != 0.0f && Unit(fwd)) {
        Spin(fwd, -roll * kDeg, right);
        Spin(fwd, -roll * kDeg, up);
    }
    PutColumn(pose, 0, right);
    PutColumn(pose, 3, up);
    PutColumn(pose, 6, fwd);
}

// car+0x1B9C selects lookback_head_pos for the cockpit. The pose at +0xB8 cannot be used
// for this: we replace it every frame, so it would stay flipped once it flipped.
bool LookBehind(uint32_t car) {
    if (!Readable(car) || !Readable(car + 0x1B98)) return false;
    return *static_cast<uint8_t*>(kernel::HostPtr(car + 0x1B9C)) != 0;
}

// Far (type 5) solves in sub_00060DA0. That function copies the pose at state+0xB8 into the
// output matrix. It keeps that orientation when the look target is more than a meter from the
// eye, and a set car+0x1B9C takes a path that reflects the eye through the car. The pose written
// here is the car's own heading, the look target is parked 8 m along that heading for the call,
// and both flags are held off so the solver publishes this pose.
bool FeedFar(uint32_t state) {
    if (!Readable(state + 0x88) || !Readable(state + 0xB0) || !Readable(state + 0xB8) || !Readable(state + 0xE0) ||
        !Readable(state + 0x10C))
        return false;
    float carm[12];
    std::memcpy(carm, kernel::HostPtr(state + 0x88), sizeof(carm));
    if (!AxisOk(carm[0], carm[1], carm[2]) || !AxisOk(carm[3], carm[4], carm[5]) || !AxisOk(carm[6], carm[7], carm[8]))
        return false;
    Vec3 seen = LoadVec(state + 0x78);
    float local[3]{kSeatLeft, kSeatUp, kSeatBack};
    const char* how = "fallback";
    uint32_t car = kernel::R32(state + 0x110);
    if (Readable(car)) {
        float pose[12];
        if (CarNode(car, kNeckName, pose)) {
            BonePoint(pose, kNeckRise, local);
            how = "neck";
        } else if (CarNode(car, kButtName, pose)) {
            BonePoint(pose, kButtRise, local);
            how = "butt";
        } else if (HeadLocal(car, local)) {
            how = "head";
        } else {
            static bool told = false;
            if (!told) {
                told = true;
                auto rd = [](uint32_t a) { return Readable(a) ? kernel::R32(a) : 0; };
                LOGR("camera miss car %08x count %u m0 %08x extra %08x hood %08x lod %08x", car, rd(car + 0x178),
                     rd(car + 0x74), rd(car + 8), rd(car + 0x78), rd(car + 0x4C8));
            }
        }
    }
    // Seat X/Y/Z are car right, car up, and car forward. sub_00047D20 multiplies a local
    // offset by those same three columns.
    game::RefreshCameraTune();
    local[0] += game::Opt().camera_x;
    local[1] += game::Opt().camera_y;
    local[2] += game::Opt().camera_z;
    float neck[3];
    BasisPoint(carm, local[0], local[1], local[2], neck);
    if (!std::isfinite(neck[0]) || !std::isfinite(neck[1]) || !std::isfinite(neck[2])) return false;
    bool behind = LookBehind(car);
    // The solver places the eye from the car anchor along this forward. A flipped heading
    // would throw the eye to the far side, so the solve sees the forward view and the
    // published pose adds the half turn afterwards.
    float pose[12];
    AimPose(carm, pose);
    ApplySeatAim(pose, 0.0f);
    pose[9] = neck[0];
    pose[10] = neck[1];
    pose[11] = neck[2];
    std::memcpy(kernel::HostPtr(state + 0xB8), pose, sizeof(pose));
    AimPose(carm, g_publish);
    ApplySeatAim(g_publish, behind ? 180.0f : 0.0f);
    g_publish[9] = neck[0];
    g_publish[10] = neck[1];
    g_publish[11] = neck[2];
    g_publish_ok = true;
    if (seen.ok && Dist(seen.v, neck) > 1.5f) LearnChase(carm, seen.v);
    float chase[3];
    bool chase_ok = false;
    if (g_chase.have) {
        BasisPoint(carm, g_chase.local[0], g_chase.local[1], g_chase.local[2], chase);
        chase_ok = std::isfinite(chase[0]) && std::isfinite(chase[1]) && std::isfinite(chase[2]);
    } else if (seen.ok) {
        std::memcpy(chase, seen.v, sizeof(chase));
        chase_ok = true;
    }
    auto* pose_flag = static_cast<uint8_t*>(kernel::HostPtr(state + 0x10D));
    g_hold.pose_flag = *pose_flag;
    *pose_flag = 0;
    if (Readable(car) && Readable(car + 0x1B98)) {
        auto* look_flag = static_cast<uint8_t*>(kernel::HostPtr(car + 0x1B9C));
        g_hold.look_flag = *look_flag;
        g_hold.car = car;
        g_hold.held_look = true;
        *look_flag = 0;
    }
    g_hold.fed = true;
    g_feed.fed = true;
    g_feed.how = how;
    g_feed.back = behind ? 1 : 0;
    std::memcpy(g_feed.neck, neck, sizeof(neck));
    g_feed.neck_ok = true;
    if (chase_ok) {
        std::memcpy(g_feed.far, chase, sizeof(chase));
        g_feed.far_ok = true;
    }
    return true;
}

void RestoreFar(uint32_t state) {
    if (g_hold.held_anchor && Readable(state + 0xAC) && Readable(state + 0xB4))
        std::memcpy(kernel::HostPtr(state + 0xAC), g_hold.anchor, sizeof(g_hold.anchor));
    if (Readable(state + 0x10C))
        *static_cast<uint8_t*>(kernel::HostPtr(state + 0x10D)) = g_hold.pose_flag;
    if (g_hold.held_look && Readable(g_hold.car + 0x1B98))
        *static_cast<uint8_t*>(kernel::HostPtr(g_hold.car + 0x1B9C)) = g_hold.look_flag;
}

// type is the camera state's +0x0C. Types 9..13 select cycle groups 0..4.
// The race view is type 12, group 3. slot is the button: 0 close through 4 cockpit.
void LogRaceCamera(uint32_t state) {
    uint32_t type = Readable(state) ? kernel::R32(state + 0x0C) : 0xFFFFFFFFu;
    uint32_t group = 6, cursor = 0xFFFFFFFFu, count = 0xFFFFFFFFu, record = 0xFFFFFFFFu, kind = 0xFFFFFFFFu;
    if (type >= 9 && type <= 13) {
        group = type - 9;
        uint32_t rec = kCycleTable + group * kCycleStride;
        if (Readable(rec)) {
            uint32_t base_index = kernel::R32(rec + 4);
            count = kernel::R32(rec + 8);
            cursor = kernel::R32(rec + 0x0C);
            if (count > 0 && count <= 16 && cursor < count) {
                record = base_index + cursor;
                uint32_t def = kCamRecords + record * kCamRecordStride;
                if (Readable(def)) kind = kernel::R32(def);
            }
        }
    }
    uint32_t name = CameraNameIndex();
    static bool seen = false;
    static uint32_t seen_type = 0, seen_cursor = 0, seen_name = 0, seen_kind = 0;
    if (seen && type == seen_type && cursor == seen_cursor && name == seen_name && kind == seen_kind) return;
    seen = true;
    seen_type = type;
    seen_cursor = cursor;
    seen_name = name;
    seen_kind = kind;
    const char* slot = cursor < 5 ? kSlotLabels[cursor] : "?";
    LOGR("camera: type %u group %u slot %u/%u %s record %u kind %u name %u %s", type, group, cursor, count, slot,
         record, kind, name, CameraLabel(name));
}

// Far's solver. The pose at +0xB8 is the input. The neck is written there, and the car-matrix
// replace flag is held off for the call so the solver publishes that pose.
X86_EXTERN_FUNC(__imp__sub_00060DA0);
X86_FUNC(sub_00060DA0) {
    uint32_t type = kernel::R32(ctx.esp + 4);
    uint32_t state = kernel::R32(ctx.esp + 8);
    g_hold = {};
    g_publish_ok = false;
    bool far = Readable(state) && kernel::R32(state + 0x0C) == kFarType;
    bool fed = false;
    if (type == kFarType && far && game::Opt().custom_camera) fed = FeedFar(state);
    if (far && game::Opt().custom_camera && !fed) g_feed.how = "skip";
    __imp__sub_00060DA0(ctx, base);
    if (g_hold.fed) RestoreFar(state);
}

// Solves every race camera. The Far button is type 5. The caller copies the matrix after return.
X86_EXTERN_FUNC(__imp__sub_00065A50);
X86_FUNC(sub_00065A50) {
    uint32_t state = ctx.ecx;
    g_feed = {};
    g_feed.how = "stock";
    g_hold = {};
    g_publish_ok = false;
    __imp__sub_00065A50(ctx, base);
    if (!game::Opt().custom_camera) {
        g_camera_live = false;
        g_scene_fov = false;
        g_camera_state = 0;
        g_player_car = 0;
    } else if (g_hold.fed && g_publish_ok) {
        g_camera_live = true;
        g_scene_fov = true;
        g_camera_state = state;
        uint32_t car = Readable(state + 0x110) ? kernel::R32(state + 0x110) : 0;
        g_player_car = (car >= 0x10000 && Readable(car)) ? car : 0;
        // The solver then places the eye with the chase spring, along the pose forward.
        // Writing the rigid pose back is what the caller publishes, so the eye stays on the body.
        if ((game::Opt().camera_lock || g_feed.back) && Readable(state + 0x54) && Readable(state + 0x80) &&
            Readable(state + 0xB8) && Readable(state + 0xE4)) {
            std::memcpy(kernel::HostPtr(state + 0x54), g_publish, sizeof(g_publish));
            std::memcpy(kernel::HostPtr(state + 0xB8), g_publish, sizeof(g_publish));
        }
    } else if (state == g_camera_state) {
        g_camera_live = false;
        g_scene_fov = false;
        g_camera_state = 0;
        g_player_car = 0;
    }
    LogRaceCamera(state);
    if (Readable(state) && kernel::R32(state + 0x0C) == kFarType) StockChase(state);
}

// sub_00131FA0 builds a projection. Arg 0 is the near plane, arg 1 is the far plane, arg 2 is
// the view angle. The scene call keeps the game's near, which places the terrain detail band.
// The car calls listed in CarProjection are the ones replaced by the seat near. The scales at
// 0x2211E0 only correct terrain aspect.
constexpr uint32_t kNearPlane = 0x297274;
constexpr uint32_t kProjAngle = 0x29729C;

bool PeekStack(uint32_t at, float& out) {
    if (!Readable(at)) return false;
    std::memcpy(&out, kernel::HostPtr(at), sizeof(out));
    return std::isfinite(out);
}

void PokeStack(uint32_t at, float value) { std::memcpy(kernel::HostPtr(at), &value, sizeof(value)); }

// The car's own draw builds a second projection and then submits the body. Those calls pass a
// fixed near (1 m, or 0.1 m for the close pass) and the mesh flush uploads that, which is why
// a change made earlier never reached the car. The return at 0xA8485 puts the scene near back.
bool CarProjection(uint32_t ret) {
    switch (ret) {
    case 0x9E110u:
    case 0x9E209u:
    case 0x9E2A0u:
    case 0x9E2EDu:
    case 0xA068Cu:
        return true;
    default:
        return false;
    }
}

X86_EXTERN_FUNC(__imp__sub_00131FA0);
X86_FUNC(sub_00131FA0) {
    bool camera = g_camera_live && game::Opt().custom_camera;
    uint32_t ret = kernel::R32(ctx.esp);
    float clip = game::Opt().camera_near;
    float was = 0;
    if (camera && clip > 0.0f && CarProjection(ret) && PeekStack(ctx.esp + 4, was) && was > 0.0f)
        PokeStack(ctx.esp + 4, clip);
    bool fov = camera && g_scene_fov;
    float old_angle = GuestFloat(kProjAngle);
    bool fov_set = false;
    if (fov) {
        float scale = game::Opt().camera_fov;
        float angle = 0;
        if (scale > 0.05f && scale != 1.0f && PeekStack(ctx.esp + 12, angle) && angle != 0.0f) {
            PokeStack(ctx.esp + 12, angle * scale);
            fov_set = true;
        }
    }
    __imp__sub_00131FA0(ctx, base);
    if (fov_set) GuestFloat(kProjAngle, old_angle);
}

// driver01.mod is the body on the car's driver rig. The wheel is a different submit in the same
// function, so the driver can be left out without taking the wheel with it.
constexpr uint32_t kDriverModel = 0x206404;

uint32_t g_driver_index = 0xFFFFFFFFu;

void RememberIndex(uint32_t name, uint32_t index) {
    if (name == kDriverModel && index != 0xFFFFFFFFu) g_driver_index = index;
}

// The camera's car and the car the render list draws are not always the same pointer.
// The list at 0x288FA0 is what the frame actually submits. The slot is the one the view is on.
uint32_t ViewedCar() {
    constexpr uint32_t kSlotBase = 0x288D38;
    constexpr uint32_t kSlotIndex = 0x2BEF90;
    constexpr uint32_t kCarList = 0x288FA0;
    if (!Readable(kSlotBase) || !Readable(kSlotIndex)) return 0;
    uint32_t base = kernel::R32(kSlotBase);
    uint32_t index = kernel::R32(kSlotIndex);
    if (index > 31 || !Readable(base)) return 0;
    uint32_t slot = base + index * 0xDC;
    if (!Readable(slot + 0x40)) return 0;
    uint32_t which = kernel::R32(slot + 0x40);
    if (which > 19) return 0;
    uint32_t at = kCarList + which * 4;
    if (!Readable(at)) return 0;
    uint32_t car = kernel::R32(at);
    return (car >= 0x10000 && Readable(car)) ? car : 0;
}

bool SeatOn() {
    return g_camera_live && game::Opt().custom_camera && (g_player_car >= 0x10000 || ViewedCar() != 0);
}

bool SameCar(uint32_t car) {
    if (car < 0x10000) return false;
    if (g_player_car >= 0x10000 && car == g_player_car) return true;
    uint32_t viewed = ViewedCar();
    return viewed && car == viewed;
}

// sub_000A6D80's first argument is the rig and its second is car+0x3C. Either identifies the car.
bool PlayerRigCall(uint32_t arg0, uint32_t arg1, uint32_t car) {
    if (!Readable(car + 0x1BC)) return false;
    uint32_t rig = kernel::R32(car + 0x1BC);
    uint32_t body = Readable(car + 0x3C) ? kernel::R32(car + 0x3C) : 0;
    if (rig && arg0 == rig) return true;
    return body && arg1 == body;
}

// The look-behind button is car+0x1B9C on the camera's car, the same one FeedFar reads.
// The rendered car is a different object, and that offset there is not the button.
// g_feed.back is the button as sampled for this solve, before the byte is cleared for the call.
bool LookingBehind() {
    return LookBehind(g_player_car) || g_feed.back != 0;
}

bool ShowDriverMesh() {
    if (LookingBehind()) return game::Opt().camera_show_driver_behind;
    return game::Opt().camera_show_driver;
}

struct CarDraw {
    uint32_t prev;
    explicit CarDraw(uint32_t car) : prev(g_draw_car) { g_draw_car = car; }
    ~CarDraw() { g_draw_car = prev; }
};

uint32_t StackArg(uint32_t esp) { return Readable(esp + 4) ? kernel::R32(esp + 4) : 0; }

// Registers a loaded model. Arg 0 is the name. The return is the shared table index.
X86_EXTERN_FUNC(__imp__sub_00136100);
X86_FUNC(sub_00136100) {
    uint32_t name = Readable(ctx.esp + 4) ? kernel::R32(ctx.esp + 4) : 0;
    __imp__sub_00136100(ctx, base);
    RememberIndex(name, ctx.eax);
}

// 0xA6EFF draws the wheel helper. 0xA7445 draws driver01. The wheel call always runs.
constexpr uint32_t kWheelSubmit = 0xA6EFFu;
constexpr uint32_t kDriverSubmit = 0xA7445u;

// One car's mesh submit. ebx is the model index. -1 is the game's empty submit.
X86_EXTERN_FUNC(__imp__sub_001363C0);
X86_FUNC(sub_001363C0) {
    uint32_t ret = Readable(ctx.esp) ? kernel::R32(ctx.esp) : 0;
    bool player = g_player_rig || SameCar(g_draw_car);
    bool driver_mesh = ret == kDriverSubmit || (g_driver_index != 0xFFFFFFFFu && ctx.ebx == g_driver_index);
    if (SeatOn() && ret != kWheelSubmit && player && driver_mesh && !ShowDriverMesh())
        ctx.ebx = 0xFFFFFFFFu;
    __imp__sub_001363C0(ctx, base);
}

// Poses the driver and the steering wheel, then draws both. The wheel submit is left alone.
// Only the driver mesh is dropped, and only for the car the custom camera is on.
X86_EXTERN_FUNC(__imp__sub_000A6D80);
X86_FUNC(sub_000A6D80) {
    bool mine = false;
    if (Readable(ctx.esp + 4)) {
        uint32_t arg0 = kernel::R32(ctx.esp + 4);
        uint32_t arg1 = Readable(ctx.esp + 8) ? kernel::R32(ctx.esp + 8) : 0;
        uint32_t viewed = ViewedCar();
        mine = PlayerRigCall(arg0, arg1, g_player_car) || (viewed && PlayerRigCall(arg0, arg1, viewed)) ||
               SameCar(g_draw_car);
    }
    bool prev = g_player_rig;
    if (mine) g_player_rig = true;
    __imp__sub_000A6D80(ctx, base);
    g_player_rig = prev;
}

// These draws submit one car. The argument is that car, except sub_0009F960, which uses esi.
X86_EXTERN_FUNC(__imp__sub_0009FD30);
X86_FUNC(sub_0009FD30) {
    CarDraw draw(StackArg(ctx.esp));
    __imp__sub_0009FD30(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_0009F9D0);
X86_FUNC(sub_0009F9D0) {
    CarDraw draw(StackArg(ctx.esp));
    __imp__sub_0009F9D0(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_0009FCC0);
X86_FUNC(sub_0009FCC0) {
    CarDraw draw(StackArg(ctx.esp));
    __imp__sub_0009FCC0(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_000A0610);
X86_FUNC(sub_000A0610) {
    CarDraw draw(StackArg(ctx.esp));
    __imp__sub_000A0610(ctx, base);
}

// After the vehicle meshes. One pass per call. Dust and smoke stay where the game drew them.
// The calls after this one draw the gauges, so the seat field of view stops here.
X86_EXTERN_FUNC(__imp__sub_00116FC0);
X86_FUNC(sub_00116FC0) {
    __imp__sub_00116FC0(ctx, base);
    ApplyAmbientOcclusion();
    if (g_camera_live && g_scene_fov && game::Opt().custom_camera && game::Opt().camera_fov != 1.0f) {
        float near_z = GuestFloat(kNearPlane);
        float far_z = GuestFloat(0x2972D4);
        float angle = GuestFloat(kProjAngle);
        uint32_t esp = ctx.esp;
        ctx.esp = esp - 16;
        if (Readable(ctx.esp) && std::isfinite(near_z) && std::isfinite(far_z) && std::isfinite(angle)) {
            PokeStack(ctx.esp, 0);
            PokeStack(ctx.esp + 4, near_z);
            PokeStack(ctx.esp + 8, far_z);
            PokeStack(ctx.esp + 12, angle);
            g_scene_fov = false;
            __imp__sub_00131FA0(ctx, base);
        }
        ctx.esp = esp;
    }
    g_scene_fov = false;
}

void FeatSlots(uint8_t out[8]) {
    for (int i = 0; i < 8; i++) out[i] = *static_cast<uint8_t*>(kernel::HostPtr(kFeatSlots + i));
}

// detail is empty or a "before -> after" clause. State is read at the call.
void LogFeat(const char* event, const char* detail) {
    uint8_t s[8];
    FeatSlots(s);
    LOGR("olde: %s%s mask %08X loaded %u world %08X slots %02X%02X%02X%02X%02X%02X%02X%02X mode %s", event, detail,
         kernel::R32(kFeatMask), *static_cast<uint8_t*>(kernel::HostPtr(kFeatLoaded)), kernel::R32(kFeatWorld), s[0],
         s[1], s[2], s[3], s[4], s[5], s[6], s[7], g_feat_mode);
}

void LogWorldChange(uint32_t before) {
    uint32_t after = kernel::R32(kFeatWorld);
    if (before == after) return;
    char detail[40];
    std::snprintf(detail, sizeof(detail), " %08X -> %08X", before, after);
    LogFeat("world", detail);
}

// Track load. The caller of the wrapper 0x228B0 says which mode asked for the world.
X86_EXTERN_FUNC(__imp__sub_000228B0);
X86_FUNC(sub_000228B0) {
    NoteFeatMode(kernel::R32(ctx.esp));
    __imp__sub_000228B0(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_00018000);
X86_FUNC(sub_00018000) {
    uint32_t before = kernel::R32(kFeatWorld);
    __imp__sub_00018000(ctx, base);
    LogWorldChange(before);
}

X86_EXTERN_FUNC(__imp__sub_00018110);
X86_FUNC(sub_00018110) {
    uint32_t before = kernel::R32(kFeatWorld);
    __imp__sub_00018110(ctx, base);
    LogWorldChange(before);
}

// Career is the menu item beside Arcade. Action is the single/multi menu that item opens.
// Both stay inside the call for the whole time that mode is on screen.
X86_EXTERN_FUNC(__imp__sub_00018770);
X86_FUNC(sub_00018770) {
    g_feat_mode = "career";
    __imp__sub_00018770(ctx, base);
    g_feat_mode = "menu";
}

X86_EXTERN_FUNC(__imp__sub_000F4E70);
X86_FUNC(sub_000F4E70) {
    g_feat_mode = "action";
    __imp__sub_000F4E70(ctx, base);
    g_feat_mode = "menu";
}

// BattleMaster constructor. The first argument is the object. It saves the mask at +8,
// then clears bit 7 and sets bit 3.
X86_EXTERN_FUNC(__imp__sub_0015E0C0);
X86_FUNC(sub_0015E0C0) {
    uint32_t self = kernel::R32(ctx.esp + 4);
    __imp__sub_0015E0C0(ctx, base);
    // The snapshot at +8 is what the destructor writes back. A career race has already
    // set bit 0, so the snapshot has to keep it or the destructor clears the feat mid-race.
    if (g_career_race && game::Opt().career_feats) {
        kernel::W32(kFeatMask, kernel::R32(kFeatMask) | 1u);
        if (self) kernel::W32(self + 8, kernel::R32(self + 8) | 1u);
    }
}

// BattleMaster destructor. ecx is the object. +8 is the mask it writes back.
X86_EXTERN_FUNC(__imp__sub_0015E170);
X86_FUNC(sub_0015E170) {
    __imp__sub_0015E170(ctx, base);
    if (g_career_race && game::Opt().career_feats) kernel::W32(kFeatMask, kernel::R32(kFeatMask) | 1u);
}

// The only caller of the world clear. It runs as the race is torn down, which may be
// a different moment from the destructor.
X86_EXTERN_FUNC(__imp__sub_00022B30);
X86_FUNC(sub_00022B30) {
    LogFeat("race-end unload", "");
    __imp__sub_00022B30(ctx, base);
}

// One career race. 0x10D5E0 loads the track at 0x10D77A and stays inside until the race state
// hits 3, then tears the race down. The Eve loop calls it once per race. Action sets bit 0
// itself around its own race. This does the same span, then puts the bit back.
X86_EXTERN_FUNC(__imp__sub_0010D5E0);
X86_FUNC(sub_0010D5E0) {
    bool arm = game::Opt().career_feats;
    bool added = false;
    if (arm) {
        uint32_t mask = kernel::R32(kFeatMask);
        added = (mask & 1u) == 0;
        if (added) kernel::W32(kFeatMask, mask | 1u);
        g_career_race++;
        LogFeat("career-bit", added ? " set" : " already on");
    }
    __imp__sub_0010D5E0(ctx, base);
    if (!arm) return;
    g_career_race--;
    if (added) kernel::W32(kFeatMask, kernel::R32(kFeatMask) & ~1u);
    LogFeat("career-bit", " restored");
}

// Toggles one equipped slot. The mask is rebuilt from these bytes by 0xFF280.
X86_EXTERN_FUNC(__imp__sub_000FF240);
X86_FUNC(sub_000FF240) {
    __imp__sub_000FF240(ctx, base);
    CaptureFeats();
}

// Builds the feat mask from the eight slots. The first time the feats screen does this,
// put the saved slots in first so the mask includes them.
X86_EXTERN_FUNC(__imp__sub_000FF280);
X86_FUNC(sub_000FF280) {
    if (game::Opt().remember_feats && game::Opt().have_equipped_feats && !g_feats_restored &&
        FeatsReady(game::Opt().equipped_feats)) {
        WriteFeatSlots(game::Opt().equipped_feats);
        g_feats_restored = true;
        const uint8_t* s = game::Opt().equipped_feats;
        LOGR("feats: restored %02X%02X%02X%02X%02X%02X%02X%02X at feats screen", s[0], s[1], s[2], s[3], s[4], s[5],
             s[6], s[7]);
    }
    __imp__sub_000FF280(ctx, base);
}

// Boot registers every feat object here, after it has cleared the mask. Put the slots back once
// those objects exist, so a race does not have to wait for the feats screen.
X86_EXTERN_FUNC(__imp__sub_0004E700);
X86_FUNC(sub_0004E700) {
    __imp__sub_0004E700(ctx, base);
    RestoreFeats(ctx, "boot", false);
}
