#include "core/log.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"
#include "xdk/d3d8.h"
#include "xdk/dsound.h"

#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>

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
// null (the stream itself is at + 0x80124). The announcer slider is the spotter level.
constexpr uint32_t kMusicSlider = 0x290D84;
constexpr uint32_t kMusicLevel = 0x21E924;
constexpr uint32_t kMusicObj = 0x289520;
constexpr uint32_t kSpotterSlider = 0x290D78;
constexpr uint32_t kSpotterObj = 0x2BF928;

bool g_volumes_loaded = false;

void LevelOn(uint32_t stream, float gain) {
    if (stream) dsound::SetLevel(stream, gain);
}

void ApplyMusic() {
    uint32_t bits = kernel::R32(kMusicSlider);
    kernel::W32(kMusicLevel, bits);
    uint32_t obj = kernel::R32(kMusicObj);
    if (!obj) return;
    float gain = std::bit_cast<float>(bits);
    LevelOn(kernel::R32(obj + 0x80124), gain);
    for (uint32_t i = 0; i < 4; i++) LevelOn(kernel::R32(obj + 0x80128 + i * 4), gain);
}

void ApplySpotter() {
    uint32_t obj = kernel::R32(kSpotterObj);
    if (!obj) return;
    LevelOn(kernel::R32(obj + 4), std::bit_cast<float>(kernel::R32(kSpotterSlider)));
}

}  // namespace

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

