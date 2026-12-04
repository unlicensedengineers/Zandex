// Intel High Definition Audio controller (hda.idrv).
//
// Step 1 of the audio plan: resets the controller, brings up the CORB/RIRB
// command rings (the immediate command interface when they do not answer) and
// walks every codec: its function groups, each widget's capabilities,
// connections and amplifier ranges, each pin's default configuration (where
// the jack is, what it is for). Everything goes to the kernel log as "[hda]"
// lines.
//
// Step 2: one output stream. The walk also keeps a model of each audio
// function group (widgets, amp caps, pin caps, default configs, connection
// lists), from which a path finder picks the analog output pins and the one
// DAC they all reach (pin <- mixer/selector ... <- DAC). The stream is the
// controller's first output stream descriptor: a ring of periods described by
// a BDL (one entry and one interrupt per period), its read position from the
// DMA position buffer. The device is handed to the kernel with audioRegister;
// its interrupt (MSI, else INTx) wakes the kernel's writer once per period.
//
// The PC's controller is the H110 PCH's (8086:a170) with a Realtek ALC221
// (10ec:0221) and Skylake's display codec (8086:2809); QEMU has ICH6
// (8086:2668, -device intel-hda) and ICH9 (8086:293e, -device ich9-intel-hda).
// References: the Intel HDA specification 1.0a, Linux's hda_intel.c,
// hdac_stream.c, hda_codec.c and hda_generic.c, QEMU's intel-hda.c and
// hda-codec.c (whose quirks are noted where they shape the code).

#include "../sdk/idrv_sdk.h"

