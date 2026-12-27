// The monitor's own resolution at boot (plans/display-modes.md, step 2). The
// firmware of the HD 530 PC drives the monitor in its native mode (1920x1080)
// but hands out a 1024x768 framebuffer that pipe A's scaler blows up to it.
// So no mode is set here: link, PLL and timings stay, and the pipe gets a
// source as large as the mode, the scaler off and a plane of that size. All of
// these registers are double-buffered, taken together at a vertical blank;
// it is the update i915 calls a fastset (intel_pipe_fastset, skl_scaler.c,
// skl_universal_plane.c).
//
// The new framebuffer is RAM behind the aperture and takes the firmware
// framebuffer's place for everyone: the console, panics and watchdog reports,
// FBInfo, and the size of the compositor's scanout buffers.
//
// Left alone when the update would not be this simple, with Troubleshoot's
// safe settings (zandex.safe=1) and with video=firmware in iboot.cfg. If the
// display does not take the new surface or its FIFO runs dry, the firmware's
// setup goes back.

#include <graphics/intel_gen9.hpp>

#include <boot/boot_config.hpp>
#include <cpu/cereal/cereal.hpp>
#include <cpu/smp.hpp>

namespace intel_gen9 {

namespace {

constexpr uint32_t REG_TRANS_DDI_FUNC_CTL_A = 0x60400;
constexpr uint32_t REG_TRANS_DDI_FUNC_CTL_EDP = 0x6F400;
constexpr uint32_t REG_HTOTAL_A = 0x60000;        // active - 1 in the low half
constexpr uint32_t REG_VTOTAL_A = 0x6000C;
constexpr uint32_t REG_PIPEDSL_A = 0x70000;       // the line being scanned out
constexpr uint32_t REG_PIPECONF_A = 0x70008;
constexpr uint32_t REG_PLANE_POS_A = 0x7018C;
constexpr uint32_t REG_PLANE_OFFSET_A = 0x701A4;
constexpr uint32_t REG_PLANE_WM_A = 0x70240;      // level 0
constexpr uint32_t REG_PLANE_BUF_CFG_A = 0x7027C;
constexpr uint32_t REG_PS_WIN_POS_A1 = 0x68170;
constexpr uint32_t REG_PS_WIN_SZ_A1 = 0x68174;    // arms the scaler's registers
constexpr uint32_t REG_PS_CTRL_A1 = 0x68180;
constexpr uint32_t REG_PS_CTRL_A2 = 0x68280;
constexpr uint32_t PS_SCALER_EN = 1u << 31;
constexpr uint32_t PS_BINDING_MASK = 7u << 25;    // 0: the pipe, else a plane
constexpr uint32_t REG_DE_PIPE_IMR_A = 0x44404;
constexpr uint32_t REG_DE_PIPE_IIR_A = 0x44408;
constexpr uint32_t PIPE_FIFO_UNDERRUN = 1u << 31;
constexpr uint32_t PLANE_WM_EN = 1u << 31;
constexpr uint32_t kDdbBlock = 512;

void log(const char* text) {
    Cereal::get().write(text);
}

void logDec(uint64_t value) {
    char text[21];
    int at = 20;
    text[at] = '\0';
    do {
        text[--at] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value != 0);
    log(text + at);
}

void logHex(uint32_t value) {
    static const char kDigits[] = "0123456789abcdef";
    char text[11] = {'0', 'x'};
    for (int i = 0; i < 8; ++i) text[2 + i] = kDigits[(value >> (28 - 4 * i)) & 0xF];
    log(text);
}

// What an update of pipe A writes.
struct PipeState {
    uint32_t source, scaler, scalerPos, scalerSize;
    uint32_t planeSize, planeStride, watermark;
    uint64_t surface;
};

bool keepFirmwareMode(const char** why) {
    char value[24] = {};
    if (BootConfig::get("zandex.safe", value, sizeof(value)) && value[0] == '1') {
        *why = "safe settings";
        return true;
    }
    if (BootConfig::get("video", value, sizeof(value)) && value[0] == 'f') {
        *why = "video=firmware";
        return true;
    }
    return false;
}

}  // namespace

bool IntelGen9Driver::adoptNativeMode(iFramebuffer& screen) {
    if (!initialized || isGen12()) {
        return false;
    }
    const char* why = nullptr;
    const uint32_t width = (readReg(REG_HTOTAL_A) & 0x1FFF) + 1;
    const uint32_t height = (readReg(REG_VTOTAL_A) & 0x1FFF) + 1;
    const uint32_t scaler = readReg(REG_PS_CTRL_A1);
    const uint32_t ddb = readReg(REG_PLANE_BUF_CFG_A);
    const uint32_t ddbBlocks = ((ddb >> 16) & 0x3FF) + 1 - (ddb & 0x3FF);
    // Rows start on 64 bytes, PLANE_STRIDE's unit.
    const uint32_t stride = (width * 4 + PLANE_STRIDE_UNIT - 1) & ~(PLANE_STRIDE_UNIT - 1);
    // Watermark level 0: refill the FIFO once less than two lines are left,
    // far above the few blocks the memory's latency asks for. The deeper
    // levels (memory in self-refresh) stay off, as the firmware has them.
    const uint32_t lineBlocks = (width * 4 + kDdbBlock - 1) / kDdbBlock;
    const uint32_t wmBlocks = 2 * lineBlocks + 1;
    if (keepFirmwareMode(&why)) {
    } else if (!(readReg(REG_TRANS_DDI_FUNC_CTL_A) & (1u << 31)) || !(readReg(REG_PIPECONF_A) & (1u << 30)) ||
               (readReg(REG_TRANS_DDI_FUNC_CTL_EDP) & (1u << 31))) {
        why = "transcoder A does not drive the screen alone";
    } else if (width == display.width && height == display.height) {
        why = "it is the monitor's mode already";
    } else if (width < display.width || height < display.height || width > 4096) {
        why = "the mode is not larger than the picture, or too large";
    } else if (!(scaler & PS_SCALER_EN) || (scaler & PS_BINDING_MASK) || (readReg(REG_PS_CTRL_A2) & PS_SCALER_EN)) {
        why = "the pipe's first scaler is not what fits the picture";
    } else if ((readReg(REG_PLANE_CTL_A) & (PLANE_CTL_ENABLE | PLANE_CTL_FORMAT_MASK | PLANE_CTL_TILED_MASK)) !=
                   (PLANE_CTL_ENABLE | PLANE_CTL_FORMAT_XRGB8888) ||
               readReg(REG_PLANE_POS_A) != 0 || readReg(REG_PLANE_OFFSET_A) != 0) {
        why = "the plane is not a linear XRGB one at the origin";
    } else if (ddbBlocks > 1024 || ddbBlocks < 2 * wmBlocks) {
        why = "the plane's share of the display buffer is too small";
    }
    if (why) {
        log("[i915] native mode: staying at ");
        logDec(display.width);
        log("x");
        logDec(display.height);
        log(" (");
        log(why);
        log(")\n");
        return false;
    }
    GpuBuffer* buffer = initializeGtt()
        ? createBuffer(static_cast<uint64_t>(stride) * height, PLANE_SURF_ALIGN, true) : nullptr;
    if (!buffer) {
        log("[i915] native mode: no framebuffer for it\n");
        return false;
    }

    const PipeState firmware = {
        readReg(REG_PIPE_SRCSZ_A), scaler, readReg(REG_PS_WIN_POS_A1), readReg(REG_PS_WIN_SZ_A1),
        readReg(REG_PLANE_SIZE_A), readReg(REG_PLANE_STRIDE_A), readReg(REG_PLANE_WM_A), display.surfaceGtt,
    };
    const PipeState native = {
        ((width - 1) << 16) | (height - 1), 0, 0, 0,
        ((height - 1) << 16) | (width - 1), stride / PLANE_STRIDE_UNIT,
        PLANE_WM_EN | (((wmBlocks + lineBlocks - 1) / lineBlocks) << 14) | wmBlocks, buffer->gttOffset,
    };

    // Written while the beam is in the upper half of the picture, so that one
    // vertical blank takes it all; true once the new surface is on screen.
    auto apply = [&](const PipeState& s) {
        uint64_t flags;
        asm volatile("pushfq; popq %0; cli" : "=r"(flags) :: "memory");
        for (int wait = 0; wait < 5000 && (readReg(REG_PIPEDSL_A) & 0x1FFF) >= height / 2; ++wait) {
            SMP::delayUs(10);
        }
        writeReg(REG_PIPE_SRCSZ_A, s.source);
        writeReg(REG_PS_CTRL_A1, s.scaler);
        writeReg(REG_PS_WIN_POS_A1, s.scalerPos);
        writeReg(REG_PS_WIN_SZ_A1, s.scalerSize);
        writeReg(REG_PLANE_WM_A, s.watermark);
        writeReg(REG_PLANE_STRIDE_A, s.planeStride);
        writeReg(REG_PLANE_SIZE_A, s.planeSize);
        writeReg(REG_PLANE_SURF_A, static_cast<uint32_t>(s.surface));   // arms the plane's
        if (flags & (1u << 9)) {
            asm volatile("sti" ::: "memory");
        }
        return flipPlane(s.surface);
    };

    const bool taken = apply(native);
    // Underruns over five frames, once the change itself is past. The bit is
    // only recorded while unmasked; the interrupt stays off (IER).
    const uint32_t imr = readReg(REG_DE_PIPE_IMR_A);
    writeReg(REG_DE_PIPE_IMR_A, imr & ~PIPE_FIFO_UNDERRUN);
    SMP::delayUs(35000);
    writeReg(REG_DE_PIPE_IIR_A, PIPE_FIFO_UNDERRUN);
    (void)readReg(REG_DE_PIPE_IIR_A);
    writeReg(REG_DE_PIPE_IIR_A, PIPE_FIFO_UNDERRUN);   // (it can hold two)
    SMP::delayUs(85000);
    const bool underrun = (readReg(REG_DE_PIPE_IIR_A) & PIPE_FIFO_UNDERRUN) != 0;
    writeReg(REG_DE_PIPE_IMR_A, imr);

    log("[i915] native mode: PIPESRC ");
    logHex(readReg(REG_PIPE_SRCSZ_A));
    log(" PS_CTRL ");
    logHex(readReg(REG_PS_CTRL_A1));
    log(" PLANE_SIZE ");
    logHex(readReg(REG_PLANE_SIZE_A));
    log(" STRIDE ");
    logHex(readReg(REG_PLANE_STRIDE_A));
    log(" WM0 ");
    logHex(readReg(REG_PLANE_WM_A));
    log(" SURFLIVE ");
    logHex(readReg(REG_PLANE_SURFLIVE_A));
    log(underrun ? " underrun=yes\n" : " underrun=no\n");
    if (!taken || underrun) {
        const bool back = apply(firmware);
        log(taken ? "[i915] native mode: the display's FIFO ran dry; " : "[i915] native mode: the display did not take it; ");
        log(back ? "the firmware's picture is back\n" : "the firmware's picture did not come back either\n");
        if (back) {
            destroyBuffer(buffer);
        }
        return false;
    }

    log("[i915] native mode: ");
    logDec(display.width);
    log("x");
    logDec(display.height);
    log(" scaled up -> ");
    logDec(width);
    log("x");
    logDec(height);
    log("\n");
    display.width = width;
    display.height = height;
    display.stride = stride;
    display.surfaceGtt = buffer->gttOffset;
    framebuffer = buffer->aperture;
    fbSize = stride * height;
    screen.switchToVirtIO(framebuffer, width, height, stride);
    return true;
}

}  // namespace intel_gen9