// The game DLL from the previous link still imports this. It is the picture clock; leave it alone.
X86_EXTERN_FUNC(__imp__sub_001A198F);
X86_FUNC(sub_001A198F) {
    __imp__sub_001A198F(ctx, base);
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

// The paint-your-car screen is the layout dialog opened by 0x10A580. That dialog never
// calls SprayControl::Draw or ::Update, which is why those hooks left no log line.
// The object that owns the stick and the spray is the view at 0x2BF6C8. Its update
// (0x1056A0) already sprays when digital A or the right trigger is held. The arrows
// live on the cursor embedded at view+0xE0 (draw 0x104650). The dialog clears the
// arrow flag and does not draw that object. While the dialog flag at 0x2222B4 is
// clear, the present draws the cursor and runs the view update if nothing else did.
static int g_paint_view_updates = 0;

X86_EXTERN_FUNC(__imp__sub_001056A0);
X86_FUNC(sub_001056A0) {
    g_paint_view_updates++;
    static int seen = 0;
    if (seen < 2) {
        seen++;
        LOGR("paint view update ecx %08X", ctx.ecx);
    }
    __imp__sub_001056A0(ctx, base);
}

uint32_t LoadPaintImage(X86Context& ctx, uint8_t* base, uint32_t name) {
    ctx.eax = name;
    return kernel::CallGuest(ctx, 0x138CA0, nullptr, 0);
}

void EnsurePaintImages(X86Context& ctx, uint8_t* base, uint32_t cursor) {
    static int tries = 0;
    if (tries >= 8) return;
    uint32_t arrow7 = kernel::R32(cursor + 0x1C);
    uint32_t arrow8 = kernel::R32(cursor + 0x20);
    uint32_t brush = kernel::R32(cursor + 0x18);
    bool missing = !arrow7 || !arrow8 || brush == 0xFFFFFFFFu || brush == 0xFFFFFFFEu;
    if (!missing) {
        tries = 8;
        return;
    }
    tries++;
    if (!arrow7) {
        uint32_t img = LoadPaintImage(ctx, base, 0x20E794);
        if (img) kernel::W32(cursor + 0x1C, img);
    }
    if (!arrow8) {
        uint32_t img = LoadPaintImage(ctx, base, 0x20E788);
        if (img) kernel::W32(cursor + 0x20, img);
    }
    brush = kernel::R32(cursor + 0x18);
    if (brush == 0xFFFFFFFFu || brush == 0xFFFFFFFEu) {
        uint32_t args[2] = {0, 0};
        ctx.eax = 0x20E7D8;
        uint32_t handle = kernel::CallGuest(ctx, 0x136C90, args, 2);
        if (handle != 0xFFFFFFFFu && handle != 0xFFFFFFFEu) kernel::W32(cursor + 0x18, handle);
    }
}

// The view stores the paint point in canvas pixels. The panel record is that same canvas.
void PlaceViewCursor(uint32_t view) {
    uint32_t cursor = view + 0xE0;
    uint32_t kit = kernel::R32(0x2BF6AC);
    uint32_t loc = kit ? kernel::R32(kit + 0xEC) : 0;
    uint32_t index = loc ? kernel::R32(loc + 0x170) : 0;
    float cx = std::bit_cast<float>(kernel::R32(view + 0x15C));
    float cy = std::bit_cast<float>(kernel::R32(view + 0x160));
    int32_t x0 = 0, y0 = 0, x1 = 512, y1 = 256;
    if (loc && index < 8) {
        uint32_t rec = loc + 4 + index * 0x34;
        x0 = int32_t(kernel::R32(rec));
        y0 = int32_t(kernel::R32(rec + 4));
        x1 = int32_t(kernel::R32(rec + 8));
        y1 = int32_t(kernel::R32(rec + 12));
    }
    float fx = StickFraction(cx - float(x0), x1 - x0);
    float fy = StickFraction(cy - float(y0), y1 - y0);
    int32_t sx = kPaintViewL + RoundHalf((kPaintViewR - kPaintViewL) * fx);
    int32_t sy = kPaintViewT + RoundHalf((kPaintViewB - kPaintViewT) * fy);
    WriteCursorScreen(cursor, sx, sy);
    kernel::G<uint8_t>(cursor + 0x2C) = 1;
}

X86_EXTERN_FUNC(__imp__sub_0013C4C0);
X86_FUNC(sub_0013C4C0) {
    static bool busy = false;
    if (busy) {
        __imp__sub_0013C4C0(ctx, base);
        return;
    }
    busy = true;
    uint32_t view = kernel::R32(0x2BF6C8);
    bool dialog = view && kernel::G<uint8_t>(0x2222B4) == 0;
    if (dialog) {
        uint32_t ecx = ctx.ecx;
        uint32_t eax = ctx.eax;
        if (g_paint_view_updates == 0) {
            ctx.ecx = view;
            kernel::CallGuest(ctx, 0x1056A0, nullptr, 0);
        }
        uint32_t cursor = view + 0xE0;
        EnsurePaintImages(ctx, base, cursor);
        PlaceViewCursor(view);
        ctx.ecx = cursor;
        kernel::CallGuest(ctx, 0x104650, nullptr, 0);
        static int logged = 0;
        if (logged < 4) {
            logged++;
            uint32_t port = kernel::R16(0x2352F0) >> 12;
            uint32_t block = port < 4 ? 0x2AE330 + port * 0xEC : 0;
            uint32_t sample = block && kernel::R32(block) ? block + 8 : 0;
            float rt = sample ? std::bit_cast<float>(kernel::R32(sample + 0x1C)) : 0.0f;
            unsigned a = sample ? kernel::G<uint8_t>(sample + 0x20) : 0;
            float cx = std::bit_cast<float>(kernel::R32(view + 0x15C));
            float cy = std::bit_cast<float>(kernel::R32(view + 0x160));
            LOGR("paint frame: view %08X spray %u arm %u A %u RT %.2f images %08X %08X brush %08X at %.1f,%.1f", view,
                 kernel::G<uint8_t>(view + 0x188), kernel::G<uint8_t>(view + 0x189), a, rt,
                 kernel::R32(cursor + 0x1C), kernel::R32(cursor + 0x20), kernel::R32(cursor + 0x18), cx, cy);
        }
        ctx.ecx = ecx;
        ctx.eax = eax;
    }
    g_paint_view_updates = 0;
    busy = false;
    __imp__sub_0013C4C0(ctx, base);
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
}

// Creates the menu music and tries to set its volume through a pointer that is still null.
X86_EXTERN_FUNC(__imp__sub_000AEBC0);
X86_FUNC(sub_000AEBC0) {
    __imp__sub_000AEBC0(ctx, base);
    if (g_volumes_loaded) ApplyMusic();
}

// Starts the announcer from spotter_volume. Run it again from the slider in case this happened first.
X86_EXTERN_FUNC(__imp__sub_000CC8F0);
X86_FUNC(sub_000CC8F0) {
    __imp__sub_000CC8F0(ctx, base);
    if (g_volumes_loaded) ApplySpotter();
}