namespace {

const IdrvKernelApi* g_api = nullptr;

// ---- Logging ---------------------------------------------------------------

struct Line {
    char text[200];
    int n = 0;
    Line& s(const char* t) {
        while (*t && n < static_cast<int>(sizeof(text)) - 2) text[n++] = *t++;
        return *this;
    }
    Line& hex(uint64_t v, int digits) {
        for (int i = digits - 1; i >= 0; --i) {
            if (n < static_cast<int>(sizeof(text)) - 2) text[n++] = "0123456789abcdef"[(v >> (4 * i)) & 0xF];
        }
        return *this;
    }
    Line& dec(uint64_t v) {
        char d[20];
        int k = 0;
        do {
            d[k++] = static_cast<char>('0' + v % 10);
            v /= 10;
        } while (v && k < 20);
        while (k && n < static_cast<int>(sizeof(text)) - 2) text[n++] = d[--k];
        return *this;
    }
    void end() {
        text[n++] = '\n';
        text[n] = 0;
        g_api->log(text);
    }
};

// ---- Registers (HDA 1.0a, section 3.3) ------------------------------------

constexpr uint32_t GCAP = 0x00;      // 16
constexpr uint32_t VMIN = 0x02;      // 8
constexpr uint32_t VMAJ = 0x03;      // 8
constexpr uint32_t GCTL = 0x08;      // 32
constexpr uint32_t STATESTS = 0x0E;  // 16
constexpr uint32_t INTCTL = 0x20;    // 32
constexpr uint32_t CORBLBASE = 0x40;
constexpr uint32_t CORBUBASE = 0x44;
constexpr uint32_t CORBWP = 0x48;    // 16
constexpr uint32_t CORBRP = 0x4A;    // 16
constexpr uint32_t CORBCTL = 0x4C;   // 8
constexpr uint32_t CORBSIZE = 0x4E;  // 8
constexpr uint32_t RIRBLBASE = 0x50;
constexpr uint32_t RIRBUBASE = 0x54;
constexpr uint32_t RIRBWP = 0x58;    // 16
constexpr uint32_t RINTCNT = 0x5A;   // 16
constexpr uint32_t RIRBCTL = 0x5C;   // 8
constexpr uint32_t RIRBSTS = 0x5D;   // 8
constexpr uint32_t RIRBSIZE = 0x5E;  // 8
constexpr uint32_t ICOI = 0x60;      // immediate command out
constexpr uint32_t ICII = 0x64;      // immediate response in
constexpr uint32_t ICIS = 0x68;      // 16: bit 0 busy, bit 1 valid
constexpr uint32_t SD_BASE = 0x80;   // stream descriptors, 0x20 each
constexpr uint32_t SD_CTL = 0x00;    // 24 bits (bytes 0-2)
constexpr uint32_t INTSTS = 0x24;    // 32
constexpr uint32_t DPLBASE = 0x70;   // DMA position buffer, bit 0 enables it
constexpr uint32_t DPUBASE = 0x74;

// Stream descriptor registers (offsets from the descriptor's base).
constexpr uint32_t SD_CTL_STREAM = 0x02;   // 8: bits 23:20 of SDnCTL, the stream tag
constexpr uint32_t SD_STS = 0x03;          // 8: write 1 to clear
constexpr uint32_t SD_LPIB = 0x04;         // 32: link position in the buffer
constexpr uint32_t SD_CBL = 0x08;          // 32: cyclic buffer length
constexpr uint32_t SD_LVI = 0x0C;          // 16: last valid BDL index
constexpr uint32_t SD_FIFOS = 0x10;        // 16
constexpr uint32_t SD_FMT = 0x12;          // 16
constexpr uint32_t SD_BDPL = 0x18;
constexpr uint32_t SD_BDPU = 0x1C;

constexpr uint8_t SD_CTL_SRST = 1u << 0;
constexpr uint8_t SD_CTL_RUN = 1u << 1;
constexpr uint8_t SD_CTL_IOCE = 1u << 2;
constexpr uint8_t SD_CTL_FEIE = 1u << 3;
constexpr uint8_t SD_CTL_DEIE = 1u << 4;
constexpr uint8_t SD_CTL_ENABLES = SD_CTL_IOCE | SD_CTL_FEIE | SD_CTL_DEIE;
constexpr uint8_t SD_STS_BCIS = 1u << 2;   // a BDL entry with IOC finished
constexpr uint8_t SD_STS_CLEAR = 0x1C;     // BCIS, FIFOE, DESE

constexpr uint32_t INTCTL_GIE = 1u << 31;
constexpr uint32_t INTCTL_CIE = 1u << 30;  // only with jacks: every response raises it

constexpr uint32_t GCTL_CRST = 1u << 0;
constexpr uint8_t CORBCTL_RUN = 1u << 1;
constexpr uint16_t CORBRP_RST = 1u << 15;
constexpr uint8_t RIRBCTL_RINTCTL = 1u << 0;
constexpr uint8_t RIRBCTL_DMAEN = 1u << 1;
constexpr uint16_t RIRBWP_RST = 1u << 15;

// PCI configuration (Intel PCH, Linux hda_intel.c).
constexpr uint16_t PCI_TCSEL = 0x44;           // traffic class select: 0 (TC0)
constexpr uint16_t PCI_CGCTL = 0x48;           // Skylake+: clock gating
constexpr uint32_t CGCTL_MISCBDCGE = 1u << 6;  // cleared during the reset
constexpr uint16_t PCI_DEVC = 0x78;            // PCH: device control
constexpr uint16_t DEVC_NOSNOOP = 1u << 11;    // cleared: the controller snoops the CPU caches

// ---- Codec verbs (HDA 1.0a, section 7.3) -----------------------------------

constexpr uint32_t VERB_GET_PARAMETER = 0xF00;
constexpr uint32_t VERB_GET_CONN_SELECT = 0xF01;
constexpr uint32_t VERB_GET_CONN_LIST = 0xF02;
constexpr uint32_t VERB_GET_POWER_STATE = 0xF05;
constexpr uint32_t VERB_GET_PIN_CONTROL = 0xF07;
constexpr uint32_t VERB_GET_PIN_SENSE = 0xF09;
constexpr uint32_t VERB_GET_EAPD = 0xF0C;
constexpr uint32_t VERB_GET_CONFIG_DEFAULT = 0xF1C;
constexpr uint32_t VERB_GET_SUBSYSTEM_ID = 0xF20;

constexpr uint32_t VERB_SET_STREAM_FORMAT = 0x2;   // 4-bit verb, 16-bit payload
constexpr uint32_t VERB_SET_AMP_GAIN_MUTE = 0x3;   // 4-bit verb, 16-bit payload
constexpr uint32_t VERB_SET_CONN_SELECT = 0x701;
constexpr uint32_t VERB_SET_POWER_STATE = 0x705;
constexpr uint32_t VERB_SET_CHANNEL_STREAMID = 0x706;
constexpr uint32_t VERB_SET_PIN_CONTROL = 0x707;
constexpr uint32_t VERB_SET_EAPD = 0x70C;
constexpr uint32_t VERB_SET_UNSOLICITED = 0x708;  // bit 7 enables, bits 5:0 the tag
constexpr uint32_t VERB_SET_PIN_SENSE = 0x709;    // starts a presence measurement
constexpr uint32_t VERB_SET_GPIO_DATA = 0x715;
constexpr uint32_t VERB_SET_GPIO_MASK = 0x716;
constexpr uint32_t VERB_SET_GPIO_DIRECTION = 0x717;

// SET_AMP_GAIN_MUTE payload bits.
constexpr uint32_t AMP_SET_OUTPUT = 1u << 15;
constexpr uint32_t AMP_SET_INPUT = 1u << 14;
constexpr uint32_t AMP_SET_LEFT = 1u << 13;
constexpr uint32_t AMP_SET_RIGHT = 1u << 12;

constexpr uint32_t PIN_CTL_OUT_EN = 0x40;
constexpr uint32_t PIN_CTL_HP_EN = 0x80;
constexpr uint32_t EAPD_ENABLE = 0x02;

// Widget capabilities (parameter 0x09).
constexpr uint32_t WCAP_IN_AMP = 1u << 1;
constexpr uint32_t WCAP_OUT_AMP = 1u << 2;
constexpr uint32_t WCAP_CONN_LIST = 1u << 8;
constexpr uint32_t WCAP_DIGITAL = 1u << 9;
constexpr uint32_t WCAP_POWER_CTL = 1u << 10;

// Pin capabilities (parameter 0x0C).
constexpr uint32_t PINCAP_TRIGGER = 1u << 1;    // presence needs a 0x709 first
constexpr uint32_t PINCAP_PRESENCE = 1u << 2;
constexpr uint32_t PINCAP_HP_DRIVE = 1u << 3;
constexpr uint32_t PINCAP_OUT = 1u << 4;
constexpr uint32_t PINCAP_EAPD = 1u << 16;

constexpr uint32_t WIDGET_OUT_CONVERTER = 0;
constexpr uint32_t WIDGET_MIXER = 2;
constexpr uint32_t WIDGET_SELECTOR = 3;
constexpr uint32_t WIDGET_PIN = 4;

// Stream format: 48 kHz (base 48k, x1, /1), 16 bits, 2 channels.
constexpr uint16_t FORMAT_48K_16_2CH = 0x0011;

constexpr uint32_t PARAM_VENDOR_ID = 0x00;
constexpr uint32_t PARAM_REVISION_ID = 0x02;
constexpr uint32_t PARAM_NODE_COUNT = 0x04;
constexpr uint32_t PARAM_FG_TYPE = 0x05;
constexpr uint32_t PARAM_AFG_CAPS = 0x08;
constexpr uint32_t PARAM_WIDGET_CAPS = 0x09;
constexpr uint32_t PARAM_PCM = 0x0A;
constexpr uint32_t PARAM_STREAM_FORMATS = 0x0B;
constexpr uint32_t PARAM_PIN_CAPS = 0x0C;
constexpr uint32_t PARAM_AMP_IN_CAPS = 0x0D;
constexpr uint32_t PARAM_CONN_LIST_LEN = 0x0E;
constexpr uint32_t PARAM_GPIO_COUNT = 0x11;
constexpr uint32_t PARAM_AMP_OUT_CAPS = 0x12;

constexpr uint32_t kNoResponse = 0xFFFFFFFFu;

struct Controller {
    IdrvPciDevice pci;
    uint64_t mmio = 0;
    uint64_t ringPhys = 0;
    volatile uint32_t* corb = nullptr;   // 256 entries
    volatile uint64_t* rirb = nullptr;   // 256 entries
    uint32_t corbEntries = 0;
    uint32_t rirbEntries = 0;
    uint16_t rirbRead = 0;               // the last RIRB entry consumed
    bool immediate = false;              // the rings did not answer: ICOI/ICII
    uint32_t timeouts = 0;
};

Controller g_hda;

// ---- The codec model (filled during the walk) ---------------------------------

constexpr uint32_t kMaxConnections = 32;

struct Widget {
    bool valid;                // it answered its widget caps
    uint8_t connCount;
    uint32_t caps;             // widget capabilities
    uint32_t ampIn;            // in-amp caps (its own or the AFG's), 0 if none
    uint32_t ampOut;           // out-amp caps, 0 if none
    uint32_t pinCaps;          // pins only
    uint32_t cfg;              // pins only: the default configuration
    uint16_t conn[kMaxConnections];
};

struct FunctionGroup {
    uint32_t codec;
    uint32_t vendor;           // the codec's vendor and device id
    uint32_t subsystem;        // the AFG's subsystem id (F20)
    uint32_t nid;              // the AFG's node
    uint32_t first;            // its first widget
    uint32_t count;
    Widget* widgets;           // count entries
};

constexpr uint32_t kMaxGroups = 8;
FunctionGroup g_groups[kMaxGroups];
uint32_t g_groupCount = 0;

uint32_t widgetType(const Widget* w) { return (w->caps >> 20) & 0xF; }

const Widget* widgetOf(const FunctionGroup& g, uint32_t nid) {
    if (!g.widgets || nid < g.first || nid >= g.first + g.count) return nullptr;
    const Widget* w = &g.widgets[nid - g.first];
    return w->valid ? w : nullptr;
}

// ---- Output paths --------------------------------------------------------------

// Mixers and selectors between a pin and its DAC (Linux allows 10; real
// codecs need one or two).
constexpr uint32_t kMaxPathMiddle = 5;
constexpr uint32_t kMaxRoutes = 8;

// pin <- node[0] <- node[1] ... <- node[count - 1] (the DAC). index[i] is the
// position of node[i] in the connection list of the node before it (the pin
// for i = 0): what a selector selects, or which input of a mixer is unmuted.
struct Path {
    uint32_t pin;
    uint32_t count;
    uint16_t node[kMaxPathMiddle + 1];
    uint8_t index[kMaxPathMiddle + 1];
};

// ---- The stream ------------------------------------------------------------------

struct BdlEntry {
    uint64_t address;
    uint32_t length;
    uint32_t flags;            // bit 0: interrupt on completion
};

struct Jack {
    uint16_t pin;
    uint8_t device;            // the default configuration's: 0 line-out, 2 headphone
    bool present;
};

constexpr uint32_t kPositionBufferOffset = 1024;   // in the command ring page, after the CORB
constexpr uint8_t kStreamTag = 1;

struct Stream {
    uint32_t index;            // stream descriptor (the first output one: GCAP.ISS)
    uint32_t base;             // its registers
    bool dma64;
    // The output: one codec's function group, its DAC and every pin routed to it.
    const FunctionGroup* group;
    uint32_t dac;
    Path routes[kMaxRoutes];
    uint32_t routeCount;
    // DMA memory, allocated by the first open and kept.
    uint64_t bdlPhys;
    volatile BdlEntry* bdl;
    uint64_t ringPhys;
    uint8_t* ring;
    uint64_t ringPages;
    volatile uint32_t* positions;   // the DMA position buffer: 8 bytes per stream
    // The open configuration.
    bool opened;
    uint32_t periodBytes;
    uint32_t periods;
    uint32_t ringBytes;
    // Interrupts.
    uint64_t periodsDone;
    bool periodPending;
    // Jacks (step 3): the routed pins whose presence the codec reports, each
    // with an unsolicited-response tag (its index + 1).
    Jack jacks[kMaxRoutes];
    uint32_t jackCount;
    uint32_t unsolicited;      // tags seen in unsolicited responses, not yet handled
    bool codecInterrupt;       // INTCTL.CIE is on: unsolicited responses interrupt
    bool pathsActive;          // activatePaths has run: pin controls are ours
    bool routeMuted[kMaxRoutes];
    // Realtek: the external amplifier's GPIO from the SKU word (0: none).
    uint32_t ampGpio;
    // The hardware volume (step 4): the DAC's output amp, kept across opens.
    uint32_t volumeStep;
    bool volumeMuted;
    bool jackChanged;          // for handle(): report IDRV_IRQ_AUDIO_JACK
};

Stream g_stream;

uint8_t rd8(uint32_t off) { return *reinterpret_cast<volatile uint8_t*>(g_hda.mmio + off); }
uint16_t rd16(uint32_t off) { return *reinterpret_cast<volatile uint16_t*>(g_hda.mmio + off); }
uint32_t rd32(uint32_t off) { return *reinterpret_cast<volatile uint32_t*>(g_hda.mmio + off); }
void wr8(uint32_t off, uint8_t v) { *reinterpret_cast<volatile uint8_t*>(g_hda.mmio + off) = v; }
void wr16(uint32_t off, uint16_t v) { *reinterpret_cast<volatile uint16_t*>(g_hda.mmio + off) = v; }
void wr32(uint32_t off, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(g_hda.mmio + off) = v; }

// Waits up to `us` microseconds for (reg & mask) == want.
template <typename Read>
bool waitFor(Read read, uint32_t mask, uint32_t want, uint32_t us) {
    for (uint32_t t = 0; t < us; t += 10) {
        if ((read() & mask) == want) return true;
        g_api->delayUs(10);
    }
    return (read() & mask) == want;
}

bool isSkylakeFamily(uint16_t device) {
    switch (device) {
    case 0xa170: case 0xa171:   // Sunrise Point-H (100/C230 series)
    case 0x9d70: case 0x9d71:   // Sunrise Point-LP
    case 0xa270: case 0xa2f0:   // Union Point (200 series)
    case 0xa348: case 0x9dc8:   // Cannon Point
        return true;
    default:
        return false;
    }
}

// ---- Commands --------------------------------------------------------------

uint32_t immediateCommand(uint32_t command) {
    if (!waitFor([] { return static_cast<uint32_t>(rd16(ICIS)); }, 1, 0, 1000)) {
        return kNoResponse;
    }
    wr16(ICIS, 2);   // clear "response valid"
    wr32(ICOI, command);
    wr16(ICIS, 1);   // busy: send
    if (!waitFor([] { return static_cast<uint32_t>(rd16(ICIS)); }, 3, 2, 10000)) {
        return kNoResponse;
    }
    return rd32(ICII);
}

// An unsolicited response (tag in bits 31:26) from the stream's codec: the
// jack with that tag changed. Handled by the interrupt's handle(), or the next
// time the stream's paths are set up.
void noteUnsolicited(uint64_t entry) {
    const uint32_t codec = static_cast<uint32_t>(entry >> 32) & 0xF;
    const uint32_t tag = static_cast<uint32_t>(entry) >> 26;
    if (g_stream.group && codec == g_stream.group->codec && tag >= 1 && tag <= g_stream.jackCount) {
        g_stream.unsolicited |= 1u << tag;
    }
}

// Reads what the controller put in the RIRB since the last command (only
// unsolicited responses can be there: a command reads its own answer).
void drainRirb() {
    if (g_hda.immediate) return;
    const uint16_t rirbWp = rd16(RIRBWP) & 0xFF;
    while (g_hda.rirbRead != rirbWp) {
        g_hda.rirbRead = static_cast<uint16_t>((g_hda.rirbRead + 1) % g_hda.rirbEntries);
        const uint64_t entry = g_hda.rirb[g_hda.rirbRead];
        if ((entry >> 32) & (1u << 4)) noteUnsolicited(entry);
    }
    wr8(RIRBSTS, 0x05);
}

// Sends one verb and waits for its answer (unsolicited responses that arrive
// meanwhile are noted for the jack handling). kNoResponse when nothing came
// within 10 ms.
uint32_t command(uint32_t codec, uint32_t nid, uint32_t verb, uint32_t payload) {
    uint32_t cmd;
    if (verb & 0xF00) {
        cmd = (codec << 28) | (nid << 20) | (verb << 8) | (payload & 0xFF);         // 12-bit verb
    } else {
        cmd = (codec << 28) | (nid << 20) | (verb << 16) | (payload & 0xFFFF);      // 4-bit verb
    }
    if (g_hda.immediate) {
        return immediateCommand(cmd);
    }
    const uint16_t wp = static_cast<uint16_t>((rd16(CORBWP) + 1) % g_hda.corbEntries);
    g_hda.corb[wp] = cmd;
    idrv_barrier();
    wr16(CORBWP, wp);
    for (uint32_t t = 0; t < 10000; t += 5) {
        const uint16_t rirbWp = rd16(RIRBWP) & 0xFF;
        while (g_hda.rirbRead != rirbWp) {
            g_hda.rirbRead = static_cast<uint16_t>((g_hda.rirbRead + 1) % g_hda.rirbEntries);
            const uint64_t entry = g_hda.rirb[g_hda.rirbRead];
            const uint32_t extended = static_cast<uint32_t>(entry >> 32);
            // Acknowledge it: QEMU stops taking commands once RINTCNT
            // responses are unacknowledged (an interrupt handler would).
            wr8(RIRBSTS, 0x05);
            if (extended & (1u << 4)) {           // unsolicited: a jack changed
                noteUnsolicited(entry);
                continue;
            }
            if ((extended & 0xF) != codec) continue;
            return static_cast<uint32_t>(entry);
        }
        g_api->delayUs(5);
    }
    if (g_hda.timeouts++ == 0) {
        Line().s("[hda] no answer to ").hex(cmd, 8).s(": CORBWP ").hex(rd16(CORBWP), 4).s(" CORBRP ").hex(rd16(CORBRP), 4)
            .s(" CORBCTL ").hex(rd8(CORBCTL), 2).s(" RIRBWP ").hex(rd16(RIRBWP), 4).s(" RIRBCTL ").hex(rd8(RIRBCTL), 2)
            .s(" RIRBSTS ").hex(rd8(RIRBSTS), 2).s(" RINTCNT ").hex(rd16(RINTCNT), 4).s(" GCTL ").hex(rd32(GCTL), 8)
            .s(" corb[1] ").hex(g_hda.corb[1], 8).end();
    }
    return kNoResponse;
}

uint32_t param(uint32_t codec, uint32_t nid, uint32_t which) {
    return command(codec, nid, VERB_GET_PARAMETER, which);
}

// ---- Bring-up ---------------------------------------------------------------

bool resetController() {
    // Stop the rings and every stream first (the firmware or a previous boot
    // may have left them running).
    wr8(CORBCTL, 0);
    wr8(RIRBCTL, 0);
    const uint16_t gcap = rd16(GCAP);
    const uint32_t streams = ((gcap >> 12) & 0xF) + ((gcap >> 8) & 0xF) + ((gcap >> 3) & 0x1F);
    for (uint32_t i = 0; i < streams; ++i) {
        wr8(SD_BASE + i * 0x20 + SD_CTL, 0);
    }
    wr32(INTCTL, 0);

    const bool skl = g_hda.pci.vendorId == 0x8086 && isSkylakeFamily(g_hda.pci.deviceId);
    uint32_t cgctl = 0;
    if (skl) {
        cgctl = g_api->pciRead(&g_hda.pci, PCI_CGCTL, 4);
        g_api->pciWrite(&g_hda.pci, PCI_CGCTL, 4, cgctl & ~CGCTL_MISCBDCGE);
    }

    wr32(GCTL, rd32(GCTL) & ~GCTL_CRST);
    const bool down = waitFor([] { return rd32(GCTL); }, GCTL_CRST, 0, 100000);
    g_api->delayUs(100);
    wr32(GCTL, rd32(GCTL) | GCTL_CRST);
    const bool up = waitFor([] { return rd32(GCTL); }, GCTL_CRST, GCTL_CRST, 100000);
    // Codecs announce themselves within 25 frames (521 us) of the reset.
    g_api->delayUs(1000);

    if (skl) {
        g_api->pciWrite(&g_hda.pci, PCI_CGCTL, 4, cgctl | CGCTL_MISCBDCGE);
    }
    if (!down || !up) {
        Line().s("[hda] controller reset failed (CRST ").s(down ? "set" : "stuck").s(")").end();
        return false;
    }
    return true;
}

uint32_t ringEntries(uint8_t sizeReg, uint8_t* sizeBits) {
    const uint8_t cap = sizeReg >> 4;
    if (cap & 4) { *sizeBits = 2; return 256; }
    if (cap & 2) { *sizeBits = 1; return 16; }
    *sizeBits = 0;
    return 2;
}

bool startRings(bool dma64) {
    void* virt = nullptr;
    g_hda.ringPhys = g_api->dmaAlloc(1, dma64 ? 0 : (1ULL << 32), &virt);
    if (!g_hda.ringPhys) {
        return false;
    }
    g_hda.corb = static_cast<volatile uint32_t*>(virt);                                  // 1 KiB
    g_hda.rirb = reinterpret_cast<volatile uint64_t*>(static_cast<uint8_t*>(virt) + 2048);   // 2 KiB

    uint8_t bits = 0;
    g_hda.corbEntries = ringEntries(rd8(CORBSIZE), &bits);
    wr8(CORBSIZE, static_cast<uint8_t>((rd8(CORBSIZE) & ~3u) | bits));
    wr32(CORBLBASE, static_cast<uint32_t>(g_hda.ringPhys));
    wr32(CORBUBASE, static_cast<uint32_t>(g_hda.ringPhys >> 32));
    wr16(CORBWP, 0);
    // Reset the read pointer: set the bit, see it set, clear it, see it clear
    // (some controllers never show it set; Linux carries on then).
    wr16(CORBRP, CORBRP_RST);
    waitFor([] { return static_cast<uint32_t>(rd16(CORBRP)); }, CORBRP_RST, CORBRP_RST, 1000);
    wr16(CORBRP, 0);
    waitFor([] { return static_cast<uint32_t>(rd16(CORBRP)); }, CORBRP_RST, 0, 1000);
    wr8(CORBCTL, CORBCTL_RUN);

    g_hda.rirbEntries = ringEntries(rd8(RIRBSIZE), &bits);
    wr8(RIRBSIZE, static_cast<uint8_t>((rd8(RIRBSIZE) & ~3u) | bits));
    const uint64_t rirbPhys = g_hda.ringPhys + 2048;
    wr32(RIRBLBASE, static_cast<uint32_t>(rirbPhys));
    wr32(RIRBUBASE, static_cast<uint32_t>(rirbPhys >> 32));
    wr16(RIRBWP, RIRBWP_RST);
    wr16(RINTCNT, 1);
    wr8(RIRBSTS, 0xFF);
    // Responses are polled (the codec interrupt, INTCTL.CIE, is only turned
    // on for jacks' unsolicited responses, setUpOutput), but the response
    // flag is enabled: QEMU counts responses until it is cleared and stops
    // taking commands at RINTCNT otherwise.
    wr8(RIRBCTL, RIRBCTL_DMAEN | RIRBCTL_RINTCTL);
    g_hda.rirbRead = 0;
    return true;
}

// ---- The codec walk ----------------------------------------------------------

const char* widgetTypeName(uint32_t type) {
    static const char* const kNames[16] = {"out", "in", "mixer", "select", "pin", "power", "knob", "beep",
                                           "?8", "?9", "?a", "?b", "?c", "?d", "?e", "vendor"};
    return kNames[type & 0xF];
}

const char* deviceName(uint32_t device) {
    static const char* const kNames[16] = {"line-out", "speaker", "headphone", "cd", "spdif-out", "digital-out",
                                           "modem-line", "modem-handset", "line-in", "aux", "mic", "telephony",
                                           "spdif-in", "digital-in", "?", "other"};
    return kNames[device & 0xF];
}

const char* connectivityName(uint32_t c) {
    static const char* const kNames[4] = {"jack", "none", "fixed", "jack+fixed"};
    return kNames[c & 3];
}

const char* locationName(uint32_t loc) {
    switch (loc & 0xF) {
    case 0: return (loc >> 4) == 1 ? "internal" : "external";
    case 1: return "rear";
    case 2: return "front";
    case 3: return "left";
    case 4: return "right";
    case 5: return "top";
    case 6: return "bottom";
    case 7: return (loc >> 4) == 0 ? "rear-panel" : "special";
    case 8: return "drive-bay";
    default: return "?";
    }
}

const char* colorName(uint32_t c) {
    static const char* const kNames[16] = {"unknown", "black", "grey", "blue", "green", "red", "orange", "yellow",
                                           "purple", "pink", "?a", "?b", "?c", "?d", "white", "other"};
    return kNames[c & 0xF];
}

// The connection list, ranges expanded (at most 32 entries are kept).
uint32_t connections(uint32_t codec, uint32_t nid, uint32_t* out, uint32_t max) {
    const uint32_t len = param(codec, nid, PARAM_CONN_LIST_LEN);
    if (len == kNoResponse) return 0;
    const bool longForm = len & 0x80;
    const uint32_t count = len & 0x7F;
    const uint32_t perWord = longForm ? 2 : 4;
    const uint32_t bits = longForm ? 16 : 8;
    uint32_t n = 0;
    uint32_t previous = 0;
    for (uint32_t i = 0; i < count; i += perWord) {
        const uint32_t word = command(codec, nid, VERB_GET_CONN_LIST, i);
        if (word == kNoResponse) break;
        for (uint32_t k = 0; k < perWord && i + k < count; ++k) {
            const uint32_t raw = (word >> (k * bits)) & ((1u << bits) - 1);
            const bool range = raw & (1u << (bits - 1));
            const uint32_t id = raw & ((1u << (bits - 1)) - 1);
            if (range && previous && id > previous) {
                for (uint32_t r = previous + 1; r <= id && n < max; ++r) out[n++] = r;
            } else if (n < max) {
                out[n++] = id;
            }
            previous = id;
        }
    }
    return n;
}

void logAmp(Line& line, const char* which, uint32_t caps) {
    // offset 6:0, steps 14:8, step size 22:16 (0.25 dB units, minus one), mute 31
    const uint32_t steps = (caps >> 8) & 0x7F;
    const uint32_t stepQuarterDb = ((caps >> 16) & 0x7F) + 1;
    line.s(" ").s(which).s("=").dec(steps + 1).s("x").dec(stepQuarterDb * 25).s("cdB");
    line.s(" 0dB@").dec(caps & 0x7F);
    if (caps & (1u << 31)) line.s(" mute");
}

// Logs one widget and records it in `model` (null when there is no model).
void walkWidget(uint32_t codec, uint32_t nid, uint32_t afgAmpIn, uint32_t afgAmpOut, Widget* model) {
    const uint32_t caps = param(codec, nid, PARAM_WIDGET_CAPS);
    if (caps == kNoResponse) {
        Line().s("[hda]   0x").hex(nid, 2).s(" no answer").end();
        return;
    }
    Widget scratch{};
    Widget* w = model ? model : &scratch;
    w->valid = true;
    w->caps = caps;
    const uint32_t type = (caps >> 20) & 0xF;
    Line line;
    line.s("[hda]   0x").hex(nid, 2).s(" ").s(widgetTypeName(type)).s(" caps=").hex(caps, 8);
    if (caps & 1) line.s(" stereo");
    if (caps & (1u << 9)) line.s(" digital");

    const bool ampOverride = caps & (1u << 3);
    // An unanswered amp caps query counts as no amp (no amp verbs are sent).
    if (caps & (1u << 1)) {
        const uint32_t ampIn = ampOverride ? param(codec, nid, PARAM_AMP_IN_CAPS) : afgAmpIn;
        w->ampIn = ampIn == kNoResponse ? 0 : ampIn;
        logAmp(line, "in-amp", ampIn);
    }
    if (caps & (1u << 2)) {
        const uint32_t ampOut = ampOverride ? param(codec, nid, PARAM_AMP_OUT_CAPS) : afgAmpOut;
        w->ampOut = ampOut == kNoResponse ? 0 : ampOut;
        logAmp(line, "out-amp", ampOut);
    }

    if (type == 4) {   // pin
        const uint32_t pinCaps = param(codec, nid, PARAM_PIN_CAPS);
        const uint32_t cfg = command(codec, nid, VERB_GET_CONFIG_DEFAULT, 0);
        w->pinCaps = pinCaps == kNoResponse ? 0 : pinCaps;
        w->cfg = cfg;
        const uint32_t ctl = command(codec, nid, VERB_GET_PIN_CONTROL, 0);
        line.s(" pincaps=").hex(pinCaps, 8).s(" cfg=").hex(cfg, 8).s(" ctl=").hex(ctl & 0xFF, 2);
        if (pinCaps & (1u << 16)) {
            line.s(" eapd=").hex(command(codec, nid, VERB_GET_EAPD, 0) & 0xFF, 2);
        }
        line.end();
        // The default configuration, decoded (what the board maker says the pin is).
        Line d;
        d.s("[hda]        ").s(connectivityName(cfg >> 30)).s(" ").s(locationName((cfg >> 24) & 0x3F))
            .s(" ").s(deviceName((cfg >> 20) & 0xF)).s(" ").s(colorName((cfg >> 12) & 0xF))
            .s(" assoc=").dec((cfg >> 4) & 0xF).s(" seq=").dec(cfg & 0xF);
        if (pinCaps & (1u << 4)) d.s(" out");
        if (pinCaps & (1u << 5)) d.s(" in");
        if (pinCaps & (1u << 3)) d.s(" hp-drive");
        if (pinCaps & (1u << 2)) {
            d.s(" detect");
            const uint32_t sense = command(codec, nid, VERB_GET_PIN_SENSE, 0);
            if (sense != kNoResponse) d.s(sense & (1u << 31) ? "(plugged)" : "(empty)");
        }
        d.end();
    } else if (type == 0 || type == 1) {   // converters
        const uint32_t pcm = param(codec, nid, PARAM_PCM);
        line.s(" pcm=").hex(pcm, 8);
        line.end();
    } else {
        line.end();
    }

    if (caps & (1u << 8)) {   // a connection list
        uint32_t conn[32];
        const uint32_t n = connections(codec, nid, conn, 32);
        w->connCount = static_cast<uint8_t>(n);
        for (uint32_t i = 0; i < n; ++i) w->conn[i] = static_cast<uint16_t>(conn[i]);
        if (n) {
            Line c;
            c.s("[hda]        from");
            for (uint32_t i = 0; i < n; ++i) c.s(" 0x").hex(conn[i], 2);
            if (n > 1 && type != 2) {   // a mixer sums them all; others pick one
                const uint32_t sel = command(codec, nid, VERB_GET_CONN_SELECT, 0);
                if (sel != kNoResponse) c.s(" (selected ").dec(sel & 0xFF).s(")");
            }
            c.end();
        }
    }
    const uint32_t power = command(codec, nid, VERB_GET_POWER_STATE, 0);
    (void)power;
}

void walkCodec(uint32_t codec) {
    const uint32_t vendor = param(codec, 0, PARAM_VENDOR_ID);
    if (vendor == kNoResponse) {
        Line().s("[hda] codec ").dec(codec).s(": no answer").end();
        return;
    }
    const uint32_t revision = param(codec, 0, PARAM_REVISION_ID);
    const uint32_t nodes = param(codec, 0, PARAM_NODE_COUNT);
    Line().s("[hda] codec ").dec(codec).s(": ").hex(vendor >> 16, 4).s(":").hex(vendor & 0xFFFF, 4)
        .s(" rev ").hex(revision, 8).end();
    const uint32_t firstFg = (nodes >> 16) & 0xFF;
    const uint32_t fgCount = nodes & 0xFF;
    for (uint32_t fg = firstFg; fg < firstFg + fgCount; ++fg) {
        const uint32_t fgType = param(codec, fg, PARAM_FG_TYPE) & 0xFF;
        const uint32_t subsystem = command(codec, fg, VERB_GET_SUBSYSTEM_ID, 0);
        const uint32_t widgets = param(codec, fg, PARAM_NODE_COUNT);
        const uint32_t first = (widgets >> 16) & 0xFF;
        const uint32_t count = widgets & 0xFF;
        Line l;
        l.s("[hda]  fg 0x").hex(fg, 2).s(fgType == 1 ? " audio" : fgType == 2 ? " modem" : " other")
            .s(" subsystem ").hex(subsystem, 8).s(" widgets 0x").hex(first, 2).s("-0x").hex(first + count - 1, 2);
        if (fgType != 1) {
            l.end();
            continue;
        }
        const uint32_t afgCaps = param(codec, fg, PARAM_AFG_CAPS);
        const uint32_t pcm = param(codec, fg, PARAM_PCM);
        const uint32_t formats = param(codec, fg, PARAM_STREAM_FORMATS);
        const uint32_t gpio = param(codec, fg, PARAM_GPIO_COUNT);
        l.s(" caps=").hex(afgCaps, 8).s(" pcm=").hex(pcm, 8).s(" formats=").hex(formats, 8)
            .s(" gpio=").hex(gpio, 8).end();
        const uint32_t ampIn = param(codec, fg, PARAM_AMP_IN_CAPS);
        const uint32_t ampOut = param(codec, fg, PARAM_AMP_OUT_CAPS);
        // The model of this group, for the path finder (none if the table is
        // full or the heap is out: the walk is still logged).
        Widget* model = nullptr;
        if (g_groupCount < kMaxGroups && count) {
            model = static_cast<Widget*>(g_api->alloc(count * sizeof(Widget)));
            if (model) {
                g_api->memset(model, 0, count * sizeof(Widget));
                g_groups[g_groupCount++] = {codec, vendor, subsystem, fg, first, count, model};
            }
        }
        for (uint32_t nid = first; nid < first + count; ++nid) {
            walkWidget(codec, nid, ampIn, ampOut, model ? &model[nid - first] : nullptr);
        }
    }
}

// ---- The path finder ---------------------------------------------------------------

bool isOutputPin(const Widget* w) {
    if (widgetType(w) != WIDGET_PIN || (w->caps & WCAP_DIGITAL) || !(w->pinCaps & PINCAP_OUT)) return false;
    if ((w->cfg >> 30) == 1) return false;   // connectivity: none (not wired up)
    const uint32_t device = (w->cfg >> 20) & 0xF;
    return device <= 2;                      // line-out, speaker, headphone
}

// Depth-first through the connection lists of `from`, over mixers and
// selectors, to an analog output converter (`target`, or any when 0). On
// success `path` holds the nodes after `from`.
bool findPath(const FunctionGroup& g, uint32_t from, uint32_t target, Path& path, uint32_t* visited) {
    const Widget* w = widgetOf(g, from);
    if (!w) return false;
    for (uint32_t i = 0; i < w->connCount; ++i) {
        const uint32_t next = w->conn[i];
        const Widget* n = widgetOf(g, next);
        if (!n) continue;
        const uint32_t bit = next - g.first;
        if (visited[bit / 32] & (1u << (bit % 32))) continue;
        const uint32_t type = widgetType(n);
        if (type == WIDGET_OUT_CONVERTER) {
            if ((n->caps & WCAP_DIGITAL) || (target && next != target)) continue;
            path.node[path.count] = static_cast<uint16_t>(next);
            path.index[path.count] = static_cast<uint8_t>(i);
            ++path.count;
            return true;
        }
        if ((type == WIDGET_MIXER || type == WIDGET_SELECTOR) && path.count < kMaxPathMiddle) {
            visited[bit / 32] |= 1u << (bit % 32);
            path.node[path.count] = static_cast<uint16_t>(next);
            path.index[path.count] = static_cast<uint8_t>(i);
            ++path.count;
            if (findPath(g, next, target, path, visited)) return true;
            --path.count;
        }
    }
    return false;
}

// Picks the DAC the stream plays through and the pins routed to it, logging
// each output pin. False when no output pin reaches a DAC.
bool findOutputs() {
    struct Candidate {
        const FunctionGroup* group;
        uint32_t nid;
        uint32_t order;   // association << 4 | sequence
    };
    constexpr uint32_t kMaxCandidates = 16;
    Candidate pins[kMaxCandidates];
    uint32_t pinCount = 0;
    for (uint32_t gi = 0; gi < g_groupCount; ++gi) {
        const FunctionGroup& g = g_groups[gi];
        for (uint32_t nid = g.first; nid < g.first + g.count && pinCount < kMaxCandidates; ++nid) {
            const Widget* w = widgetOf(g, nid);
            if (!w || !isOutputPin(w)) continue;
            // Insertion sort by association, then sequence (the board maker's
            // priority: the first is the main output); ties keep walk order.
            const uint32_t order = ((w->cfg >> 4) & 0xF) << 4 | (w->cfg & 0xF);
            uint32_t at = pinCount++;
            while (at > 0 && pins[at - 1].order > order) {
                pins[at] = pins[at - 1];
                --at;
            }
            pins[at] = {&g, nid, order};
        }
    }

    Stream& s = g_stream;
    s.group = nullptr;
    s.dac = 0;
    s.routeCount = 0;
    for (uint32_t p = 0; p < pinCount; ++p) {
        const FunctionGroup& g = *pins[p].group;
        const Widget* pin = widgetOf(g, pins[p].nid);
        Path path{};
        path.pin = pins[p].nid;
        uint32_t visited[256 / 32] = {};
        bool found = false;
        if (!s.group) {
            found = findPath(g, path.pin, 0, path, visited);
        } else if (s.group == &g) {
            // Every other output plays the same stream (jack muting is step 3).
            found = findPath(g, path.pin, s.dac, path, visited);
        }
        Line line;
        line.s("[hda] output: pin 0x").hex(path.pin, 2).s(" ").s(deviceName((pin->cfg >> 20) & 0xF));
        if (!found) {
            line.s(": no path").end();
            continue;
        }
        if (!s.group) {
            s.group = &g;
            s.dac = path.node[path.count - 1];
        }
        for (uint32_t i = 0; i + 1 < path.count; ++i) line.s(" <- 0x").hex(path.node[i], 2);
        line.s(" <- dac 0x").hex(s.dac, 2).end();
        if (s.routeCount < kMaxRoutes) s.routes[s.routeCount++] = path;
    }
    return s.group != nullptr;
}

// ---- Codec side of the stream ---------------------------------------------------

// Unmutes a widget's output amp at 0 dB (the caps' offset), if it has one.
// Amp-less nodes get no amp verb: QEMU's codec applies an amp verb sent to any
// node of its stream (pin, AFG) to the DAC.
void unmuteOutput(uint32_t codec, uint32_t nid, const Widget* w) {
    if (!(w->caps & WCAP_OUT_AMP) || !w->ampOut) return;
    command(codec, nid, VERB_SET_AMP_GAIN_MUTE,
            AMP_SET_OUTPUT | AMP_SET_LEFT | AMP_SET_RIGHT | (w->ampOut & 0x7F));
}

// Unmutes input `index` of a mixer at 0 dB.
void unmuteInput(uint32_t codec, uint32_t nid, const Widget* w, uint32_t index) {
    if (!(w->caps & WCAP_IN_AMP) || !w->ampIn) return;
    command(codec, nid, VERB_SET_AMP_GAIN_MUTE,
            AMP_SET_INPUT | AMP_SET_LEFT | AMP_SET_RIGHT | ((index & 0xF) << 8) | (w->ampIn & 0x7F));
}

// ---- Realtek, jacks (audio plan step 3) ------------------------------------------

// Mutes every mixer input no route uses: Realtek's analog loopback mixer (0x0b
// on the ALC221, fed by the input pins) reaches the output mixers' second
// inputs, so an unmuted one adds whatever the mic/line-in pins pick up (hum).
// Linux's generic parser mutes them the same way. Mixers only: the codec's
// selectors pick one input anyway.
uint32_t muteUnusedMixerInputs() {
    const Stream& s = g_stream;
    const FunctionGroup& g = *s.group;
    uint32_t muted = 0;
    for (uint32_t nid = g.first; nid < g.first + g.count; ++nid) {
        const Widget* w = widgetOf(g, nid);
        if (!w || widgetType(w) != WIDGET_MIXER || !(w->caps & WCAP_IN_AMP) || !w->ampIn) continue;
        for (uint32_t i = 0; i < w->connCount && i < 16; ++i) {
            bool used = false;
            for (uint32_t r = 0; r < s.routeCount && !used; ++r) {
                const Path& path = s.routes[r];
                for (uint32_t k = 0; k + 1 < path.count; ++k) {
                    if (path.node[k] == nid && path.index[k + 1] == i) used = true;
                }
            }
            if (used) continue;
            command(g.codec, nid, VERB_SET_AMP_GAIN_MUTE,
                    AMP_SET_INPUT | AMP_SET_LEFT | AMP_SET_RIGHT | (i << 8) | 0x80 | (w->ampIn & 0x7F));
            ++muted;
        }
    }
    return muted;
}

// Realtek's SKU word, as Linux's alc_subsystem_id reads it: the codec's
// subsystem id when it differs from the PCI one, else pin 0x1d's default
// configuration (0x17 on the ALC260), checked by its checksum. Bits 5:3 name
// a GPIO that switches an external amplifier on. Returns the GPIO bit (0: none).
uint32_t realtekAmpGpio(const FunctionGroup& g) {
    uint32_t ass = g.subsystem & 0xFFFF;
    const uint32_t pciSubsystem = g_api->pciRead(&g_hda.pci, 0x2E, 2);
    const char* source = "subsystem id";
    if (!(ass != pciSubsystem && (ass & 1))) {
        const uint32_t nid = g.vendor == 0x10ec0260 ? 0x17 : 0x1d;
        const Widget* w = widgetOf(g, nid);
        ass = w ? w->cfg : 0;
        source = nid == 0x17 ? "pin 0x17" : "pin 0x1d";
        uint32_t ones = 0;
        for (uint32_t i = 1; i < 16; ++i) ones += (ass >> i) & 1;
        if (!(ass & 1) || (ass >> 30) != 1 || ((ass >> 16) & 0xF) != ones) {
            Line().s("[hda] codec ").dec(g.codec).s(" sku ").hex(ass, 8).s(" (").s(source)
                .s("): not valid, no external amp").end();
            return 0;
        }
    }
    const uint32_t amp = (ass & 0x38) >> 3;
    const uint32_t gpio = amp == 1 ? 0x01 : amp == 3 ? 0x02 : amp == 7 ? 0x04 : 0;
    Line line;
    line.s("[hda] codec ").dec(g.codec).s(" sku ").hex(ass, 8).s(" (").s(source).s("): ");
    if (gpio) {
        line.s("external amp on gpio").dec(gpio == 1 ? 0 : gpio == 2 ? 1 : 2).end();
    } else {
        line.s("no external amp").end();
    }
    return gpio;
}

// Presence on a pin: bit 31 of its pin sense, after a measurement when the
// pin needs one (pincaps bit 1, as Linux's read_pin_sense).
bool pinPresent(uint32_t codec, uint32_t nid, const Widget* w) {
    if (w->pinCaps & PINCAP_TRIGGER) command(codec, nid, VERB_SET_PIN_SENSE, 0);
    const uint32_t sense = command(codec, nid, VERB_GET_PIN_SENSE, 0);
    return sense != kNoResponse && (sense & (1u << 31));
}

// Linux's is_jack_detectable: presence detect, a jack (not fixed), and the
// default configuration does not say "no presence detect" (misc bit 0).
bool jackDetectable(const Widget* w) {
    return (w->pinCaps & PINCAP_PRESENCE) && (w->cfg >> 30) == 0 && !((w->cfg >> 8) & 1);
}

const char* jackName(uint32_t device) { return device == 2 ? "headphone" : "line-out"; }

// The pin control an output route wants when it is not muted.
uint32_t pinTarget(const Widget* pin) {
    uint32_t ctl = PIN_CTL_OUT_EN;
    if (((pin->cfg >> 20) & 0xF) == 2 && (pin->pinCaps & PINCAP_HP_DRIVE)) ctl |= PIN_CTL_HP_EN;
    return ctl;
}

// Linux's automute (snd_hda_gen_update_outputs): a plugged headphone mutes
// the speakers and the line-outs, a plugged line-out the speakers. Muting is
// the pin control at 0 and EAPD off; headphones are never muted.
void applyAutomute(bool logChanges) {
    Stream& s = g_stream;
    if (!s.pathsActive) return;
    bool headphone = false;
    bool lineOut = false;
    for (uint32_t j = 0; j < s.jackCount; ++j) {
        if (!s.jacks[j].present) continue;
        if (s.jacks[j].device == 2) headphone = true;
        if (s.jacks[j].device == 0) lineOut = true;
    }
    const FunctionGroup& g = *s.group;
    for (uint32_t r = 0; r < s.routeCount; ++r) {
        const uint32_t nid = s.routes[r].pin;
        const Widget* pin = widgetOf(g, nid);
        const uint32_t device = (pin->cfg >> 20) & 0xF;
        const bool mute = (device == 1 && (headphone || lineOut)) || (device == 0 && headphone);
        command(g.codec, nid, VERB_SET_PIN_CONTROL, mute ? 0 : pinTarget(pin));
        if (pin->pinCaps & PINCAP_EAPD) command(g.codec, nid, VERB_SET_EAPD, mute ? 0 : EAPD_ENABLE);
        if (logChanges && mute != s.routeMuted[r]) {
            Line().s("[hda] output: pin 0x").hex(nid, 2).s(" ").s(deviceName(device))
                .s(mute ? " muted (" : " on (").s(headphone ? "headphone plugged" : lineOut ? "line-out plugged" : "nothing plugged")
                .s(")").end();
        }
        s.routeMuted[r] = mute;
    }
}

// Reads every jack's presence again; logs the ones that changed.
void readJacks(bool logChanges) {
    Stream& s = g_stream;
    const FunctionGroup& g = *s.group;
    for (uint32_t j = 0; j < s.jackCount; ++j) {
        Jack& jack = s.jacks[j];
        const bool present = pinPresent(g.codec, jack.pin, widgetOf(g, jack.pin));
        if (present != jack.present) {
            s.jackChanged = true;
            if (logChanges) {
                Line().s("[hda] jack 0x").hex(jack.pin, 2).s(" ").s(jackName(jack.device))
                    .s(present ? ": plugged" : ": unplugged").end();
            }
        }
        jack.present = present;
    }
}

// At probe: the routed pins that report presence get an unsolicited tag, so
// the codec tells us when something is plugged in (the RIRB interrupt).
void setUpJacks() {
    Stream& s = g_stream;
    const FunctionGroup& g = *s.group;
    s.jackCount = 0;
    for (uint32_t r = 0; r < s.routeCount; ++r) {
        const Widget* pin = widgetOf(g, s.routes[r].pin);
        const uint32_t device = (pin->cfg >> 20) & 0xF;
        if (device == 1 || !jackDetectable(pin)) continue;   // speakers are fixed
        Jack& jack = s.jacks[s.jackCount++];
        jack.pin = static_cast<uint16_t>(s.routes[r].pin);
        jack.device = static_cast<uint8_t>(device);
        jack.present = pinPresent(g.codec, jack.pin, pin);
        Line line;
        line.s("[hda] jack 0x").hex(jack.pin, 2).s(" ").s(jackName(device)).s(jack.present ? ": plugged" : ": empty");
        if (g_hda.immediate) {
            line.s(" (no unsolicited responses with immediate commands: read at open only)").end();
            continue;
        }
        command(g.codec, jack.pin, VERB_SET_UNSOLICITED, 0x80 | s.jackCount);   // tag = index + 1
        line.s(", unsolicited tag ").dec(s.jackCount).end();
    }
}

// ---- The hardware volume (step 4) ----------------------------------------------

// The DAC's output amp is the volume: its steps, their size and the 0 dB one
// come from its amp caps (offset 6:0, steps 14:8, step size 22:16 in quarter
// dB minus one, mute 31). The PC's ALC221: 88 steps of 0.75 dB, 0 dB at 87;
// QEMU's: 75 steps, 0 dB at 74 (its codec scales the samples linearly).
const Widget* dacWidget() {
    return g_stream.group ? widgetOf(*g_stream.group, g_stream.dac) : nullptr;
}

uint32_t dacAmpCaps() {
    const Widget* dac = dacWidget();
    return dac && (dac->caps & WCAP_OUT_AMP) ? dac->ampOut : 0;
}

void applyVolume() {
    const uint32_t caps = dacAmpCaps();
    if (!caps) return;
    const uint32_t steps = ((caps >> 8) & 0x7F) + 1;
    uint32_t step = g_stream.volumeStep < steps ? g_stream.volumeStep : steps - 1;
    uint32_t mute = 0;
    if (g_stream.volumeMuted) {
        if (caps & (1u << 31)) mute = 0x80;
        else step = 0;   // no mute bit: the quietest setting
    }
    command(g_stream.group->codec, g_stream.dac, VERB_SET_AMP_GAIN_MUTE,
            AMP_SET_OUTPUT | AMP_SET_LEFT | AMP_SET_RIGHT | mute | step);
}

// Powers the function group up, points the DAC at the stream tag with the
// format, and opens every routed path (amps, selections, pin outputs, EAPD).
// Runs while the stream is stopped: QEMU 11's codec stops its pacing timer for
// good when the format changes on a running stream.
void activatePaths() {
    Stream& s = g_stream;
    const FunctionGroup& g = *s.group;
    const uint32_t codec = g.codec;

    command(codec, g.nid, VERB_SET_POWER_STATE, 0);   // D0
    // The actual state (bits 7:4) follows within a few ms on real codecs.
    for (uint32_t t = 0; t < 10000; t += 100) {
        const uint32_t state = command(codec, g.nid, VERB_GET_POWER_STATE, 0);
        if (state == kNoResponse || ((state >> 4) & 0xF) == 0) break;
        g_api->delayUs(100);
    }
    for (uint32_t nid = g.first; nid < g.first + g.count; ++nid) {
        const Widget* w = widgetOf(g, nid);
        if (w && (w->caps & WCAP_POWER_CTL)) command(codec, nid, VERB_SET_POWER_STATE, 0);
    }

    // Stream and channel first, then the format (Linux's order, with its 1 ms
    // pause before the format).
    command(codec, s.dac, VERB_SET_CHANNEL_STREAMID, static_cast<uint32_t>(kStreamTag) << 4);
    g_api->delayUs(1000);
    command(codec, s.dac, VERB_SET_STREAM_FORMAT, FORMAT_48K_16_2CH);
    applyVolume();

    for (uint32_t r = 0; r < s.routeCount; ++r) {
        const Path& path = s.routes[r];
        const Widget* pin = widgetOf(g, path.pin);
        unmuteOutput(codec, path.pin, pin);
        if (pin->connCount > 1) command(codec, path.pin, VERB_SET_CONN_SELECT, path.index[0]);
        // The mixers and selectors between the pin and the DAC.
        for (uint32_t i = 0; i + 1 < path.count; ++i) {
            const uint32_t nid = path.node[i];
            const Widget* w = widgetOf(g, nid);
            unmuteOutput(codec, nid, w);
            const uint32_t next = path.index[i + 1];   // where the DAC's side comes in
            if (widgetType(w) == WIDGET_MIXER) {
                unmuteInput(codec, nid, w, next);      // a mixer sums: never a select
            } else if (w->connCount > 1) {
                command(codec, nid, VERB_SET_CONN_SELECT, next);
            }
        }
    }

    // Step 3: the loopback's inputs off, the external amplifier on (Realtek),
    // then the pin outputs and EAPD as the jacks say (automute).
    const uint32_t muted = muteUnusedMixerInputs();
    if (s.ampGpio) {
        command(codec, g.nid, VERB_SET_GPIO_MASK, s.ampGpio);
        command(codec, g.nid, VERB_SET_GPIO_DIRECTION, s.ampGpio);
        command(codec, g.nid, VERB_SET_GPIO_DATA, s.ampGpio);
    }
    const bool first = !s.pathsActive;
    s.pathsActive = true;
    s.unsolicited = 0;
    readJacks(!first);
    applyAutomute(!first);
    if (first) {
        Line line;
        line.s("[hda] paths active: ").dec(muted).s(" unused mixer inputs muted");
        for (uint32_t r = 0; r < s.routeCount; ++r) {
            if (s.routeMuted[r]) line.s(", pin 0x").hex(s.routes[r].pin, 2).s(" muted by a jack");
        }
        line.end();
    }
}

// ---- Controller side of the stream -----------------------------------------------

uint8_t sdRd8(uint32_t off) { return rd8(g_stream.base + off); }
void sdWr8(uint32_t off, uint8_t v) { wr8(g_stream.base + off, v); }

// Every SDnCTL/SDnSTS access is 8 bits wide: QEMU takes a 32-bit SDnCTL write
// as a write of the status bits too (a pending BCIS written back stays set),
// and clears status bits only through the byte at +3.
bool waitStreamCtl(uint8_t mask, uint8_t want) {
    return waitFor([] { return static_cast<uint32_t>(sdRd8(SD_CTL)); }, mask, want, 300);
}

// Stops the DMA and the stream's interrupt.
void stopStream() {
    sdWr8(SD_CTL, static_cast<uint8_t>(sdRd8(SD_CTL) & ~(SD_CTL_RUN | SD_CTL_ENABLES)));
    waitStreamCtl(SD_CTL_RUN, 0);
    sdWr8(SD_STS, SD_STS_CLEAR);
    wr32(INTCTL, rd32(INTCTL) & ~(1u << g_stream.index));
}

// Linux's snd_hdac_stream_reset: RUN off first (QEMU tells its codec the
// stream stopped under the tag still in SDnCTL, which SRST zeroes), then SRST
// pulsed.
bool resetStream() {
    stopStream();
    sdWr8(SD_CTL, static_cast<uint8_t>(sdRd8(SD_CTL) | SD_CTL_SRST));
    waitStreamCtl(SD_CTL_SRST, SD_CTL_SRST);   // some controllers never show it
    sdWr8(SD_CTL, static_cast<uint8_t>(sdRd8(SD_CTL) & ~SD_CTL_SRST));
    return waitStreamCtl(SD_CTL_SRST, 0);
}

// Takes `pages` of DMA memory the controller can reach.
uint64_t allocDma(uint64_t pages, void** virt) {
    return g_api->dmaAlloc(pages, g_stream.dma64 ? 0 : (1ULL << 32), virt);
}

// ---- IdrvAudioOps ---------------------------------------------------------------

int audioOpen(void* context, const IdrvAudioConfig* config, void** ring) {
    Stream& s = *static_cast<Stream*>(context);
    if (config->rate != 48000 || config->channels != 2 || config->format != IDRV_AUDIO_FORMAT_S16LE) {
        return IDRV_EINVAL;
    }
    if (!config->periodBytes || config->periodBytes % 128 || config->periods < 2 || config->periods > 32) {
        return IDRV_EINVAL;
    }
    const uint64_t ringBytes = static_cast<uint64_t>(config->periodBytes) * config->periods;
    if (ringBytes > (16u << 20)) return IDRV_EINVAL;

    // The hardware must be off the old memory before any of it changes.
    s.opened = false;
    if (!resetStream()) {
        Line().s("[hda] stream ").dec(s.index).s(": reset failed").end();
        return IDRV_EIO;
    }

    if (!s.bdl) {
        void* virt = nullptr;
        s.bdlPhys = allocDma(1, &virt);   // 4 KiB: 256 entries, page (so 128-byte) aligned
        if (!s.bdlPhys) return IDRV_ENOMEM;
        s.bdl = static_cast<volatile BdlEntry*>(virt);
    }
    const uint64_t pages = (ringBytes + 4095) / 4096;
    if (s.ringPages < pages) {
        if (s.ringPhys) g_api->dmaFree(s.ringPhys, s.ringPages);
        s.ringPhys = 0;
        s.ring = nullptr;
        s.ringPages = 0;
        void* virt = nullptr;
        const uint64_t phys = allocDma(pages, &virt);
        if (!phys) return IDRV_ENOMEM;
        s.ringPhys = phys;
        s.ring = static_cast<uint8_t*>(virt);
        s.ringPages = pages;
    }
    g_api->memset(s.ring, 0, s.ringPages * 4096);

    s.periodBytes = config->periodBytes;
    s.periods = config->periods;
    s.ringBytes = static_cast<uint32_t>(ringBytes);

    // One BDL entry per period, each raising an interrupt when it is done.
    for (uint32_t i = 0; i < s.periods; ++i) {
        s.bdl[i].address = s.ringPhys + static_cast<uint64_t>(i) * s.periodBytes;
        s.bdl[i].length = s.periodBytes;
        s.bdl[i].flags = 1;
    }
    idrv_barrier();

    sdWr8(SD_CTL_STREAM, static_cast<uint8_t>(kStreamTag << 4));
    // QEMU wraps the position at the sum of the BDL lengths and stalls when
    // CBL is smaller: they are equal here.
    wr32(s.base + SD_CBL, s.ringBytes);
    wr16(s.base + SD_FMT, FORMAT_48K_16_2CH);
    wr16(s.base + SD_LVI, static_cast<uint16_t>(s.periods - 1));
    wr32(s.base + SD_BDPL, static_cast<uint32_t>(s.bdlPhys));   // the low 7 bits must be 0
    wr32(s.base + SD_BDPU, static_cast<uint32_t>(s.bdlPhys >> 32));
    const uint64_t positionsPhys = g_hda.ringPhys + kPositionBufferOffset;
    wr32(DPUBASE, static_cast<uint32_t>(positionsPhys >> 32));
    wr32(DPLBASE, static_cast<uint32_t>(positionsPhys) | 1);
    // The controller sizes the FIFO once the format is set (Linux waits for
    // it; nothing depends on it here).
    for (uint32_t t = 0; t < 300 && !rd16(s.base + SD_FIFOS); t += 10) g_api->delayUs(10);

    activatePaths();

    s.opened = true;
    *ring = s.ring;
    Line().s("[hda] stream ").dec(s.index).s(" open: ").dec(s.periods).s(" periods of ").dec(s.periodBytes)
        .s(" bytes, tag ").dec(kStreamTag).s(", fifo ").dec(rd16(s.base + SD_FIFOS)).end();
    return IDRV_OK;
}

int audioStart(void* context) {
    Stream& s = *static_cast<Stream*>(context);
    if (!s.opened) return IDRV_EINVAL;
    // The position buffer keeps its last value until the first transfer.
    s.positions[s.index * 2] = 0;
    s.positions[s.index * 2 + 1] = 0;
    s.periodsDone = 0;
    s.periodPending = false;
    idrv_barrier();
    // The stream's interrupt, on top of the codec one (CIE) when the jacks
    // use it.
    wr32(INTCTL, rd32(INTCTL) | INTCTL_GIE | (1u << s.index));
    sdWr8(SD_CTL, static_cast<uint8_t>(sdRd8(SD_CTL) | SD_CTL_RUN | SD_CTL_ENABLES));
    if (!waitStreamCtl(SD_CTL_RUN, SD_CTL_RUN)) {
        Line().s("[hda] stream ").dec(s.index).s(": RUN does not stick").end();
        stopStream();
        return IDRV_EIO;
    }
    return IDRV_OK;
}

void audioStop(void* context) {
    (void)context;
    stopStream();
}

void audioClose(void* context) {
    Stream& s = *static_cast<Stream*>(context);
    stopStream();
    s.opened = false;   // the DMA memory stays for the next open
}

uint32_t audioPosition(void* context) {
    Stream& s = *static_cast<Stream*>(context);
    if (!s.ringBytes) return 0;
    // The position buffer only. CBL itself is the wrap (Linux's
    // azx_get_position maps pos >= bufsize to 0 on every chip); falling back
    // to LPIB would mix two sources, and on Skylake LPIB (the link position)
    // trails the DMA position by the FIFO, which looked like a ring's jump.
    const uint32_t position = s.positions[s.index * 2];
    return position >= s.ringBytes ? 0 : position;
}

uint64_t audioPeriodsDone(void* context) {
    return static_cast<Stream*>(context)->periodsDone;
}

int audioVolumeRange(void* context, IdrvAudioVolumeRange* range, uint32_t* step, uint32_t* muted) {
    Stream& s = *static_cast<Stream*>(context);
    const uint32_t caps = dacAmpCaps();
    range->steps = caps ? ((caps >> 8) & 0x7F) + 1 : 0;
    range->stepCentiDb = static_cast<int32_t>((((caps >> 16) & 0x7F) + 1) * 25);
    range->zeroDbStep = caps & 0x7F;
    range->hasMute = (caps >> 31) & 1;
    *step = s.volumeStep;
    *muted = s.volumeMuted ? 1 : 0;
    return IDRV_OK;
}

// Kept for the next open; sent at once when the paths are set up (the codec
// keeps the amp's setting across stream stops).
int audioSetVolume(void* context, uint32_t step, uint32_t mute) {
    Stream& s = *static_cast<Stream*>(context);
    const uint32_t caps = dacAmpCaps();
    if (!caps) return IDRV_EINVAL;
    if (step > ((caps >> 8) & 0x7F)) return IDRV_EINVAL;
    s.volumeStep = step;
    s.volumeMuted = mute != 0;
    if (s.pathsActive) applyVolume();
    return IDRV_OK;
}

uint32_t audioJacks(void* context) {
    const Stream& s = *static_cast<Stream*>(context);
    uint32_t bits = 0;
    for (uint32_t j = 0; j < s.jackCount; ++j) {
        if (!s.jacks[j].present) continue;
        bits |= s.jacks[j].device == 2 ? IDRV_AUDIO_JACK_HEADPHONE : IDRV_AUDIO_JACK_LINE_OUT;
    }
    return bits;
}

// "Speakers (Realtek ALC221)": the first output's kind and the codec. Realtek
// names its codecs ALC + the device id in hex.
void audioDescribe(void* context, char* text, uint32_t size) {
    const Stream& s = *static_cast<Stream*>(context);
    Line l;
    l.n = 0;
    const char* kind = "Speakers";
    if (s.group && s.routeCount) {
        if (const Widget* pin = widgetOf(*s.group, s.routes[0].pin)) {
            const uint32_t device = (pin->cfg >> 20) & 0xF;
            kind = device == 2 ? "Headphones" : device == 0 ? "Line out" : "Speakers";
        }
    }
    l.s(kind).s(" (");
    const uint32_t vendor = s.group ? s.group->vendor : 0;
    if ((vendor >> 16) == 0x10ec) {
        uint32_t id = vendor & 0xFFFF;
        uint32_t digits = 1;
        while ((id >> (4 * digits)) && digits < 4) ++digits;
        l.s("Realtek ALC").hex(id, static_cast<int>(digits));
    } else if ((vendor >> 16) == 0x1af4) {
        l.s("QEMU HDA");
    } else {
        l.s("HD Audio ").hex(vendor >> 16, 4).s(":").hex(vendor & 0xFFFF, 4);
    }
    l.s(")");
    uint32_t i = 0;
    for (; i + 1 < size && i < static_cast<uint32_t>(l.n); ++i) text[i] = l.text[i];
    if (size) text[i] = 0;
}

int audioPreferredFormat(void* context, IdrvAudioConfig* config) {
    (void)context;
    config->rate = 48000;
    config->channels = 2;
    config->format = IDRV_AUDIO_FORMAT_S16LE;
    return IDRV_OK;
}

const IdrvAudioOps kAudioOps = {
    "hda",
    sizeof(IdrvAudioOps),
    0,
    audioOpen,
    audioStart,
    audioStop,
    audioClose,
    audioPosition,
    audioPeriodsDone,
    audioVolumeRange,
    audioSetVolume,
    audioJacks,
    audioDescribe,
    audioPreferredFormat,
};

// ---- The interrupt --------------------------------------------------------------

// Acknowledges the stream's status (write 1 to clear, at the byte at +3) and
// counts a finished period, and takes what the codec sent unasked from the
// RIRB (bit 30: with CIE on, every response raises it; those to commands were
// already read by command(), which runs under the same big kernel lock); says
// whether the controller raised the interrupt.
int irqClaim(void* context) {
    Stream& s = *static_cast<Stream*>(context);
    const uint32_t status = rd32(INTSTS);
    if (status == 0 || status == 0xFFFFFFFFu) return 0;
    int ours = 0;
    if (status & (1u << s.index)) {
        const uint8_t sts = sdRd8(SD_STS);
        sdWr8(SD_STS, SD_STS_CLEAR);
        if (sts & SD_STS_BCIS) {
            ++s.periodsDone;
            s.periodPending = true;
        }
        ours = 1;
    }
    if (s.codecInterrupt && (status & INTCTL_CIE)) {
        drainRirb();
        ours = 1;
    }
    return ours;
}

// A jack changed: read them all and mute or unmute the outputs (a few verbs,
// rare). Then the period's wake.
uint32_t irqHandle(void* context) {
    Stream& s = *static_cast<Stream*>(context);
    if (s.unsolicited) {
        s.unsolicited = 0;
        readJacks(true);
        applyAutomute(true);
    }
    uint32_t requests = IDRV_IRQ_DONE;
    if (s.jackChanged) {
        s.jackChanged = false;
        requests |= IDRV_IRQ_AUDIO_JACK;
    }
    if (s.periodPending) {
        s.periodPending = false;
        requests |= IDRV_IRQ_AUDIO_PERIOD;
    }
    return requests;
}

const IdrvIrqOps kIrqOps = {irqClaim, irqHandle};

// After the walk: the output path, the stream, the interrupt, the kernel.
void setUpOutput(const IdrvKernelApi* api, const IdrvPciDevice* device, uint16_t gcap) {
    Stream& s = g_stream;
    s.index = (gcap >> 8) & 0xF;   // output descriptors follow the input ones
    s.base = SD_BASE + 0x20 * s.index;
    s.dma64 = gcap & 1;
    s.positions = reinterpret_cast<volatile uint32_t*>(
        reinterpret_cast<volatile uint8_t*>(g_hda.corb) + kPositionBufferOffset);

    if (!findOutputs()) {
        Line().s("[hda] no output path").end();
        return;
    }
    if (((gcap >> 12) & 0xF) == 0) {
        Line().s("[hda] no output stream").end();
        return;
    }
    s.volumeStep = dacAmpCaps() & 0x7F;   // 0 dB until someone sets it
    s.volumeMuted = false;
    if ((s.group->vendor >> 16) == 0x10ec) s.ampGpio = realtekAmpGpio(*s.group);
    setUpJacks();
    const uint32_t irq = api->irqRegister(device, IDRV_IRQ_ALLOW_MSI | IDRV_IRQ_ALLOW_LEGACY, &kIrqOps, &s);
    Line().s("[hda] interrupt: ").s(irq == IDRV_IRQ_MSI ? "msi" : irq == IDRV_IRQ_LEGACY ? "legacy" : "none").end();
    // Jacks report through unsolicited responses, which reach us through the
    // codec interrupt (CIE). Without jacks it stays off: then every command's
    // response would interrupt for nothing.
    if (irq != IDRV_IRQ_NONE && s.jackCount && !g_hda.immediate) {
        drainRirb();
        s.codecInterrupt = true;
        wr32(INTCTL, rd32(INTCTL) | INTCTL_GIE | INTCTL_CIE);
    }
    if (!IDRV_API_HAS(api, audioRegister)) {
        Line().s("[hda] the kernel has no audio interface").end();
        return;
    }
    const int rc = api->audioRegister(&kAudioOps, &s);
    if (rc != IDRV_OK) {
        Line().s("[hda] audio registration failed (").s(rc == IDRV_ENOMEM ? "no slot" : "invalid").s(")").end();
    }
}

int probe(const IdrvKernelApi* api, const IdrvPciDevice* device) {
    if (g_hda.mmio) {
        return IDRV_EEXIST;   // one controller for now
    }
    g_api = api;
    g_hda.pci = *device;

    // Memory decoding and bus mastering (the rings are DMA).
    const uint32_t cmd = api->pciRead(device, IDRV_PCI_COMMAND, 2);
    api->pciWrite(device, IDRV_PCI_COMMAND, 2, cmd | IDRV_PCI_COMMAND_MEMORY | IDRV_PCI_COMMAND_BUS_MASTER);
    g_hda.mmio = api->pciMapBar(device, 0, 0x4000);
    if (!g_hda.mmio) {
        Line().s("[hda] ").hex(device->vendorId, 4).s(":").hex(device->deviceId, 4).s(": BAR0 is not memory").end();
        return IDRV_ENODEV;
    }

    if (device->vendorId == 0x8086) {
        // Traffic class 0 (Linux: "clears playback static on some codecs"),
        // and snooping on, so the controller sees what the CPU wrote to the
        // rings and buffers through its caches.
        const uint32_t tcsel = api->pciRead(device, PCI_TCSEL, 1);
        api->pciWrite(device, PCI_TCSEL, 1, tcsel & ~7u);
        if (device->deviceId != 0x2668 && device->deviceId != 0x293e) {   // not QEMU's ICH6/ICH9
            const uint32_t devc = api->pciRead(device, PCI_DEVC, 2);
            api->pciWrite(device, PCI_DEVC, 2, devc & ~static_cast<uint32_t>(DEVC_NOSNOOP));
        }
    }

    const uint16_t gcap = rd16(GCAP);
    Line().s("[hda] controller ").hex(device->vendorId, 4).s(":").hex(device->deviceId, 4)
        .s(" at ").hex(device->bus, 2).s(":").hex(device->device, 2).s(".").dec(device->function)
        .s(" HDA ").dec(rd8(VMAJ)).s(".").dec(rd8(VMIN))
        .s(", streams out ").dec((gcap >> 12) & 0xF).s(" in ").dec((gcap >> 8) & 0xF)
        .s(" bidirectional ").dec((gcap >> 3) & 0x1F).s(gcap & 1 ? ", 64-bit DMA" : ", 32-bit DMA").end();

    if (!resetController()) {
        return IDRV_EIO;
    }
    const uint16_t present = rd16(STATESTS);
    wr16(STATESTS, present);   // write 1 to clear
    if (!startRings(gcap & 1)) {
        Line().s("[hda] no memory for the command rings").end();
        return IDRV_ENOMEM;
    }
    Line().s("[hda] codecs present: mask 0x").hex(present & 0x7FFF, 4)
        .s(", command rings ").dec(g_hda.corbEntries).s("/").dec(g_hda.rirbEntries).end();

    // The rings answer, or the immediate command interface takes over.
    for (uint32_t codec = 0; codec < 15; ++codec) {
        if (!(present & (1u << codec))) continue;
        if (param(codec, 0, PARAM_VENDOR_ID) == kNoResponse && !g_hda.immediate) {
            Line().s("[hda] the command rings do not answer: using immediate commands").end();
            wr8(CORBCTL, 0);
            wr8(RIRBCTL, 0);
            g_hda.immediate = true;
        }
        break;
    }

    const uint64_t start = api->uptimeNs();
    for (uint32_t codec = 0; codec < 15; ++codec) {
        if (present & (1u << codec)) walkCodec(codec);
    }
    Line().s("[hda] walk done in ").dec((api->uptimeNs() - start) / 1000000).s(" ms, ")
        .dec(g_hda.timeouts).s(" verbs unanswered").end();

    setUpOutput(api, device, gcap);
    return IDRV_OK;
}

const IdrvPciMatch kMatches[] = {
    // Every HD Audio controller: class 04 (multimedia), subclass 03 (HDA).
    {IDRV_PCI_ANY, IDRV_PCI_ANY, 0xFFFF00, 0x040300},
};

}  // namespace

extern "C" IDRV_EXPORT const IdrvModule idrv_module = {
    IDRV_MODULE_MAGIC,
    IDRV_API_VERSION,
    "hda",
    "0.5",
    "Intel High Definition Audio controller",
    "InstantOS",
    kMatches,
    sizeof(kMatches) / sizeof(kMatches[0]),
    0,
    nullptr,
    probe,
    nullptr,
    IDRV_RUNTIME_API,
};
