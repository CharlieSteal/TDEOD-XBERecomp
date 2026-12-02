#include "core/log.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"
#include "xdk/d3d8.h"

// The title's debug print ends in int 0x2D / int3. A release run has no
// debugger to swallow that, so the recompiler treats it as a fatal trap.
// Log the string and return.
X86_FUNC(sub_0016F269) {
    (void)base;
    std::string text = kernel::ReadCString(kernel::R32(ctx.esp + 4));
    LOGR("debug: %s", text.c_str());
    kernel::Return(ctx, 0, 1);
}

// XMV's overlay update, ret 0x14: surface, source rect, destination rect, then two unused.
// The original writes NV2A registers through device + 0x934, which CreateDevice leaves null.
// The decoded frame is copied onto the picture instead.
X86_FUNC(sub_001D6CE0) {
    (void)base;
    d3d::ShowMovie(kernel::R32(ctx.esp + 4), kernel::R32(ctx.esp + 8), kernel::R32(ctx.esp + 12));
    kernel::Return(ctx, 0, 5);
}
