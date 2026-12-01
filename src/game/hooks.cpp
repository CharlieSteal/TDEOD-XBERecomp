#include "core/log.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"

// The title's debug print ends in int 0x2D / int3. A release run has no
// debugger to swallow that, so the recompiler treats it as a fatal trap.
// Log the string and return.
X86_FUNC(sub_0016F269) {
    (void)base;
    std::string text = kernel::ReadCString(kernel::R32(ctx.esp + 4));
    LOGR("debug: %s", text.c_str());
    kernel::Return(ctx, 0, 1);
}

// XMV's overlay update, ret 0x14. It writes NV2A registers through the pointer at
// device + 0x934, which CreateDevice leaves null.
X86_FUNC(sub_001D6CE0) {
    (void)base;
    kernel::Return(ctx, 0, 5);
}

// The intro movie plays on the hardware overlay. Returning here lets the title
// continue to the front end. The call is (movie, 0, 0) and the body sets bit 0
// of the movie's flags at +0x18 before it shows the first frame.
// Sound buffer parameter write, ret 8. The voice pointer at the buffer + 0x10 is null,
// so the write faults at guest 0x30. The caller treats a negative result as failure.
X86_FUNC(sub_0017ED3D) {
    (void)base;
    kernel::Return(ctx, 0, 2);
}

X86_FUNC(sub_001A0F87) {
    (void)base;
    uint32_t movie = kernel::R32(ctx.esp + 4);
    if (movie) kernel::W32(movie + 0x18, kernel::R32(movie + 0x18) | 1);
    kernel::Return(ctx, 0, 3);
}
