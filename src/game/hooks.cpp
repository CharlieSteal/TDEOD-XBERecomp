#include "core/log.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"
#include "xdk/d3d8.h"
#include "xdk/dsound.h"

#include <atomic>
#include <bit>
#include <chrono>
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
        uint32_t shown = kernel::R32(movie + 0xE4);
        if (next == 0xFFFFFFFFu) next = shown + 33;
        // next is when this picture is replaced. shown is when it went up, so the difference is
        // how long the file keeps it. logos.xmv holds the Monster Games logo for up to 2169 ms.
        // Letting the decoder run early throws that picture away and the logo jumps. A wait past
        // the picture's own time is not a frame this clip means, and holding that used to leave a
        // career clip on the loading screen.
        int32_t span = int32_t(next) - int32_t(shown);
        int32_t wait = int32_t(next) - int32_t(MovieMs(movie));
        if (span > 4 && span <= 3000 && wait > 4 && wait <= span + 40) {
            // The movie clock can miss, and this return used to sit on the first picture. The
            // wall clock ends the wait. A long picture is shown again so the frame time stays put.
            static uint32_t held_next = 0xFFFFFFFFu;
            static auto held_at = std::chrono::steady_clock::now();
            auto now = std::chrono::steady_clock::now();
            if (next != held_next) {
                held_next = next;
                held_at = now;
            }
            if (now - held_at < std::chrono::milliseconds(span + 80)) {
                if (span > 50) d3d::PumpMovie();
                if (status_ptr) kernel::W32(status_ptr, 0);
                kernel::Return(ctx, 0, 4);
                return;
            }
        }
    }
    __imp__sub_001A1312(ctx, base);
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
