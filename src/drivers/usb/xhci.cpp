#include <drivers/usb/xhci.hpp>

#include <cpu/acpi/pci.hpp>
#include <cpu/acpi/pci_bus.hpp>
#include <cpu/apic/apic.hpp>
#include <cpu/apic/lapic.hpp>
#include <cpu/apic/irqs.hpp>
#include <cpu/idt/isr.hpp>
#include <cpu/cereal/cereal.hpp>
#include <cpu/idt/interrupt.hpp>
#include <cpu/process/scheduler.hpp>
#include <common/string.hpp>
#include <drivers/usb/usb.hpp>
#include <drivers/hid/hid_report.hpp>
#include <drivers/audio/audio.hpp>
#include <graphics/console.hpp>
#include <interrupts/keyboard.hpp>
#include <memory/heap.hpp>
#include <memory/pmm.hpp>
#include <idrv/idrv.h>
#include <memory/vmm.hpp>
#include <time/tsc_timer.hpp>
#include <cpu/tlb.hpp>

namespace {
constexpr uint16_t PCI_VENDOR_ID = 0x00;
constexpr uint16_t PCI_DEVICE_ID = 0x02;
constexpr uint16_t PCI_COMMAND = 0x04;
constexpr uint16_t PCI_PROG_IF = 0x09;
constexpr uint16_t PCI_SUBCLASS = 0x0A;
constexpr uint16_t PCI_CLASS = 0x0B;
constexpr uint16_t PCI_HEADER_TYPE = 0x0E;
constexpr uint16_t PCI_BAR0 = 0x10;
constexpr uint16_t PCI_BAR1 = 0x14;

constexpr uint8_t PCI_CLASS_SERIAL_BUS = 0x0C;
constexpr uint8_t PCI_SUBCLASS_USB = 0x03;
constexpr uint8_t PCI_PROGIF_XHCI = 0x30;

constexpr uint16_t PCI_COMMAND_IO = 1 << 0;
constexpr uint16_t PCI_COMMAND_MEMORY = 1 << 1;
constexpr uint16_t PCI_COMMAND_BUS_MASTER = 1 << 2;

constexpr uint32_t PCI_BAR_IO = 1 << 0;
constexpr uint32_t PCI_BAR_MEM_TYPE_MASK = 0x6;
constexpr uint32_t PCI_BAR_MEM_TYPE_64 = 0x4;
constexpr uint64_t PCI_BAR_MEM_ADDR_MASK = 0xFFFFFFFFFFFFFFF0ULL;

constexpr uint32_t XHCI_CAP_CAPLENGTH = 0x00;
constexpr uint32_t XHCI_CAP_HCIVERSION = 0x02;
constexpr uint32_t XHCI_CAP_HCSPARAMS1 = 0x04;
constexpr uint32_t XHCI_CAP_HCSPARAMS2 = 0x08;
constexpr uint32_t XHCI_CAP_HCSPARAMS3 = 0x0C;
constexpr uint32_t XHCI_CAP_HCCPARAMS1 = 0x10;
constexpr uint32_t XHCI_CAP_DBOFF = 0x14;
constexpr uint32_t XHCI_CAP_RTSOFF = 0x18;
constexpr uint32_t XHCI_HCCPARAMS1_XECP_SHIFT = 16;
constexpr uint32_t XHCI_HCCPARAMS1_XECP_MASK = 0xFFFFU << XHCI_HCCPARAMS1_XECP_SHIFT;
constexpr uint32_t XHCI_HCCPARAMS1_CSZ = 1 << 2;

constexpr uint32_t XHCI_OP_USBCMD = 0x00;
constexpr uint32_t XHCI_OP_USBSTS = 0x04;
constexpr uint32_t XHCI_OP_PAGESIZE = 0x08;
constexpr uint32_t XHCI_OP_CRCR = 0x18;
constexpr uint32_t XHCI_OP_DCBAAP = 0x30;
constexpr uint32_t XHCI_OP_CONFIG = 0x38;
constexpr uint32_t XHCI_OP_PORT_BASE = 0x400;
constexpr uint32_t XHCI_PORT_STRIDE = 0x10;
constexpr uint32_t XHCI_PORTSC = 0x00;

constexpr uint32_t XHCI_RT_IR0 = 0x20;
constexpr uint32_t XHCI_IR_IMAN = 0x00;
constexpr uint32_t XHCI_IR_IMOD = 0x04;
constexpr uint32_t XHCI_IR_ERSTSZ = 0x08;
constexpr uint32_t XHCI_IR_ERSTBA = 0x10;
constexpr uint32_t XHCI_IR_ERDP = 0x18;
constexpr uint32_t XHCI_IMAN_IP = 1 << 0;
constexpr uint32_t XHCI_IMAN_IE = 1 << 1;

constexpr uint32_t XHCI_CMD_RUN = 1 << 0;
constexpr uint32_t XHCI_CMD_HCRST = 1 << 1;
constexpr uint32_t XHCI_CMD_INTE = 1 << 2;
constexpr uint32_t XHCI_STS_HCH = 1 << 0;
constexpr uint32_t XHCI_STS_EINT = 1 << 3;
constexpr uint32_t XHCI_STS_PCD = 1 << 4;
constexpr uint32_t XHCI_STS_CNR = 1 << 11;

constexpr uint32_t XHCI_PORTSC_CCS = 1 << 0;
constexpr uint32_t XHCI_PORTSC_PED = 1 << 1;
constexpr uint32_t XHCI_PORTSC_PR = 1 << 4;
constexpr uint32_t XHCI_PORTSC_PP = 1 << 9;
constexpr uint32_t XHCI_PORTSC_SPEED_SHIFT = 10;
constexpr uint32_t XHCI_PORTSC_SPEED_MASK = 0xF << XHCI_PORTSC_SPEED_SHIFT;
constexpr uint32_t XHCI_PORTSC_PIC_MASK = 0x3 << 14;
constexpr uint32_t XHCI_PORTSC_LWS = 1 << 16;
constexpr uint32_t XHCI_PORTSC_CSC = 1 << 17;
constexpr uint32_t XHCI_PORTSC_PEC = 1 << 18;
constexpr uint32_t XHCI_PORTSC_WRC = 1 << 19;
constexpr uint32_t XHCI_PORTSC_OCC = 1 << 20;
constexpr uint32_t XHCI_PORTSC_PRC = 1 << 21;
constexpr uint32_t XHCI_PORTSC_PLC = 1 << 22;
constexpr uint32_t XHCI_PORTSC_CEC = 1 << 23;
constexpr uint32_t XHCI_PORTSC_WCE = 1 << 25;
constexpr uint32_t XHCI_PORTSC_WDE = 1 << 26;
constexpr uint32_t XHCI_PORTSC_WOE = 1 << 27;
constexpr uint32_t XHCI_PORTSC_WPR = 1U << 31;
constexpr uint32_t XHCI_PORTSC_CHANGE_MASK =
    XHCI_PORTSC_CSC | XHCI_PORTSC_PEC | XHCI_PORTSC_WRC | XHCI_PORTSC_OCC |
    XHCI_PORTSC_PRC | XHCI_PORTSC_PLC | XHCI_PORTSC_CEC;
constexpr uint32_t XHCI_PORTSC_PRESERVE_MASK =
    XHCI_PORTSC_PP | XHCI_PORTSC_PIC_MASK | XHCI_PORTSC_LWS |
    XHCI_PORTSC_WCE | XHCI_PORTSC_WDE | XHCI_PORTSC_WOE;

constexpr uint32_t XHCI_HCCPARAMS1_PPC = 1 << 3;

constexpr uint32_t XHCI_CRCR_RCS = 1 << 0;
constexpr uint32_t XHCI_ERDP_EHB = 1 << 3;

constexpr uint32_t XHCI_TRB_TYPE_LINK = 6;
constexpr uint32_t XHCI_TRB_TYPE_SETUP_STAGE = 2;
constexpr uint32_t XHCI_TRB_TYPE_DATA_STAGE = 3;
constexpr uint32_t XHCI_TRB_TYPE_STATUS_STAGE = 4;
constexpr uint32_t XHCI_TRB_TYPE_NORMAL = 1;
constexpr uint32_t XHCI_TRB_TYPE_ENABLE_SLOT_COMMAND = 9;
constexpr uint32_t XHCI_TRB_TYPE_ADDRESS_DEVICE_COMMAND = 11;
constexpr uint32_t XHCI_TRB_TYPE_CONFIGURE_ENDPOINT_COMMAND = 12;
constexpr uint32_t XHCI_TRB_TYPE_EVALUATE_CONTEXT_COMMAND = 13;
constexpr uint32_t XHCI_TRB_TYPE_RESET_ENDPOINT_COMMAND = 14;
constexpr uint32_t XHCI_TRB_TYPE_STOP_ENDPOINT_COMMAND = 15;
constexpr uint32_t XHCI_TRB_TYPE_SET_TR_DEQUEUE_COMMAND = 16;
constexpr uint32_t XHCI_TRB_CYCLE = 1 << 0;
constexpr uint32_t XHCI_TRB_ISP = 1 << 2;
constexpr uint32_t XHCI_TRB_IOC = 1 << 5;
constexpr uint32_t XHCI_TRB_IDT = 1 << 6;
constexpr uint32_t XHCI_LINK_TOGGLE_CYCLE = 1 << 1;
constexpr uint32_t XHCI_TRB_TYPE_SHIFT = 10;
constexpr uint32_t XHCI_TRB_TYPE_MASK = 0x3F << XHCI_TRB_TYPE_SHIFT;
constexpr uint32_t XHCI_TRB_COMPLETION_CODE_SHIFT = 24;
constexpr uint32_t XHCI_TRB_SLOT_ID_SHIFT = 24;
constexpr uint32_t XHCI_TRB_ENDPOINT_ID_SHIFT = 16;
constexpr uint32_t XHCI_TRB_SETUP_TRT_SHIFT = 16;
constexpr uint32_t XHCI_TRB_SETUP_TRT_NO_DATA = 0;
constexpr uint32_t XHCI_TRB_SETUP_TRT_OUT = 2;
constexpr uint32_t XHCI_TRB_SETUP_TRT_IN = 3;
constexpr uint32_t XHCI_TRB_DATA_DIR_IN = 1 << 16;
constexpr uint32_t XHCI_TRB_STATUS_DIR_IN = 1 << 16;

constexpr uint32_t XHCI_TRB_TYPE_TRANSFER_EVENT = 32;
constexpr uint32_t XHCI_TRB_TYPE_COMMAND_COMPLETION_EVENT = 33;
constexpr uint32_t XHCI_TRB_TYPE_PORT_STATUS_CHANGE_EVENT = 34;

constexpr uint32_t XHCI_COMPLETION_SUCCESS = 1;

constexpr uint32_t XHCI_EXT_CAP_ID_MASK = 0xFF;
constexpr uint32_t XHCI_EXT_CAP_NEXT_SHIFT = 8;
constexpr uint32_t XHCI_EXT_CAP_NEXT_MASK = 0xFF << XHCI_EXT_CAP_NEXT_SHIFT;
constexpr uint32_t XHCI_EXT_CAP_LEGACY_SUPPORT = 1;
constexpr uint32_t XHCI_EXT_CAP_SUPPORTED_PROTOCOL = 2;
constexpr uint32_t XHCI_USBLEGSUP_BIOS_OWNED = 1 << 16;
constexpr uint32_t XHCI_USBLEGSUP_OS_OWNED = 1 << 24;

constexpr uint32_t XHCI_COMMAND_RING_TRBS = 256;
constexpr uint32_t XHCI_EVENT_RING_TRBS = 256;
constexpr uint32_t XHCI_TRANSFER_RING_TRBS = 256;
constexpr uint32_t XHCI_MAX_TRACKED_CONTROLLERS = 4;
constexpr uint32_t XHCI_MAX_SLOTS = 256;
constexpr uint32_t XHCI_COMMAND_TIMEOUT = 2000000;
// Control transfers are waited for by polling with interrupts off (in the
// tick's poll for the keyboard lights, holding the big kernel lock), so the
// wait is bounded in time, not in loop rounds: 4,000,000 rounds of register
// reads were several seconds on the PC. 5 s is Linux's USB_CTRL_SET_TIMEOUT,
// for enumeration; the lights use kLedTransferTimeoutMs.
constexpr uint64_t XHCI_TRANSFER_TIMEOUT_MS = 5000;
// USB 2.0 9.2.6.4: a request's data stage within 500 ms, its status within 50.
// A keyboard answers a SET_REPORT in a few ms; one that does not is not
// waited for long, since the whole system waits with it.
constexpr uint64_t kLedTransferTimeoutMs = 100;
constexpr uint32_t XHCI_PORT_RESET_TIMEOUT = 2000000;
constexpr uint32_t XHCI_PORT_SETTLE_DELAY = 200000;
constexpr uint32_t XHCI_PORT_POST_RESET_DELAY = 100000;
constexpr uint32_t XHCI_POST_ADDRESS_DELAY = 100000;
constexpr uint8_t XHCI_ENUMERATION_RETRIES = 3;
constexpr uint8_t USB_HID_MAX_KEYBOARD_REPORT = 64;
constexpr uint16_t XHCI_MAX_CONTROL_TRANSFER_BYTES = 4096;
constexpr uint16_t XHCI_MAX_CONFIG_DESCRIPTOR_BYTES = 1024;
constexpr uint16_t XHCI_MAX_HID_REPORT_DESCRIPTOR_BYTES = 1024;
constexpr uint8_t XHCI_MAX_HUB_PORTS = 15;
constexpr uint8_t XHCI_MAX_HUB_DEPTH = 5;

constexpr uint8_t USB_REQUEST_GET_STATUS = 0x00;
constexpr uint8_t USB_REQUEST_CLEAR_FEATURE = 0x01;
constexpr uint8_t USB_REQUEST_SET_FEATURE = 0x03;
constexpr uint8_t USB_DESCRIPTOR_HUB = 0x29;
constexpr uint8_t USB_DESCRIPTOR_SUPERSPEED_HUB = 0x2A;
constexpr uint8_t USB_CLASS_HUB = 0x09;

constexpr uint8_t USB_HUB_FEATURE_PORT_RESET = 4;
constexpr uint8_t USB_HUB_FEATURE_PORT_POWER = 8;
constexpr uint8_t USB_HUB_FEATURE_C_PORT_CONNECTION = 16;
constexpr uint8_t USB_HUB_FEATURE_C_PORT_ENABLE = 17;
constexpr uint8_t USB_HUB_FEATURE_C_PORT_OVER_CURRENT = 19;
constexpr uint8_t USB_HUB_FEATURE_C_PORT_RESET = 20;

constexpr uint32_t USB_HUB_PORT_CONNECTION = 1 << 0;
constexpr uint32_t USB_HUB_PORT_ENABLE = 1 << 1;
constexpr uint32_t USB_HUB_PORT_RESET = 1 << 4;
constexpr uint32_t USB_HUB_PORT_POWER = 1 << 8;
constexpr uint32_t USB_HUB_PORT_LOW_SPEED = 1 << 9;
constexpr uint32_t USB_HUB_PORT_HIGH_SPEED = 1 << 10;
constexpr uint32_t USB_HUB_PORT_CONNECTION_CHANGE = 1 << 16;
constexpr uint32_t USB_HUB_PORT_ENABLE_CHANGE = 1 << 17;
constexpr uint32_t USB_HUB_PORT_OVER_CURRENT_CHANGE = 1 << 19;
constexpr uint32_t USB_HUB_PORT_RESET_CHANGE = 1 << 20;

constexpr uint8_t XHCI_ENDPOINT_TYPE_CONTROL = 4;
constexpr uint8_t XHCI_ENDPOINT_TYPE_INTERRUPT_IN = 7;

struct XHCICapabilityRegisters {
    uint8_t capLength;
    uint8_t reserved;
    uint16_t hciVersion;
    uint32_t hcsParams1;
    uint32_t hcsParams2;
    uint32_t hcsParams3;
    uint32_t hccParams1;
    uint32_t dbOff;
    uint32_t rtsOff;
} __attribute__((packed));

struct XHCIOperationalRegisters {
    uint32_t usbCommand;
    uint32_t usbStatus;
    uint32_t pageSize;
    uint8_t reserved0[0x18 - 0x0C];
    uint64_t commandRingControl;
    uint8_t reserved1[0x30 - 0x20];
    uint64_t dcbaaPointer;
    uint32_t config;
} __attribute__((packed));

struct XHCIRuntimeInterrupterRegisters {
    uint32_t iman;
    uint32_t imod;
    uint32_t erstSize;
    uint32_t reserved;
    uint64_t erstBase;
    uint64_t eventRingDequeuePointer;
} __attribute__((packed));

struct XHCIPortRegisters {
    uint32_t portStatusControl;
    uint32_t portPowerManagementStatusControl;
    uint32_t portLinkInfo;
    uint32_t portHardwareLpmControl;
} __attribute__((packed));

struct XHCIExtendedCapability {
    uint32_t header;
} __attribute__((packed));

struct XHCITransferRequestBlock {
    uint64_t parameter;
    uint32_t status;
    uint32_t control;
} __attribute__((packed, aligned(16)));

struct HIDKeyboardReportLayout {
    bool valid;
    bool bootProtocol;
    bool keyBitmap;
    uint8_t reportId;
    uint16_t keyUsageMinimum;
    uint16_t modifierBitOffset;
    uint16_t keyArrayBitOffset;
    uint8_t keyArrayCount;
    uint8_t keyArrayReportSize;
};

struct HIDKeyboardCandidate {
    uint8_t interfaceNumber;
    uint8_t endpointAddress;
    uint16_t endpointMaxPacket;
    uint8_t endpointInterval;
    uint16_t reportDescriptorLength;
};

enum class HIDKeyboardParseStatus : uint8_t {
    Keyboard,
    NotKeyboard,
    KeyboardWithoutKeys,
};

struct XHCIEventRingSegmentTableEntry {
    uint64_t ringSegmentBase;
    uint32_t ringSegmentSize;
    uint32_t reserved;
} __attribute__((packed, aligned(16)));

struct XHCISlotState {
    bool allocated;
    bool transferPending;
    bool transferCompleted;
    bool configured;
    bool usable;
    bool keyboardReady;
    bool keyboardPending;
    bool mouseReady;
    bool mousePending;
    uint8_t slotId;
    uint8_t portId;
    uint8_t rootPortId;
    uint8_t speedId;
    uint8_t routeDepth;
    uint8_t hubPortCount;
    uint8_t ttHubSlotId;
    uint8_t ttPortId;
    uint8_t ttThinkTime;
    uint16_t ep0MaxPacket;
    uint32_t routeString;
    uint8_t keyboardDci;
    uint8_t keyboardInterface;
    uint8_t keyboardMaxPacket;
    HIDKeyboardReportLayout keyboardLayout;
    uint8_t mouseDci;
    uint8_t mouseInterface;
    uint8_t mouseMaxPacket;
    bool mouseReportProtocol;      // reports read per mouseLayout (else the boot layout)
    bool mouseWheelLogged;         // the first wheel report logged
    bool mouseOtherIdLogged;       // the first report of another ID logged
    uint32_t lastMouseTransferLength;
    hid::MouseLayout mouseLayout;
    bool consumerReady;           // a Consumer Control endpoint of its own (g_usbConsumer)
    uint8_t consumerDci;
    uint64_t inputContextPhys;
    uint64_t outputContextPhys;
    uint64_t ep0RingPhys;
    uint64_t keyboardRingPhys;
    uint64_t keyboardReportPhys;
    uint64_t mouseRingPhys;
    uint64_t mouseReportPhys;
    uint64_t pendingTransferPhys;
    uint64_t pendingDataPhys;          // a control transfer's data TRB (ISP: a short IN answer)
    uint32_t lastDataResidual;
    uint64_t pendingKeyboardTransferPhys;
    uint64_t pendingMouseTransferPhys;
    uint32_t inputContextPages;
    uint32_t outputContextPages;
    uint32_t ep0RingPages;
    uint32_t keyboardRingPages;
    uint32_t keyboardReportPages;
    uint32_t mouseRingPages;
    uint32_t mouseReportPages;
    uint32_t ep0Enqueue;
    uint32_t keyboardEnqueue;
    uint32_t mouseEnqueue;
    uint32_t lastTransferCompletionCode;
    uint32_t lastKeyboardCompletionCode;
    uint32_t lastMouseCompletionCode;
    bool ep0Cycle;
    bool keyboardCycle;
    bool mouseCycle;
    uint8_t* inputContext;
    uint8_t* outputContext;
    uint8_t* keyboardReport;
    uint8_t* mouseReport;
    XHCITransferRequestBlock* ep0Ring;
    XHCITransferRequestBlock* keyboardRing;
    XHCITransferRequestBlock* mouseRing;
    uint8_t lastKeyboardReport[USB_HID_MAX_KEYBOARD_REPORT];
    bool keyboardLedsKnown;
    uint8_t keyboardLeds;          // lights set, as Keyboard::lockLeds()
    uint8_t keyboardLedFailures;
};

struct XHCIControllerState {
    uint8_t bus;
    uint8_t slot;
    uint8_t function;
    uint8_t maxPorts;
    uint8_t contextSize;
    uint32_t hccParams1;
    uint64_t mmioBase;
    uint64_t operationalBase;
    uint64_t runtimeBase;
    uint64_t doorbellBase;
    uint64_t dcbaaPhys;
    uint64_t scratchpadArrayPhys;
    uint64_t commandRingPhys;
    uint64_t eventRingPhys;
    uint64_t erstPhys;
    uint64_t* dcbaa;
    uint64_t* scratchpadArray;
    XHCITransferRequestBlock* commandRing;
    XHCITransferRequestBlock* eventRing;
    XHCIEventRingSegmentTableEntry* erst;
    XHCISlotState slots[XHCI_MAX_SLOTS];
    bool portBusy[256];
    uint32_t commandEnqueue;
    uint32_t eventDequeue;
    uint8_t irqLine;
    uint8_t irqVector;
    bool irqRegistered;
    bool msiEnabled;
    bool commandCycle;
    bool eventCycle;
    bool commandPending;
    bool commandCompleted;
    uint64_t pendingCommandPhys;
    uint32_t lastCommandCompletionCode;
    uint8_t lastCommandSlotId;
    uint16_t scratchpadCount;
};

struct XHCIEnumerationTarget {
    uint8_t portId;
    uint8_t rootPortId;
    uint8_t speedId;
    uint8_t routeDepth;
    uint8_t ttHubSlotId;
    uint8_t ttPortId;
    uint8_t ttThinkTime;
    uint32_t routeString;
};

XHCIControllerState g_controllers[XHCI_MAX_TRACKED_CONTROLLERS] = {};
volatile bool g_inputActivity = false;

void handle_controller_interrupt(XHCIControllerState& state);
void io_wait();

void umod_notify_from_interrupt();

class XHCIInterruptHandler : public Interrupt {
public:
    void initialize() override {
    }

    bool shouldDispatch() override {
        return XHCIController::get().claimPendingInterrupt();
    }

    void Run(InterruptFrame* frame) override {
        XHCIController::get().handleInterrupt();
        // It must not switch processes here: the vector would stay in
        // service, which blocks the timer below it and halts that CPU for
        // good. Whoever the input woke runs at the next tick.
        g_inputActivity = false;
        // On a shared INTx line the dispatcher sends the EOI after all its
        // handlers. A vector registered for us alone (MSI, or a _PRT GSI) has
        // no dispatcher, so the EOI is ours: without it the first interrupt
        // stayed in service and, on the boot CPU, blocked its timer for good
        // (a real PC's xHCI interrupted the boot CPU once and froze it).
        if (frame && ownsVector(static_cast<uint8_t>(frame->interrupt))) {
            LAPIC::get().sendEOI();
        }
        umod_notify_from_interrupt();   // a driver module's transfers finished
    }

    // Marks a vector registered to this handler directly.
    void claimVector(uint8_t vector) {
        ownVectors[vector / 64] |= 1ULL << (vector % 64);
    }

private:
    uint64_t ownVectors[4] = {};

    bool ownsVector(uint8_t vector) const {
        return (ownVectors[vector / 64] & (1ULL << (vector % 64))) != 0;
    }
};

XHCIInterruptHandler& get_xhci_interrupt_handler() {
    static XHCIInterruptHandler handler;
    return handler;
}

void log_dec(uint64_t value);

bool log_console_available() {
    return false;
}

void log_str(const char* text) {
    if (!text) {
        return;
    }

    if (log_console_available()) {
        Console::get().drawText(text);
    } else {
        Cereal::get().write(text);
    }
}

void log_boot_str(const char* text) {
    log_str(text);
}

void log_boot_dec(uint64_t value) {
    log_dec(value);
}

void log_hex(uint64_t value) {
    if (log_console_available()) {
        Console::get().drawText("0x");
        Console::get().drawHex(value);
        return;
    }

    static constexpr char digits[] = "0123456789abcdef";
    Cereal::get().write("0x");
    bool started = false;
    for (int shift = 60; shift >= 0; shift -= 4) {
        uint8_t nibble = static_cast<uint8_t>((value >> shift) & 0xF);
        if (nibble || started || shift == 0) {
            started = true;
            Cereal::get().write(digits[nibble]);
        }
    }
}

void log_dec(uint64_t value) {
    if (log_console_available()) {
        Console::get().drawNumber(static_cast<int64_t>(value));
        return;
    }

    char buf[21];
    int pos = 0;
    if (value == 0) {
        Cereal::get().write('0');
        return;
    }
    while (value && pos < static_cast<int>(sizeof(buf))) {
        buf[pos++] = static_cast<char>('0' + (value % 10));
        value /= 10;
    }
    while (pos > 0) {
        Cereal::get().write(buf[--pos]);
    }
}

void spin_delay(uint32_t iterations) {
    for (uint32_t i = 0; i < iterations; ++i) {
        io_wait();
    }
}

uint8_t mmio_read8(uint64_t base, uint32_t offset) {
    return *reinterpret_cast<volatile uint8_t*>(base + offset);
}

uint16_t mmio_read16(uint64_t base, uint32_t offset) {
    return *reinterpret_cast<volatile uint16_t*>(base + offset);
}

uint32_t mmio_read32(uint64_t base, uint32_t offset) {
    return *reinterpret_cast<volatile uint32_t*>(base + offset);
}

uint64_t mmio_read64(uint64_t base, uint32_t offset) {
    volatile uint32_t* ptr = reinterpret_cast<volatile uint32_t*>(base + offset);
    const uint32_t lo = ptr[0];
    const uint32_t hi = ptr[1];
    return static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
}

void mmio_write32(uint64_t base, uint32_t offset, uint32_t value) {
    *reinterpret_cast<volatile uint32_t*>(base + offset) = value;
}

void mmio_write64(uint64_t base, uint32_t offset, uint64_t value) {
    volatile uint32_t* ptr = reinterpret_cast<volatile uint32_t*>(base + offset);
    ptr[0] = static_cast<uint32_t>(value);
    ptr[1] = static_cast<uint32_t>(value >> 32);
}

uint32_t trb_type(const XHCITransferRequestBlock& trb) {
    return (trb.control & XHCI_TRB_TYPE_MASK) >> XHCI_TRB_TYPE_SHIFT;
}

uint32_t trb_completion_code(const XHCITransferRequestBlock& trb) {
    return trb.status >> XHCI_TRB_COMPLETION_CODE_SHIFT;
}

uint64_t event_trb_pointer(const XHCITransferRequestBlock& trb) {
    return trb.parameter & ~0xFULL;
}

const char* event_type_name(uint32_t type) {
    switch (type) {
        case XHCI_TRB_TYPE_TRANSFER_EVENT:
            return "transfer";
        case XHCI_TRB_TYPE_COMMAND_COMPLETION_EVENT:
            return "command";
        case XHCI_TRB_TYPE_PORT_STATUS_CHANGE_EVENT:
            return "port";
        default:
            return "unknown";
    }
}

const char* completion_code_name(uint32_t code) {
    switch (code) {
        case 1: return "Success";
        case 2: return "Data Buffer Error";
        case 3: return "Babble Detected Error";
        case 4: return "USB Transaction Error";
        case 5: return "TRB Error";
        case 6: return "Stall Error";
        case 7: return "Resource Error";
        case 8: return "Bandwidth Error";
        case 9: return "No Slots Available";
        case 10: return "Invalid Stream Type";
        case 11: return "Slot Not Enabled";
        case 12: return "Endpoint Not Enabled";
        case 13: return "Short Packet";
        case 14: return "Ring Underrun";
        case 15: return "Ring Overrun";
        case 16: return "VF Event Ring Full";
        case 17: return "Parameter Error";
        case 18: return "Bandwidth Overrun";
        case 19: return "Context State Error";
        case 20: return "No Ping Response";
        case 21: return "Event Ring Full";
        case 22: return "Incompatible Device";
        case 23: return "Missed Service";
        case 24: return "Command Ring Stopped";
        case 25: return "Command Aborted";
        case 26: return "Stopped";
        case 27: return "Stopped Length Invalid";
        case 28: return "Stopped Short Packet";
        case 29: return "Max Exit Latency Too Large";
        case 31: return "Isoch Buffer Overrun";
        case 32: return "Event Lost";
        case 33: return "Undefined Error";
        case 34: return "Invalid Stream ID";
        case 35: return "Secondary Bandwidth";
        case 36: return "Split Transaction";
        default: return "Unknown";
    }
}

void log_event(const XHCITransferRequestBlock& trb) {
    const uint32_t type = trb_type(trb);
    return;
    log_str("[usb:xhci] event type=");
    log_dec(type);
    log_str("(");
    log_str(event_type_name(type));
    log_str(") cc=");
    log_dec(trb_completion_code(trb));
    log_str("(");
    log_str(completion_code_name(trb_completion_code(trb)));
    log_str(")");
    log_str(" param=");
    log_hex(trb.parameter);
    log_str(" status=");
    log_hex(trb.status);
    log_str(" control=");
    log_hex(trb.control);
    log_str("\n");
}

void log_command_completion(uint64_t commandPhys, uint32_t code, uint8_t slotId) {
    return;
    log_str("[usb:xhci] command completion trb=");
    log_hex(commandPhys);
    log_str(" cc=");
    log_dec(code);
    log_str("(");
    log_str(completion_code_name(code));
    log_str(") slot=");
    log_dec(slotId);
    log_str("\n");
}

const char* port_speed_name(uint8_t speedId) {
    switch (speedId) {
        case 1:
            return "full";
        case 2:
            return "low";
        case 3:
            return "high";
        case 4:
            return "super";
        case 5:
            return "superplus";
        default:
            return "unknown";
    }
}

uint16_t port_speed_mbps(uint8_t speedId) {
    switch (speedId) {
        case 1:
            return 12;
        case 2:
            return 2;
        case 3:
            return 480;
        case 4:
            return 5000;
        case 5:
            return 10000;
        default:
            return 0;
    }
}

uint64_t page_floor(uint64_t value) {
    return value & ~(PAGE_SIZE - 1);
}

uint64_t page_ceil(uint64_t value) {
    return (value + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
}

void map_mmio_window(uint64_t base, uint64_t bytes) {
    if (!VMM::IsInitialized()) {
        return;
    }

    const uint64_t start = page_floor(base);
    const uint64_t end = page_ceil(base + bytes);
    const uint64_t pages = (end - start) / PAGE_SIZE;
    VMM::MapRange(start, start, pages, Present | ReadWrite | CacheDisab | WriteThru | NoExecute);
}

bool claim_bios_ownership(uint64_t mmioBase, const XHCICapabilityRegisters& caps) {
    const uint32_t xecp = (caps.hccParams1 & XHCI_HCCPARAMS1_XECP_MASK) >> XHCI_HCCPARAMS1_XECP_SHIFT;
    if (xecp == 0) {
        return true;
    }

    uint32_t extOffset = xecp << 2;
    uint32_t visited = 0;
    while (extOffset != 0 && visited++ < 64) {
        const uint32_t header = mmio_read32(mmioBase, extOffset);
        const uint32_t capId = header & XHCI_EXT_CAP_ID_MASK;
        const uint32_t next = (header & XHCI_EXT_CAP_NEXT_MASK) >> XHCI_EXT_CAP_NEXT_SHIFT;
        if (capId == XHCI_EXT_CAP_LEGACY_SUPPORT) {
            uint32_t legsup = mmio_read32(mmioBase, extOffset);
            if ((legsup & XHCI_USBLEGSUP_BIOS_OWNED) == 0) {
                return true;
            }

            mmio_write32(mmioBase, extOffset, legsup | XHCI_USBLEGSUP_OS_OWNED);
            for (uint32_t i = 0; i < 2000000; ++i) {
                io_wait();
                legsup = mmio_read32(mmioBase, extOffset);
                if ((legsup & XHCI_USBLEGSUP_BIOS_OWNED) == 0) {
                    mmio_write32(mmioBase, extOffset + 4, 0);
                    return true;
                }
            }

            return false;
        }
        if (next == 0) {
            break;
        }
        extOffset += next << 2;
    }

    return true;
}

uint64_t max_u64(uint64_t a, uint64_t b) {
    return a > b ? a : b;
}

uint16_t max_scratchpad_buffers(uint32_t hcsParams2) {
    const uint16_t lo = static_cast<uint16_t>((hcsParams2 >> 27) & 0x1F);
    const uint16_t hi = static_cast<uint16_t>((hcsParams2 >> 21) & 0x1F);
    return static_cast<uint16_t>((hi << 5) | lo);
}

void* alloc_dma_pages(uint64_t pages, uint64_t& outPhys) {
    outPhys = PMM::AllocFrames(pages);
    if (!outPhys) {
        return nullptr;
    }
    memset(reinterpret_cast<void*>(outPhys), 0, pages * PMM::PAGE_SIZE);
    return reinterpret_cast<void*>(outPhys);
}

uint32_t pages_for_bytes(uint64_t bytes) {
    return static_cast<uint32_t>((bytes + PMM::PAGE_SIZE - 1) / PMM::PAGE_SIZE);
}

void io_wait() {
    asm volatile("pause");
}

bool wait_register_set(uint64_t base, uint32_t offset, uint32_t mask, bool set, uint32_t iterations) {
    for (uint32_t i = 0; i < iterations; ++i) {
        const bool isSet = (mmio_read32(base, offset) & mask) == mask;
        if (isSet == set) {
            return true;
        }
        io_wait();
    }
    return false;
}

bool controller_has_pending_interrupt(const XHCIControllerState& state) {
    if (!state.mmioBase) {
        return false;
    }

    const uint32_t status = mmio_read32(state.operationalBase, XHCI_OP_USBSTS);
    if (status & (XHCI_STS_EINT | XHCI_STS_PCD)) {
        return true;
    }

    const uint64_t interrupterBase = state.runtimeBase + XHCI_RT_IR0;
    return (mmio_read32(interrupterBase, XHCI_IR_IMAN) & XHCI_IMAN_IP) != 0;
}

uint64_t port_base(const XHCIControllerState& state, uint8_t portIndex) {
    return state.operationalBase + XHCI_OP_PORT_BASE + static_cast<uint64_t>(portIndex) * XHCI_PORT_STRIDE;
}

uint32_t* input_control_context(XHCIControllerState& state, XHCISlotState& slot) {
    (void)state;
    return reinterpret_cast<uint32_t*>(slot.inputContext);
}

uint32_t* input_slot_context(XHCIControllerState& state, XHCISlotState& slot) {
    return reinterpret_cast<uint32_t*>(slot.inputContext + state.contextSize);
}

uint32_t* input_endpoint_context(XHCIControllerState& state, XHCISlotState& slot, uint8_t endpointIndex) {
    return reinterpret_cast<uint32_t*>(slot.inputContext + (static_cast<uint64_t>(endpointIndex) + 1) * state.contextSize);
}

uint32_t* output_slot_context(XHCIControllerState& state, XHCISlotState& slot) {
    return reinterpret_cast<uint32_t*>(slot.outputContext);
}

uint32_t* output_endpoint_context(XHCIControllerState& state, XHCISlotState& slot, uint8_t endpointIndex) {
    return reinterpret_cast<uint32_t*>(slot.outputContext + static_cast<uint64_t>(endpointIndex) * state.contextSize);
}

void populate_slot_context(XHCIControllerState& state, XHCISlotState& slot, uint8_t contextEntries) {
    auto* slotContext = input_slot_context(state, slot);
    memset(slotContext, 0, state.contextSize);
    if (contextEntries == 0) {
        contextEntries = 1;
    }

    slotContext[0] = (slot.routeString & 0xFFFFF) |
        (static_cast<uint32_t>(slot.speedId) << 20) |
        (static_cast<uint32_t>(contextEntries & 0x1F) << 27);
    slotContext[1] = (static_cast<uint32_t>(slot.rootPortId) << 16) |
        (static_cast<uint32_t>(slot.hubPortCount) << 24);
    slotContext[2] = static_cast<uint32_t>(slot.ttHubSlotId) |
        (static_cast<uint32_t>(slot.ttPortId) << 8) |
        (static_cast<uint32_t>(slot.ttThinkTime & 0x3) << 16);
}

uint16_t default_ep0_max_packet(uint8_t speedId) {
    switch (speedId) {
        case 3:
            return 64;
        case 4:
        case 5:
            return 512;
        default:
            return 8;
    }
}

uint16_t descriptor_ep0_max_packet(uint8_t speedId, uint8_t encoded, uint16_t fallback) {
    if (encoded == 0) {
        return fallback;
    }
    if (speedId >= 4 && encoded <= 9) {
        return static_cast<uint16_t>(1U << encoded);
    }
    return encoded;
}

uint16_t ep0_average_trb_length(uint16_t maxPacket) {
    return maxPacket ? maxPacket : 8;
}

uint8_t floor_log2_u16(uint16_t value) {
    uint8_t log = 0;
    while (value > 1) {
        value >>= 1;
        ++log;
    }
    return log;
}

uint8_t xhci_interrupt_interval(uint8_t speedId, uint8_t descriptorInterval) {
    if (descriptorInterval == 0) {
        descriptorInterval = 10;
    }
    if (speedId == 1 || speedId == 2) {
        uint16_t microframes = static_cast<uint16_t>(descriptorInterval) * 8;
        uint8_t interval = floor_log2_u16(microframes);
        if ((1U << interval) < microframes && interval < 10) {
            ++interval;
        }
        return interval;
    }

    uint8_t interval = static_cast<uint8_t>(descriptorInterval - 1);
    if (interval > 15) {
        interval = 15;
    }
    return interval;
}

uint8_t endpoint_dci(uint8_t endpointAddress) {
    const uint8_t endpointNumber = endpointAddress & 0x0F;
    const bool in = (endpointAddress & USB_ENDPOINT_IN) != 0;
    return static_cast<uint8_t>(endpointNumber * 2 + (in ? 1 : 0));
}

uint8_t max_endpoint_context_dci(const XHCISlotState& slot, uint8_t dci) {
    uint8_t maxDci = dci;
    if (slot.keyboardReady && slot.keyboardDci > maxDci) {
        maxDci = slot.keyboardDci;
    }
    if (slot.mouseReady && slot.mouseDci > maxDci) {
        maxDci = slot.mouseDci;
    }
    if (slot.consumerReady && slot.consumerDci > maxDci) {
        maxDci = slot.consumerDci;
    }
    return maxDci;
}

HIDKeyboardReportLayout boot_keyboard_layout() {
    HIDKeyboardReportLayout layout = {};
    layout.valid = true;
    layout.bootProtocol = true;
    layout.keyBitmap = false;
    layout.reportId = 0;
    layout.keyUsageMinimum = 0;
    layout.modifierBitOffset = 0;
    layout.keyArrayBitOffset = 16;
    layout.keyArrayCount = 6;
    layout.keyArrayReportSize = 8;
    return layout;
}

uint32_t hid_read_bits(const uint8_t* report, uint16_t reportLength, uint16_t bitOffset, uint8_t bitSize) {
    if (bitSize == 0 || bitSize > 16) {
        return 0;
    }

    uint32_t value = 0;
    for (uint8_t bit = 0; bit < bitSize; ++bit) {
        const uint16_t sourceBit = static_cast<uint16_t>(bitOffset + bit);
        const uint16_t byteIndex = sourceBit / 8;
        if (byteIndex >= reportLength) {
            break;
        }
        if ((report[byteIndex] & (1U << (sourceBit & 7))) != 0) {
            value |= 1U << bit;
        }
    }
    return value;
}

bool keyboard_report_matches_id(const HIDKeyboardReportLayout& layout, const uint8_t* report, uint16_t reportLength) {
    return layout.reportId == 0 ||
        (reportLength > 0 && report[0] == layout.reportId);
}

uint16_t keyboard_payload_bit_base(const HIDKeyboardReportLayout& layout) {
    return layout.reportId == 0 ? 0 : 8;
}

uint8_t keyboard_modifier_byte(const HIDKeyboardReportLayout& layout, const uint8_t* report, uint16_t reportLength) {
    uint8_t modifiers = 0;
    const uint16_t base = keyboard_payload_bit_base(layout);
    for (uint8_t bit = 0; bit < 8; ++bit) {
        if (hid_read_bits(report, reportLength, static_cast<uint16_t>(base + layout.modifierBitOffset + bit), 1) != 0) {
            modifiers |= static_cast<uint8_t>(1U << bit);
        }
    }
    return modifiers;
}

uint8_t keyboard_key_usage_at(const HIDKeyboardReportLayout& layout, const uint8_t* report, uint16_t reportLength, uint8_t index) {
    if (index >= layout.keyArrayCount) {
        return 0;
    }

    const uint16_t base = keyboard_payload_bit_base(layout);
    const uint16_t bitOffset = static_cast<uint16_t>(base + layout.keyArrayBitOffset +
        static_cast<uint16_t>(index) * layout.keyArrayReportSize);
    if (layout.keyBitmap) {
        return hid_read_bits(report, reportLength, bitOffset, layout.keyArrayReportSize) != 0 ?
            static_cast<uint8_t>((layout.keyUsageMinimum + index) & 0xFF) : 0;
    }
    return static_cast<uint8_t>(hid_read_bits(report, reportLength, bitOffset, layout.keyArrayReportSize) & 0xFF);
}

void log_hid_report_prefix(uint8_t interfaceNumber, const uint8_t* reportDescriptor, uint16_t length,
                           uint16_t limit = 32) {
    log_str("[usb:hid] if=");
    log_dec(interfaceNumber);
    log_str(" report-prefix=");
    const uint16_t prefixLength = length < limit ? length : limit;
    for (uint16_t i = 0; i < prefixLength; ++i) {
        log_hex(reportDescriptor[i]);
        if (i + 1 < prefixLength) {
            log_str(" ");
        }
    }
    if (length > prefixLength) {
        log_str(" ...");
    }
    log_str("\n");
}

HIDKeyboardParseStatus parse_hid_keyboard_report_descriptor(const uint8_t* reportDescriptor, uint16_t length, HIDKeyboardReportLayout& outLayout) {
    HIDKeyboardReportLayout layout = {};
    layout.reportId = 0;
    layout.modifierBitOffset = 0xFFFF;
    layout.keyArrayBitOffset = 0xFFFF;
    layout.keyArrayReportSize = 8;
    layout.keyUsageMinimum = 0;
    bool sawKeyboardCollection = false;

    uint16_t offset = 0;
    uint16_t reportBitOffset = 0;
    uint16_t usagePage = 0;
    uint16_t usageMinimum = 0;
    uint16_t usageMaximum = 0;
    uint8_t reportSize = 0;
    uint8_t reportCount = 0;
    uint8_t reportId = 0;
    uint8_t collectionDepth = 0;
    uint8_t keyboardCollectionDepth = 0;
    bool pendingKeyboardApplication = false;

    while (offset < length) {
        const uint8_t prefix = reportDescriptor[offset++];
        if (prefix == 0xFE) {
            if (offset + 2 > length) {
                break;
            }
            const uint8_t dataSize = reportDescriptor[offset];
            offset = static_cast<uint16_t>(offset + 2 + dataSize);
            continue;
        }

        const uint8_t sizeCode = prefix & 0x03;
        const uint8_t dataSize = sizeCode == 3 ? 4 : sizeCode;
        const uint8_t type = (prefix >> 2) & 0x03;
        const uint8_t tag = (prefix >> 4) & 0x0F;
        if (offset + dataSize > length) {
            break;
        }

        uint32_t value = 0;
        for (uint8_t i = 0; i < dataSize; ++i) {
            value |= static_cast<uint32_t>(reportDescriptor[offset + i]) << (i * 8);
        }
        offset = static_cast<uint16_t>(offset + dataSize);

        if (type == 1) {
            if (tag == 0x0) {
                usagePage = static_cast<uint16_t>(value);
            } else if (tag == 0x7) {
                reportSize = static_cast<uint8_t>(value);
            } else if (tag == 0x8) {
                reportId = static_cast<uint8_t>(value);
                reportBitOffset = 0;
            } else if (tag == 0x9) {
                reportCount = static_cast<uint8_t>(value);
            }
        } else if (type == 2) {
            if (tag == 0x0) {
                const uint16_t usage = dataSize <= 2 ? static_cast<uint16_t>(value) : static_cast<uint16_t>(value & 0xFFFF);
                if (usagePage == 0x01 && usage == 0x06) {
                    pendingKeyboardApplication = true;
                }
            } else if (tag == 0x1) {
                usageMinimum = static_cast<uint16_t>(value);
            } else if (tag == 0x2) {
                usageMaximum = static_cast<uint16_t>(value);
            }
        } else if (type == 0) {
            if (tag == 0xA) {
                ++collectionDepth;
                if (pendingKeyboardApplication && value == 0x01) {
                    keyboardCollectionDepth = collectionDepth;
                    layout.reportId = reportId;
                    sawKeyboardCollection = true;
                }
                pendingKeyboardApplication = false;
                usageMinimum = 0;
                usageMaximum = 0;
            } else if (tag == 0xC) {
                if (keyboardCollectionDepth == collectionDepth) {
                    keyboardCollectionDepth = 0;
                }
                if (collectionDepth > 0) {
                    --collectionDepth;
                }
            } else if (tag == 0x8) {
                const bool inKeyboardCollection = keyboardCollectionDepth != 0;
                const bool variable = (value & 0x02) != 0;
                if (inKeyboardCollection && usagePage == 0x07) {
                    if (variable && usageMinimum <= 0xE0 && usageMaximum >= 0xE7 && reportSize == 1 && reportCount >= 8) {
                        layout.modifierBitOffset = reportBitOffset;
                    } else if (!variable && reportSize <= 8 && reportCount > 0) {
                        layout.keyArrayBitOffset = reportBitOffset;
                        layout.keyArrayCount = reportCount;
                        layout.keyArrayReportSize = reportSize ? reportSize : 8;
                        layout.keyBitmap = false;
                        layout.keyUsageMinimum = 0;
                    } else if (variable && usageMaximum < 0xE0 && reportSize <= 8 && reportCount > 0) {
                        layout.keyArrayBitOffset = reportBitOffset;
                        layout.keyArrayCount = reportCount;
                        layout.keyArrayReportSize = reportSize ? reportSize : 1;
                        layout.keyBitmap = true;
                        layout.keyUsageMinimum = usageMinimum;
                    }
                }
                reportBitOffset = static_cast<uint16_t>(reportBitOffset + static_cast<uint16_t>(reportSize) * reportCount);
                usageMinimum = 0;
                usageMaximum = 0;
            } else if (tag == 0x9 || tag == 0xB) {
                usageMinimum = 0;
                usageMaximum = 0;
            }
        }
    }

    if (!sawKeyboardCollection) {
        return HIDKeyboardParseStatus::NotKeyboard;
    }
    if (layout.keyArrayBitOffset == 0xFFFF || layout.keyArrayCount == 0) {
        return HIDKeyboardParseStatus::KeyboardWithoutKeys;
    }
    if (layout.modifierBitOffset == 0xFFFF) {
        layout.modifierBitOffset = 0;
    }
    // A bitmap keeps every bit (its usages stay below the modifiers, 0xE0):
    // a cap at 128 dropped the keys from usage 0x80 on, Volume Up/Down.
    if (!layout.keyBitmap && layout.keyArrayCount > 16) {
        layout.keyArrayCount = 16;
    }
    layout.valid = true;
    layout.bootProtocol = false;
    outLayout = layout;
    return HIDKeyboardParseStatus::Keyboard;
}

void submit_keyboard_transfer(XHCIControllerState& state, XHCISlotState& slot);
void complete_keyboard_transfer(XHCIControllerState& state, XHCISlotState& slot);
void submit_mouse_transfer(XHCIControllerState& state, XHCISlotState& slot);
void complete_mouse_transfer(XHCIControllerState& state, XHCISlotState& slot);
bool xhci_control_transfer(XHCIControllerState& state, XHCISlotState& slot, const UsbSetupPacket& setup, void* data, uint16_t length,
                           uint64_t timeoutMs = XHCI_TRANSFER_TIMEOUT_MS, uint32_t* actual = nullptr);
bool bring_up_connected_port(XHCIControllerState& state, uint8_t portIndex);
bool enumerate_device(XHCIControllerState& state, const XHCIEnumerationTarget& target);
bool enumerate_hub(XHCIControllerState& state, XHCISlotState& hubSlot);
bool usbnet_owns_slot(const XHCIControllerState& state, uint8_t slotId);
void usbnet_transfer_event(XHCIControllerState& state, const XHCITransferRequestBlock& event, uint32_t endpointId,
                           uint32_t code);
bool usb_audio_transfer_event(XHCIControllerState& state, uint8_t slotId, uint32_t endpointId,
                              const XHCITransferRequestBlock& event, uint32_t code);
void usb_audio_port_gone(XHCIControllerState& state, uint8_t rootPortId);
void usb_audio_service();
bool usb_consumer_transfer_event(XHCIControllerState& state, uint8_t slotId, uint32_t endpointId,
                                 const XHCITransferRequestBlock& event, uint32_t code);
void usb_consumer_shared_report(XHCIControllerState& state, uint8_t slotId, uint8_t interfaceNumber,
                                const uint8_t* report, uint32_t length);
void usb_consumer_slot_reset(XHCIControllerState& state, uint8_t slotId);
void usb_consumer_port_gone(XHCIControllerState& state, uint8_t rootPortId);
bool umod_transfer_event(XHCIControllerState& state, uint8_t slotId, uint32_t endpointId,
                         const XHCITransferRequestBlock& event, uint32_t code);
void umod_port_gone(XHCIControllerState& state, uint8_t rootPortId);

void portsc_write(XHCIControllerState& state, uint8_t portIndex, uint32_t status, uint32_t setBits, uint32_t clearChangeBits) {
    const uint32_t value = (status & XHCI_PORTSC_PRESERVE_MASK) |
        setBits |
        (clearChangeBits & XHCI_PORTSC_CHANGE_MASK);
    mmio_write32(port_base(state, portIndex), XHCI_PORTSC, value);
}

uint8_t port_speed_id(uint32_t status) {
    return static_cast<uint8_t>((status & XHCI_PORTSC_SPEED_MASK) >> XHCI_PORTSC_SPEED_SHIFT);
}

void log_port_status(uint8_t port, uint32_t status) {
    const uint8_t speedId = port_speed_id(status);
    log_str("[usb:xhci] port ");
    log_dec(port);
    log_str(" status=");
    log_hex(status);
    log_str(" connected=");
    log_dec((status & XHCI_PORTSC_CCS) ? 1 : 0);
    log_str(" enabled=");
    log_dec((status & XHCI_PORTSC_PED) ? 1 : 0);
    log_str(" speed=");
    log_dec(speedId);
    log_str("(");
    log_str(port_speed_name(speedId));
    log_str(" ");
    log_dec(port_speed_mbps(speedId));
    log_str("Mbps)");
    log_str("\n");
}

void log_enumeration_stage(
    XHCIControllerState& state,
    uint8_t portId,
    uint8_t slotId,
    const char* stage,
    const char* detail = nullptr
) {
    log_str("[usb:xhci] bus=");
    log_dec(state.bus);
    log_str(" port=");
    log_dec(portId);
    log_str(" addr=");
    log_dec(slotId);
    log_str(" stage=");
    log_str(stage);
    if (detail && detail[0] != '\0') {
        log_str(" ");
        log_str(detail);
    }
    log_str("\n");
}

void log_enumeration_failure(
    XHCIControllerState& state,
    uint8_t portId,
    uint8_t slotId,
    const char* stage,
    uint32_t status = 0,
    bool includeStatus = false
) {
    log_str("[usb:xhci] bus=");
    log_dec(state.bus);
    log_str(" port=");
    log_dec(portId);
    log_str(" addr=");
    log_dec(slotId);
    log_str(" stage=");
    log_str(stage);
    log_str(" failed");
    if (includeStatus) {
        log_str(" status=");
        log_hex(status);
    }
    log_str("\n");
}

bool wait_for_port_reset_complete(XHCIControllerState& state, uint8_t portIndex, uint32_t& status) {
    for (uint32_t i = 0; i < XHCI_PORT_RESET_TIMEOUT; ++i) {
        handle_controller_interrupt(state);
        status = mmio_read32(port_base(state, portIndex), XHCI_PORTSC);
        if ((status & XHCI_PORTSC_CCS) == 0) {
            return false;
        }
        if ((status & XHCI_PORTSC_PR) == 0 &&
            ((status & XHCI_PORTSC_PRC) || (status & XHCI_PORTSC_PED))) {
            return true;
        }
        io_wait();
    }
    return false;
}

bool wait_for_port_enabled(XHCIControllerState& state, uint8_t portIndex, uint32_t& status) {
    for (uint32_t i = 0; i < XHCI_PORT_RESET_TIMEOUT; ++i) {
        handle_controller_interrupt(state);
        status = mmio_read32(port_base(state, portIndex), XHCI_PORTSC);
        if ((status & XHCI_PORTSC_PR) == 0 && (status & XHCI_PORTSC_PED)) {
            return true;
        }
        if ((status & XHCI_PORTSC_CCS) == 0) {
            return false;
        }
        io_wait();
    }
    return false;
}

void drain_events(XHCIControllerState& state) {
    if (!state.eventRing || !state.eventRingPhys) {
        return;
    }

    uint32_t drained = 0;
    while (drained < XHCI_EVENT_RING_TRBS) {
        // A copy, and the dequeue moved past it before it is handled: handling
        // a port change enumerates the port, which drains the ring again from
        // inside here. Moving on afterwards made that inner drain handle this
        // event a second time and this one then step past a slot the xHC had
        // not written yet, so the next event (a replugged device's connect)
        // was lost and ERDP ran one ahead of the producer.
        // The cycle bit first, and only then the rest: the xHC writes the
        // control dword last, so a copy taken before the check could pair a
        // fresh cycle bit with a stale TRB pointer (a keyboard report that
        // then matched nothing: a lost key).
        XHCITransferRequestBlock* slotTrb = &state.eventRing[state.eventDequeue];
        const uint32_t control =
            *reinterpret_cast<volatile uint32_t*>(reinterpret_cast<uint8_t*>(slotTrb) + 12);
        if (((control & XHCI_TRB_CYCLE) != 0) != state.eventCycle) {
            break;
        }
        asm volatile("" ::: "memory");
        XHCITransferRequestBlock event = {};
        event.parameter = *reinterpret_cast<volatile uint64_t*>(slotTrb);
        event.status = *reinterpret_cast<volatile uint32_t*>(reinterpret_cast<uint8_t*>(slotTrb) + 8);
        event.control = control;
        ++state.eventDequeue;
        if (state.eventDequeue >= XHCI_EVENT_RING_TRBS) {
            state.eventDequeue = 0;
            state.eventCycle = !state.eventCycle;
        }
        ++drained;

        log_event(event);
        if (trb_type(event) == XHCI_TRB_TYPE_COMMAND_COMPLETION_EVENT) {
            const uint32_t code = trb_completion_code(event);
            const uint8_t slotId = static_cast<uint8_t>(event.control >> XHCI_TRB_SLOT_ID_SHIFT);
            log_command_completion(event.parameter, code, slotId);
            if (state.commandPending && event_trb_pointer(event) == state.pendingCommandPhys) {
                state.commandPending = false;
                state.commandCompleted = true;
                state.lastCommandCompletionCode = code;
                state.lastCommandSlotId = slotId;
            }
        } else if (trb_type(event) == XHCI_TRB_TYPE_TRANSFER_EVENT) {
            const uint8_t slotId = static_cast<uint8_t>(event.control >> XHCI_TRB_SLOT_ID_SHIFT);
            if (slotId != 0) {
                XHCISlotState& slot = state.slots[slotId];
                const uint32_t code = trb_completion_code(event);
                const uint32_t endpointId = (event.control >> XHCI_TRB_ENDPOINT_ID_SHIFT) & 0x1F;
                if (endpointId != 1 && usb_audio_transfer_event(state, slotId, endpointId, event, code)) {
                    // an audio stream's isochronous TD (nothing else of this slot's)
                } else if (endpointId != 1 && umod_transfer_event(state, slotId, endpointId, event, code)) {
                    // a transfer of a device a driver module took
                } else if (endpointId != 1 && usbnet_owns_slot(state, slotId)) {
                    usbnet_transfer_event(state, event, endpointId, code);
                } else if (endpointId != 1 && usb_consumer_transfer_event(state, slotId, endpointId, event, code)) {
                    // a Consumer Control report (the volume keys)
                }
                // The status stage's event ends a control transfer; so does an
                // error on any of its TRBs (a STALL in the data stage points
                // at the data TRB, and nothing more comes: ep0 is halted).
                const bool ep0Error = endpointId == 1 && code != XHCI_COMPLETION_SUCCESS && code != 13;
                if (slot.transferPending && endpointId == 1 && slot.pendingDataPhys &&
                    event_trb_pointer(event) == slot.pendingDataPhys) {
                    slot.lastDataResidual = event.status & 0xFFFFFF;   // a short IN data stage
                }
                if (slot.transferPending && (event_trb_pointer(event) == slot.pendingTransferPhys || ep0Error)) {
                    slot.transferPending = false;
                    slot.transferCompleted = true;
                    slot.lastTransferCompletionCode = code;
                }
                if (slot.keyboardPending && event_trb_pointer(event) == slot.pendingKeyboardTransferPhys) {
                    slot.keyboardPending = false;
                    slot.lastKeyboardCompletionCode = trb_completion_code(event);
                    complete_keyboard_transfer(state, slot);
                }
                if (slot.mousePending && event_trb_pointer(event) == slot.pendingMouseTransferPhys) {
                    slot.mousePending = false;
                    slot.lastMouseCompletionCode = trb_completion_code(event);
                    // The bytes that came: the TRB asked for mouseMaxPacket,
                    // the event has what was left of it.
                    const uint32_t residual = event.status & 0xFFFFFF;
                    slot.lastMouseTransferLength = residual < slot.mouseMaxPacket ? slot.mouseMaxPacket - residual : 0;
                    complete_mouse_transfer(state, slot);
                }
            }
        } else if (trb_type(event) == XHCI_TRB_TYPE_PORT_STATUS_CHANGE_EVENT) {
            const uint8_t portId = static_cast<uint8_t>((event.parameter >> 24) & 0xFF);
            if (portId != 0 && portId <= state.maxPorts) {
                const uint8_t portIndex = static_cast<uint8_t>(portId - 1);
                uint32_t status = mmio_read32(port_base(state, portIndex), XHCI_PORTSC);
                log_port_status(portId, status);
                if (!state.portBusy[portIndex]) {
                    bring_up_connected_port(state, portIndex);
                    status = mmio_read32(port_base(state, portIndex), XHCI_PORTSC);
                    portsc_write(state, portIndex, status, 0, XHCI_PORTSC_CHANGE_MASK);
                }
            }
        }
    }

    const uint64_t erdp = state.eventRingPhys +
        static_cast<uint64_t>(state.eventDequeue) * sizeof(XHCITransferRequestBlock);
    const uint64_t interrupterBase = state.runtimeBase + XHCI_RT_IR0;
    mmio_write64(interrupterBase, XHCI_IR_ERDP, erdp | XHCI_ERDP_EHB);
}

uint64_t command_trb_phys(const XHCIControllerState& state, uint32_t index) {
    return state.commandRingPhys + static_cast<uint64_t>(index) * sizeof(XHCITransferRequestBlock);
}

void advance_command_ring(XHCIControllerState& state) {
    if (state.commandEnqueue + 1 >= XHCI_COMMAND_RING_TRBS - 1) {
        XHCITransferRequestBlock& link = state.commandRing[XHCI_COMMAND_RING_TRBS - 1];
        link.parameter = state.commandRingPhys;
        link.status = 0;
        link.control = (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) |
            XHCI_LINK_TOGGLE_CYCLE |
            (state.commandCycle ? XHCI_TRB_CYCLE : 0);
        state.commandEnqueue = 0;
        state.commandCycle = !state.commandCycle;
        return;
    }

    ++state.commandEnqueue;
}

bool submit_command(XHCIControllerState& state, XHCITransferRequestBlock command, XHCITransferRequestBlock* completion) {
    if (!state.commandRing || state.commandPending) {
        return false;
    }

    const uint32_t enqueue = state.commandEnqueue;
    command.control = (command.control & ~XHCI_TRB_CYCLE) | (state.commandCycle ? XHCI_TRB_CYCLE : 0);
    state.commandRing[enqueue] = command;

    state.pendingCommandPhys = command_trb_phys(state, enqueue);
    state.commandPending = true;
    state.commandCompleted = false;
    state.lastCommandCompletionCode = 0;
    state.lastCommandSlotId = 0;

    advance_command_ring(state);
    asm volatile("" ::: "memory");
    mmio_write32(state.doorbellBase, 0, 0);

    for (uint32_t i = 0; i < XHCI_COMMAND_TIMEOUT; ++i) {
        handle_controller_interrupt(state);
        if (state.commandCompleted) {
            if (completion) {
                completion->parameter = state.pendingCommandPhys;
                completion->status = state.lastCommandCompletionCode << XHCI_TRB_COMPLETION_CODE_SHIFT;
                completion->control = static_cast<uint32_t>(state.lastCommandSlotId) << XHCI_TRB_SLOT_ID_SHIFT;
            }
            return state.lastCommandCompletionCode == XHCI_COMPLETION_SUCCESS;
        }
        io_wait();
    }

    log_str("[usb:xhci] command timeout trb=");
    log_hex(state.pendingCommandPhys);
    log_str(" type=");
    log_dec(trb_type(command));
    log_str("\n");
    state.commandPending = false;
    return false;
}

bool command_enable_slot(XHCIControllerState& state, uint8_t* outSlotId) {
    XHCITransferRequestBlock command = {};
    command.control = XHCI_TRB_TYPE_ENABLE_SLOT_COMMAND << XHCI_TRB_TYPE_SHIFT;

    XHCITransferRequestBlock completion = {};
    if (!submit_command(state, command, &completion)) {
        return false;
    }

    if (outSlotId) {
        *outSlotId = static_cast<uint8_t>(completion.control >> XHCI_TRB_SLOT_ID_SHIFT);
    }
    return true;
}

bool command_address_device(XHCIControllerState& state, uint8_t slotId, uint64_t inputContextPhys, bool blockSetAddressRequest) {
    XHCITransferRequestBlock command = {};
    command.parameter = inputContextPhys;
    command.control = (XHCI_TRB_TYPE_ADDRESS_DEVICE_COMMAND << XHCI_TRB_TYPE_SHIFT) |
        (blockSetAddressRequest ? (1U << 9) : 0) |
        (static_cast<uint32_t>(slotId) << XHCI_TRB_SLOT_ID_SHIFT);
    return submit_command(state, command, nullptr);
}

bool command_configure_endpoint(XHCIControllerState& state, uint8_t slotId, uint64_t inputContextPhys, bool deconfigure) {
    XHCITransferRequestBlock command = {};
    command.parameter = inputContextPhys;
    command.control = (XHCI_TRB_TYPE_CONFIGURE_ENDPOINT_COMMAND << XHCI_TRB_TYPE_SHIFT) |
        (deconfigure ? (1U << 9) : 0) |
        (static_cast<uint32_t>(slotId) << XHCI_TRB_SLOT_ID_SHIFT);
    return submit_command(state, command, nullptr);
}

bool command_evaluate_context(XHCIControllerState& state, uint8_t slotId, uint64_t inputContextPhys) {
    XHCITransferRequestBlock command = {};
    command.parameter = inputContextPhys;
    command.control = (XHCI_TRB_TYPE_EVALUATE_CONTEXT_COMMAND << XHCI_TRB_TYPE_SHIFT) |
        (static_cast<uint32_t>(slotId) << XHCI_TRB_SLOT_ID_SHIFT);
    return submit_command(state, command, nullptr);
}

bool command_stop_endpoint(XHCIControllerState& state, uint8_t slotId, uint8_t endpointId, bool suspend) {
    XHCITransferRequestBlock command = {};
    command.control = (XHCI_TRB_TYPE_STOP_ENDPOINT_COMMAND << XHCI_TRB_TYPE_SHIFT) |
        (static_cast<uint32_t>(endpointId) << XHCI_TRB_ENDPOINT_ID_SHIFT) |
        (suspend ? (1U << 23) : 0) |
        (static_cast<uint32_t>(slotId) << XHCI_TRB_SLOT_ID_SHIFT);
    return submit_command(state, command, nullptr);
}

bool command_reset_endpoint(XHCIControllerState& state, uint8_t slotId, uint8_t endpointId, bool transferStatePreserve) {
    XHCITransferRequestBlock command = {};
    command.control = (XHCI_TRB_TYPE_RESET_ENDPOINT_COMMAND << XHCI_TRB_TYPE_SHIFT) |
        (transferStatePreserve ? (1U << 9) : 0) |
        (static_cast<uint32_t>(endpointId) << XHCI_TRB_ENDPOINT_ID_SHIFT) |
        (static_cast<uint32_t>(slotId) << XHCI_TRB_SLOT_ID_SHIFT);
    return submit_command(state, command, nullptr);
}

bool command_set_tr_dequeue(XHCIControllerState& state, uint8_t slotId, uint8_t endpointId, uint64_t dequeuePhys,
                            bool cycle) {
    XHCITransferRequestBlock command = {};
    command.parameter = dequeuePhys | (cycle ? 1u : 0u);   // DCS in bit 0, stream context type 0
    command.control = (XHCI_TRB_TYPE_SET_TR_DEQUEUE_COMMAND << XHCI_TRB_TYPE_SHIFT) |
        (static_cast<uint32_t>(endpointId) << XHCI_TRB_ENDPOINT_ID_SHIFT) |
        (static_cast<uint32_t>(slotId) << XHCI_TRB_SLOT_ID_SHIFT);
    return submit_command(state, command, nullptr);
}

void setup_keyboard_ring(XHCISlotState& slot) {
    memset(slot.keyboardRing, 0, slot.keyboardRingPages * PMM::PAGE_SIZE);
    slot.keyboardEnqueue = 0;
    slot.keyboardCycle = true;

    auto& link = slot.keyboardRing[XHCI_TRANSFER_RING_TRBS - 1];
    link.parameter = slot.keyboardRingPhys;
    link.status = 0;
    link.control = (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) |
        XHCI_LINK_TOGGLE_CYCLE |
        XHCI_TRB_CYCLE;
}

uint64_t keyboard_trb_phys(const XHCISlotState& slot, uint32_t index) {
    return slot.keyboardRingPhys + static_cast<uint64_t>(index) * sizeof(XHCITransferRequestBlock);
}

void advance_keyboard_ring(XHCISlotState& slot) {
    if (slot.keyboardEnqueue + 1 >= XHCI_TRANSFER_RING_TRBS - 1) {
        auto& link = slot.keyboardRing[XHCI_TRANSFER_RING_TRBS - 1];
        link.parameter = slot.keyboardRingPhys;
        link.status = 0;
        link.control = (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) |
            XHCI_LINK_TOGGLE_CYCLE |
            (slot.keyboardCycle ? XHCI_TRB_CYCLE : 0);
        slot.keyboardEnqueue = 0;
        slot.keyboardCycle = !slot.keyboardCycle;
        return;
    }

    ++slot.keyboardEnqueue;
}

uint64_t enqueue_keyboard_trb(XHCISlotState& slot, XHCITransferRequestBlock trb) {
    const uint32_t index = slot.keyboardEnqueue;
    trb.control = (trb.control & ~XHCI_TRB_CYCLE) | (slot.keyboardCycle ? XHCI_TRB_CYCLE : 0);
    slot.keyboardRing[index] = trb;
    advance_keyboard_ring(slot);
    return keyboard_trb_phys(slot, index);
}

void submit_keyboard_transfer(XHCIControllerState& state, XHCISlotState& slot) {
    if (!slot.keyboardReady || slot.keyboardPending || !slot.keyboardReport || !slot.keyboardRing) {
        return;
    }

    memset(slot.keyboardReport, 0, slot.keyboardMaxPacket);
    XHCITransferRequestBlock trb = {};
    trb.parameter = slot.keyboardReportPhys;
    trb.status = slot.keyboardMaxPacket;
    trb.control = (XHCI_TRB_TYPE_NORMAL << XHCI_TRB_TYPE_SHIFT) |
        XHCI_TRB_ISP |
        XHCI_TRB_IOC;
    slot.pendingKeyboardTransferPhys = enqueue_keyboard_trb(slot, trb);
    slot.keyboardPending = true;
    slot.lastKeyboardCompletionCode = 0;
    asm volatile("" ::: "memory");
    mmio_write32(state.doorbellBase, slot.slotId * 4, slot.keyboardDci);
}

void complete_keyboard_transfer(XHCIControllerState& state, XHCISlotState& slot) {
    if (slot.lastKeyboardCompletionCode != XHCI_COMPLETION_SUCCESS &&
        slot.lastKeyboardCompletionCode != 13) {
        log_str("[usb:kbd] interrupt cc=");
        log_dec(slot.lastKeyboardCompletionCode);
        log_str("(");
        log_str(completion_code_name(slot.lastKeyboardCompletionCode));
        log_str(")\n");
        submit_keyboard_transfer(state, slot);
        return;
    }

    const uint8_t* report = slot.keyboardReport;
    const HIDKeyboardReportLayout& layout = slot.keyboardLayout.valid ? slot.keyboardLayout : boot_keyboard_layout();
    // A report-protocol keyboard may send its media keys under another
    // report ID of the same interface (or in the keyboard report itself).
    if (!layout.bootProtocol) {
        usb_consumer_shared_report(state, slot.slotId, slot.keyboardInterface, report, slot.keyboardMaxPacket);
    }
    if (!keyboard_report_matches_id(layout, report, slot.keyboardMaxPacket)) {
        submit_keyboard_transfer(state, slot);
        return;
    }

    // Presses and releases against the previous report. A bitmap (an NKRO
    // keyboard: one bit per key) becomes the list of keys it holds, the
    // first 32: indexing it by position read only its first 32 bits, so the
    // keys from the 33rd usage on (most letters past the first rows, Volume
    // Up/Down at 0x80/0x81) never arrived.
    uint8_t oldKeys[32] = {};
    uint8_t newKeys[32] = {};
    uint8_t count = 0;
    if (layout.keyBitmap) {
        uint8_t oldCount = 0;
        uint8_t newCount = 0;
        for (uint16_t i = 0; i < layout.keyArrayCount; ++i) {
            const uint8_t oldUsage = keyboard_key_usage_at(layout, slot.lastKeyboardReport, slot.keyboardMaxPacket,
                                                           static_cast<uint8_t>(i));
            const uint8_t newUsage = keyboard_key_usage_at(layout, report, slot.keyboardMaxPacket, static_cast<uint8_t>(i));
            if (oldUsage && oldCount < 32) oldKeys[oldCount++] = oldUsage;
            if (newUsage && newCount < 32) newKeys[newCount++] = newUsage;
        }
        count = 32;
    } else {
        count = layout.keyArrayCount < 32 ? layout.keyArrayCount : 32;
        for (uint8_t i = 0; i < count; ++i) {
            oldKeys[i] = keyboard_key_usage_at(layout, slot.lastKeyboardReport, slot.keyboardMaxPacket, i);
            newKeys[i] = keyboard_key_usage_at(layout, report, slot.keyboardMaxPacket, i);
        }
    }
    if (Keyboard::get().hidKeyboardReport(keyboard_modifier_byte(layout, slot.lastKeyboardReport, slot.keyboardMaxPacket),
                                          keyboard_modifier_byte(layout, report, slot.keyboardMaxPacket),
                                          oldKeys, newKeys, count, "[usb:kbd]")) {
        g_inputActivity = true;
        memcpy(slot.lastKeyboardReport, report, sizeof(slot.lastKeyboardReport));
    }
    submit_keyboard_transfer(state, slot);
}

bool send_hid_boot_requests(XHCIControllerState& state, XHCISlotState& slot) {
    UsbSetupPacket setup = {};
    setup.requestType = 0x21;
    setup.request = USB_REQUEST_SET_PROTOCOL;
    setup.value = 0;
    setup.index = slot.keyboardInterface;
    setup.length = 0;
    if (!xhci_control_transfer(state, slot, setup, nullptr, 0)) {
        log_str("[usb:kbd] set boot protocol failed\n");
    }

    setup = {};
    setup.requestType = 0x21;
    setup.request = USB_REQUEST_SET_IDLE;
    setup.value = 0;
    setup.index = slot.keyboardInterface;
    setup.length = 0;
    if (!xhci_control_transfer(state, slot, setup, nullptr, 0)) {
        log_str("[usb:kbd] set idle failed\n");
    }

    return true;
}

bool configure_keyboard_endpoint(
    XHCIControllerState& state,
    XHCISlotState& slot,
    uint8_t interfaceNumber,
    uint8_t endpointAddress,
    uint16_t maxPacket,
    uint8_t interval,
    const HIDKeyboardReportLayout& layout
) {
    const uint8_t dci = endpoint_dci(endpointAddress);
    if (dci == 0 || dci >= 32) {
        return false;
    }

    slot.keyboardDci = dci;
    slot.keyboardInterface = interfaceNumber;
    slot.keyboardMaxPacket = static_cast<uint8_t>((maxPacket & 0x7FF) ? (maxPacket & 0x7FF) : 8);
    if (slot.keyboardMaxPacket > USB_HID_MAX_KEYBOARD_REPORT) {
        slot.keyboardMaxPacket = USB_HID_MAX_KEYBOARD_REPORT;
    }
    slot.keyboardLayout = layout.valid ? layout : boot_keyboard_layout();
    if (interval == 0) {
        interval = 10;
    }

    slot.keyboardRingPages = pages_for_bytes(XHCI_TRANSFER_RING_TRBS * sizeof(XHCITransferRequestBlock));
    slot.keyboardReportPages = pages_for_bytes(slot.keyboardMaxPacket);
    slot.keyboardRing = reinterpret_cast<XHCITransferRequestBlock*>(alloc_dma_pages(slot.keyboardRingPages, slot.keyboardRingPhys));
    slot.keyboardReport = reinterpret_cast<uint8_t*>(alloc_dma_pages(slot.keyboardReportPages, slot.keyboardReportPhys));
    if (!slot.keyboardRing || !slot.keyboardReport) {
        log_str("[usb:kbd] interrupt ring allocation failed\n");
        return false;
    }
    setup_keyboard_ring(slot);
    memset(slot.lastKeyboardReport, 0, sizeof(slot.lastKeyboardReport));

    memset(slot.inputContext, 0, slot.inputContextPages * PMM::PAGE_SIZE);
    auto* control = input_control_context(state, slot);
    control[1] = (1U << 0) | (1U << dci);

    populate_slot_context(state, slot, max_endpoint_context_dci(slot, dci));

    auto* endpoint = input_endpoint_context(state, slot, dci);
    memset(endpoint, 0, state.contextSize);
    endpoint[0] = static_cast<uint32_t>(xhci_interrupt_interval(slot.speedId, interval)) << 16;
    endpoint[1] = (3U << 1) |
        (static_cast<uint32_t>(XHCI_ENDPOINT_TYPE_INTERRUPT_IN) << 3) |
        (static_cast<uint32_t>(slot.keyboardMaxPacket) << 16);
    endpoint[2] = static_cast<uint32_t>(slot.keyboardRingPhys | 1U);
    endpoint[3] = static_cast<uint32_t>(slot.keyboardRingPhys >> 32);
    endpoint[4] = slot.keyboardMaxPacket;

    if (!command_configure_endpoint(state, slot.slotId, slot.inputContextPhys, false)) {
        log_str("[usb:kbd] configure endpoint failed\n");
        return false;
    }

    if (slot.keyboardLayout.bootProtocol) {
        send_hid_boot_requests(state, slot);
    } else {
        UsbSetupPacket setup = {};
        setup.requestType = 0x21;
        setup.request = USB_REQUEST_SET_IDLE;
        setup.value = 0;
        setup.index = slot.keyboardInterface;
        setup.length = 0;
        if (!xhci_control_transfer(state, slot, setup, nullptr, 0)) {
            log_str("[usb:kbd] set idle failed\n");
        }
    }

    slot.keyboardReady = true;
    log_str("[usb:kbd] ready slot=");
    log_dec(slot.slotId);
    log_str(" if=");
    log_dec(slot.keyboardInterface);
    log_str(" dci=");
    log_dec(slot.keyboardDci);
    log_str(" max=");
    log_dec(slot.keyboardMaxPacket);
    log_str("\n");
    submit_keyboard_transfer(state, slot);
    return true;
}

void setup_mouse_ring(XHCISlotState& slot) {
    memset(slot.mouseRing, 0, slot.mouseRingPages * PMM::PAGE_SIZE);
    slot.mouseEnqueue = 0;
    slot.mouseCycle = true;

    auto& link = slot.mouseRing[XHCI_TRANSFER_RING_TRBS - 1];
    link.parameter = slot.mouseRingPhys;
    link.status = 0;
    link.control = (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) |
        XHCI_LINK_TOGGLE_CYCLE |
        XHCI_TRB_CYCLE;
}

uint64_t mouse_trb_phys(const XHCISlotState& slot, uint32_t index) {
    return slot.mouseRingPhys + static_cast<uint64_t>(index) * sizeof(XHCITransferRequestBlock);
}

void advance_mouse_ring(XHCISlotState& slot) {
    if (slot.mouseEnqueue + 1 >= XHCI_TRANSFER_RING_TRBS - 1) {
        auto& link = slot.mouseRing[XHCI_TRANSFER_RING_TRBS - 1];
        link.parameter = slot.mouseRingPhys;
        link.status = 0;
        link.control = (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) |
            XHCI_LINK_TOGGLE_CYCLE |
            (slot.mouseCycle ? XHCI_TRB_CYCLE : 0);
        slot.mouseEnqueue = 0;
        slot.mouseCycle = !slot.mouseCycle;
        return;
    }

    ++slot.mouseEnqueue;
}

uint64_t enqueue_mouse_trb(XHCISlotState& slot, XHCITransferRequestBlock trb) {
    const uint32_t index = slot.mouseEnqueue;
    trb.control = (trb.control & ~XHCI_TRB_CYCLE) | (slot.mouseCycle ? XHCI_TRB_CYCLE : 0);
    slot.mouseRing[index] = trb;
    advance_mouse_ring(slot);
    return mouse_trb_phys(slot, index);
}

void submit_mouse_transfer(XHCIControllerState& state, XHCISlotState& slot) {
    if (!slot.mouseReady || slot.mousePending || !slot.mouseReport || !slot.mouseRing) {
        return;
    }

    memset(slot.mouseReport, 0, slot.mouseMaxPacket);
    XHCITransferRequestBlock trb = {};
    trb.parameter = slot.mouseReportPhys;
    trb.status = slot.mouseMaxPacket;
    trb.control = (XHCI_TRB_TYPE_NORMAL << XHCI_TRB_TYPE_SHIFT) |
        XHCI_TRB_ISP |
        XHCI_TRB_IOC;
    slot.pendingMouseTransferPhys = enqueue_mouse_trb(slot, trb);
    slot.mousePending = true;
    slot.lastMouseCompletionCode = 0;
    asm volatile("" ::: "memory");
    mmio_write32(state.doorbellBase, slot.slotId * 4, slot.mouseDci);
}

void complete_mouse_transfer(XHCIControllerState& state, XHCISlotState& slot) {
    if (slot.lastMouseCompletionCode != XHCI_COMPLETION_SUCCESS &&
        slot.lastMouseCompletionCode != 13) {
        log_str("[usb:mouse] interrupt cc=");
        log_dec(slot.lastMouseCompletionCode);
        log_str("(");
        log_str(completion_code_name(slot.lastMouseCompletionCode));
        log_str(")\n");
        submit_mouse_transfer(state, slot);
        return;
    }

    const uint32_t length = slot.lastMouseTransferLength;
    const uint8_t* report = slot.mouseReport;
    if (length > 0) {
        // A receiver's other reports (consumer keys under another report ID)
        // may share the mouse's interface.
        if (slot.mouseReportProtocol) {
            usb_consumer_shared_report(state, slot.slotId, slot.mouseInterface, report, length);
        }
        static constexpr hid::MouseLayout kBootLayout = hid::bootMouseLayout();
        const hid::MouseLayout& layout = slot.mouseReportProtocol ? slot.mouseLayout : kBootLayout;
        const hid::MouseReport r = hid::decodeMouse(layout, report, length);
        if (!r.spoken) {
            if (!slot.mouseOtherIdLogged) {
                slot.mouseOtherIdLogged = true;
                log_str("[usb:mouse] slot=");
                log_dec(slot.slotId);
                log_str(" first report of another ID: ");
                log_dec(report[0]);
                log_str(", ");
                log_dec(length);
                log_str(" bytes (not the mouse's, logged once)\n");
            }
        } else {
            if (r.wheel != 0 && !slot.mouseWheelLogged) {
                slot.mouseWheelLogged = true;
                log_str("[usb:mouse] slot=");
                log_dec(slot.slotId);
                log_str(" first wheel report: ");
                log_str(r.wheel > 0 ? "+" : "-");
                log_dec(static_cast<uint64_t>(r.wheel > 0 ? r.wheel : -static_cast<int64_t>(r.wheel)));
                log_str(slot.mouseReportProtocol ? " (report protocol, logged once)\n" : " (boot protocol, logged once)\n");
            }
            // Every report: one with no motion may still release a button.
            if (Keyboard::get().injectPointerDelta(r.buttons, r.x, r.y, r.wheel, "[usb:mouse]")) {
                g_inputActivity = true;
            }
        }
    }

    submit_mouse_transfer(state, slot);
}

bool send_hid_set_protocol(XHCIControllerState& state, XHCISlotState& slot, uint16_t protocol) {
    UsbSetupPacket setup = {};
    setup.requestType = 0x21;
    setup.request = USB_REQUEST_SET_PROTOCOL;
    setup.value = protocol;   // 0 boot, 1 report
    setup.index = slot.mouseInterface;
    setup.length = 0;
    return xhci_control_transfer(state, slot, setup, nullptr, 0);
}

void log_mouse_field(const char* name, const hid::MouseField& f, bool bitsWord) {
    log_str(name);
    log_str(" ");
    log_dec(f.bitSize);
    log_str(bitsWord ? " bits at " : " at ");
    log_dec(f.bitOffset);
    if (!f.isSigned) {
        log_str(" unsigned");
    }
}

// "[usb:mouse] slot=1 if=0 report protocol: buttons 3 at bit 0, x 8 bits at
// 8, y 8 at 16, wheel 8 at 24, no report ID" (offsets in bits after the ID).
void log_mouse_layout(const XHCISlotState& slot, const hid::MouseLayout& l, const char* how) {
    log_str("[usb:mouse] slot=");
    log_dec(slot.slotId);
    log_str(" if=");
    log_dec(slot.mouseInterface);
    log_str(" ");
    log_str(how);
    log_str(": buttons ");
    log_dec(l.buttonCount);
    if (l.buttonCount > 0 && l.buttons[0].bitSize) {
        log_str(" at bit ");
        log_dec(l.buttons[0].bitOffset);
    }
    log_str(", ");
    log_mouse_field("x", l.x, true);
    log_str(", ");
    log_mouse_field("y", l.y, false);
    log_str(", ");
    if (l.wheel.bitSize) {
        log_mouse_field("wheel", l.wheel, false);
    } else {
        log_str("no wheel");
    }
    if (l.pan.bitSize) {
        log_str(", ");
        log_mouse_field("pan", l.pan, false);
    }
    if (l.usesReportIds) {
        log_str(", report ID ");
        log_dec(l.reportId);
    } else {
        log_str(", no report ID");
    }
    log_str(" (");
    log_dec((l.reportBits + 7) / 8 + (l.usesReportIds ? 1 : 0));
    log_str(" bytes)\n");
}

// Report protocol when the report descriptor has a usable mouse report (the
// device's default after reset; SET_PROTOCOL(1) makes sure, in case the
// firmware left it in boot protocol), else boot protocol. A device that
// refuses SET_PROTOCOL(1) is asked for boot protocol; one that refuses both
// stays in the report protocol it came up in.
bool send_hid_mouse_boot_requests(XHCIControllerState& state, XHCISlotState& slot, const hid::MouseLayout* layout) {
    slot.mouseReportProtocol = false;
    if (layout) {
        slot.mouseLayout = *layout;
        if (send_hid_set_protocol(state, slot, 1)) {
            slot.mouseReportProtocol = true;
            log_mouse_layout(slot, *layout, "report protocol");
        } else if (send_hid_set_protocol(state, slot, 0)) {
            log_str("[usb:mouse] set report protocol failed; boot protocol\n");
        } else {
            slot.mouseReportProtocol = true;
            log_mouse_layout(slot, *layout, "report protocol (SET_PROTOCOL refused)");
        }
    } else if (!send_hid_set_protocol(state, slot, 0)) {
        log_str("[usb:mouse] set boot protocol failed\n");
    }
    if (!slot.mouseReportProtocol) {
        static constexpr hid::MouseLayout kBootLayout = hid::bootMouseLayout();
        log_mouse_layout(slot, kBootLayout, "boot protocol");
    }

    UsbSetupPacket setup = {};
    setup.requestType = 0x21;
    setup.request = USB_REQUEST_SET_IDLE;
    setup.value = 0;
    setup.index = slot.mouseInterface;
    setup.length = 0;
    if (!xhci_control_transfer(state, slot, setup, nullptr, 0)) {
        log_str("[usb:mouse] set idle failed\n");
    }

    return true;
}

bool configure_mouse_endpoint(
    XHCIControllerState& state,
    XHCISlotState& slot,
    uint8_t interfaceNumber,
    uint8_t endpointAddress,
    uint16_t maxPacket,
    uint8_t interval,
    const hid::MouseLayout* layout
) {
    const uint8_t dci = endpoint_dci(endpointAddress);
    if (dci == 0 || dci >= 32) {
        return false;
    }

    slot.mouseDci = dci;
    slot.mouseInterface = interfaceNumber;
    // Report-protocol mice (gaming ones, receivers) send more than the boot
    // report's 3-4 bytes; a full-speed interrupt packet is at most 64.
    const uint16_t packet = static_cast<uint16_t>((maxPacket & 0x7FF) ? (maxPacket & 0x7FF) : 3);
    slot.mouseMaxPacket = static_cast<uint8_t>(packet < 3 ? 3 : packet > 64 ? 64 : packet);
    if (interval == 0) {
        interval = 10;
    }

    slot.mouseRingPages = pages_for_bytes(XHCI_TRANSFER_RING_TRBS * sizeof(XHCITransferRequestBlock));
    slot.mouseReportPages = pages_for_bytes(slot.mouseMaxPacket);
    slot.mouseRing = reinterpret_cast<XHCITransferRequestBlock*>(alloc_dma_pages(slot.mouseRingPages, slot.mouseRingPhys));
    slot.mouseReport = reinterpret_cast<uint8_t*>(alloc_dma_pages(slot.mouseReportPages, slot.mouseReportPhys));
    if (!slot.mouseRing || !slot.mouseReport) {
        log_str("[usb:mouse] interrupt ring allocation failed\n");
        return false;
    }
    setup_mouse_ring(slot);

    memset(slot.inputContext, 0, slot.inputContextPages * PMM::PAGE_SIZE);
    auto* control = input_control_context(state, slot);
    control[1] = (1U << 0) | (1U << dci);

    populate_slot_context(state, slot, max_endpoint_context_dci(slot, dci));

    auto* endpoint = input_endpoint_context(state, slot, dci);
    memset(endpoint, 0, state.contextSize);
    endpoint[0] = static_cast<uint32_t>(xhci_interrupt_interval(slot.speedId, interval)) << 16;
    endpoint[1] = (3U << 1) |
        (static_cast<uint32_t>(XHCI_ENDPOINT_TYPE_INTERRUPT_IN) << 3) |
        (static_cast<uint32_t>(slot.mouseMaxPacket) << 16);
    endpoint[2] = static_cast<uint32_t>(slot.mouseRingPhys | 1U);
    endpoint[3] = static_cast<uint32_t>(slot.mouseRingPhys >> 32);
    endpoint[4] = slot.mouseMaxPacket;

    if (!command_configure_endpoint(state, slot.slotId, slot.inputContextPhys, false)) {
        log_str("[usb:mouse] configure endpoint failed\n");
        return false;
    }

    send_hid_mouse_boot_requests(state, slot, layout);

    slot.mouseReady = true;
    log_str("[usb:mouse] ready slot=");
    log_dec(slot.slotId);
    log_str(" if=");
    log_dec(slot.mouseInterface);
    log_str(" dci=");
    log_dec(slot.mouseDci);
    log_str(" max=");
    log_dec(slot.mouseMaxPacket);
    log_str("\n");
    submit_mouse_transfer(state, slot);
    return true;
}

void setup_ep0_context(XHCIControllerState& state, XHCISlotState& slot) {
    auto* ep0 = input_endpoint_context(state, slot, 1);
    memset(ep0, 0, state.contextSize);
    ep0[1] = (3U << 1) |
        (static_cast<uint32_t>(XHCI_ENDPOINT_TYPE_CONTROL) << 3) |
        (static_cast<uint32_t>(slot.ep0MaxPacket) << 16);
    ep0[2] = static_cast<uint32_t>(slot.ep0RingPhys | 1U);
    ep0[3] = static_cast<uint32_t>(slot.ep0RingPhys >> 32);
    ep0[4] = ep0_average_trb_length(slot.ep0MaxPacket);
}

void setup_address_input_context(XHCIControllerState& state, XHCISlotState& slot) {
    memset(slot.inputContext, 0, slot.inputContextPages * PMM::PAGE_SIZE);

    auto* control = input_control_context(state, slot);
    control[1] = (1U << 0) | (1U << 1);

    populate_slot_context(state, slot, 1);

    setup_ep0_context(state, slot);
}

void setup_evaluate_ep0_context(XHCIControllerState& state, XHCISlotState& slot) {
    memset(slot.inputContext, 0, slot.inputContextPages * PMM::PAGE_SIZE);
    auto* control = input_control_context(state, slot);
    control[1] = 1U << 1;
    setup_ep0_context(state, slot);
}

void setup_ep0_ring(XHCISlotState& slot) {
    memset(slot.ep0Ring, 0, slot.ep0RingPages * PMM::PAGE_SIZE);
    slot.ep0Enqueue = 0;
    slot.ep0Cycle = true;

    auto& link = slot.ep0Ring[XHCI_TRANSFER_RING_TRBS - 1];
    link.parameter = slot.ep0RingPhys;
    link.status = 0;
    link.control = (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) |
        XHCI_LINK_TOGGLE_CYCLE |
        XHCI_TRB_CYCLE;
}

bool allocate_slot_resources(
    XHCIControllerState& state,
    XHCISlotState& slot,
    uint8_t slotId,
    const XHCIEnumerationTarget& target
) {
    usb_consumer_slot_reset(state, slotId);   // a stale one from an earlier device
    slot = {};
    slot.allocated = true;
    slot.slotId = slotId;
    slot.portId = target.portId;
    slot.rootPortId = target.rootPortId ? target.rootPortId : target.portId;
    slot.speedId = target.speedId;
    slot.routeDepth = target.routeDepth;
    slot.ttHubSlotId = target.ttHubSlotId;
    slot.ttPortId = target.ttPortId;
    slot.ttThinkTime = target.ttThinkTime;
    slot.routeString = target.routeString;
    slot.ep0MaxPacket = default_ep0_max_packet(target.speedId);
    slot.inputContextPages = pages_for_bytes(static_cast<uint64_t>(state.contextSize) * 33);
    slot.outputContextPages = pages_for_bytes(static_cast<uint64_t>(state.contextSize) * 32);
    slot.ep0RingPages = pages_for_bytes(XHCI_TRANSFER_RING_TRBS * sizeof(XHCITransferRequestBlock));

    slot.inputContext = reinterpret_cast<uint8_t*>(alloc_dma_pages(slot.inputContextPages, slot.inputContextPhys));
    slot.outputContext = reinterpret_cast<uint8_t*>(alloc_dma_pages(slot.outputContextPages, slot.outputContextPhys));
    slot.ep0Ring = reinterpret_cast<XHCITransferRequestBlock*>(alloc_dma_pages(slot.ep0RingPages, slot.ep0RingPhys));
    if (!slot.inputContext || !slot.outputContext || !slot.ep0Ring) {
        log_str("[usb:xhci] slot resource allocation failed\n");
        return false;
    }

    setup_ep0_ring(slot);
    state.dcbaa[slotId] = slot.outputContextPhys;
    return true;
}

uint64_t ep0_trb_phys(const XHCISlotState& slot, uint32_t index) {
    return slot.ep0RingPhys + static_cast<uint64_t>(index) * sizeof(XHCITransferRequestBlock);
}

void advance_ep0_ring(XHCISlotState& slot) {
    if (slot.ep0Enqueue + 1 >= XHCI_TRANSFER_RING_TRBS - 1) {
        auto& link = slot.ep0Ring[XHCI_TRANSFER_RING_TRBS - 1];
        link.parameter = slot.ep0RingPhys;
        link.status = 0;
        link.control = (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) |
            XHCI_LINK_TOGGLE_CYCLE |
            (slot.ep0Cycle ? XHCI_TRB_CYCLE : 0);
        slot.ep0Enqueue = 0;
        slot.ep0Cycle = !slot.ep0Cycle;
        return;
    }

    ++slot.ep0Enqueue;
}

uint64_t enqueue_ep0_trb(XHCISlotState& slot, XHCITransferRequestBlock trb) {
    const uint32_t index = slot.ep0Enqueue;
    trb.control = (trb.control & ~XHCI_TRB_CYCLE) | (slot.ep0Cycle ? XHCI_TRB_CYCLE : 0);
    slot.ep0Ring[index] = trb;
    advance_ep0_ring(slot);
    return ep0_trb_phys(slot, index);
}

bool wait_transfer(XHCIControllerState& state, XHCISlotState& slot, uint64_t timeoutMs) {
    const uint64_t start = time_get_uptime_ms();
    for (;;) {
        handle_controller_interrupt(state);
        if (slot.transferCompleted) {
            return slot.lastTransferCompletionCode == XHCI_COMPLETION_SUCCESS ||
                slot.lastTransferCompletionCode == 13;
        }
        if (time_get_uptime_ms() - start >= timeoutMs) {
            break;
        }
        TLB::pollPending();   // interrupts are off: a shootdown may wait for us
        io_wait();
    }

    log_str("[usb:xhci] transfer timeout after ");
    log_dec(timeoutMs);
    log_str(" ms slot=");
    log_dec(slot.slotId);
    log_str(" trb=");
    log_hex(slot.pendingTransferPhys);
    log_str("\n");
    slot.transferPending = false;
    return false;
}

// A failed control transfer leaves ep0 unusable: an error (a STALL, which a
// device sends for a request it does not support, included) halts it, and
// after a timeout the xHC may still be working on its TRBs. Every later
// request then timed out too (the PC's keyboard STALLs SET_PROTOCOL, and
// SET_IDLE and each lights SET_REPORT after it waited seconds for nothing).
// As Linux's xhci does for a halted endpoint (xhci_handle_halted_endpoint):
// Reset Endpoint (or Stop Endpoint when it was not halted), then Set TR
// Dequeue Pointer past what was queued, so the next request starts clean.
void recover_ep0(XHCIControllerState& state, XHCISlotState& slot, bool halted) {
    constexpr uint8_t kEp0 = 1;
    bool stopped = halted ? command_reset_endpoint(state, slot.slotId, kEp0, false)
                          : command_stop_endpoint(state, slot.slotId, kEp0, false);
    if (!stopped) {
        // Its state was not what the failure suggested: try the other one.
        stopped = halted ? command_stop_endpoint(state, slot.slotId, kEp0, false)
                         : command_reset_endpoint(state, slot.slotId, kEp0, false);
    }
    const bool moved = command_set_tr_dequeue(state, slot.slotId, kEp0, ep0_trb_phys(slot, slot.ep0Enqueue),
                                              slot.ep0Cycle);
    log_str("[usb:xhci] ep0 of slot ");
    log_dec(slot.slotId);
    log_str(stopped && moved ? " recovered after the failure\n" : " could not be recovered\n");
}

bool xhci_control_transfer(
    XHCIControllerState& state,
    XHCISlotState& slot,
    const UsbSetupPacket& setup,
    void* data,
    uint16_t length,
    uint64_t timeoutMs,
    uint32_t* actual
) {
    if (!slot.ep0Ring || length > XHCI_MAX_CONTROL_TRANSFER_BYTES) {
        return false;
    }

    uint64_t dataPhys = 0;
    void* dma = nullptr;
    uint32_t dmaPages = 0;
    const bool in = (setup.requestType & 0x80) != 0;
    if (length > 0) {
        dmaPages = pages_for_bytes(length);
        dma = alloc_dma_pages(dmaPages, dataPhys);
        if (!dma) {
            return false;
        }
        if (!in && data) {
            memcpy(dma, data, length);
        }
    }

    uint64_t setupParam = 0;
    memcpy(&setupParam, &setup, sizeof(setup));

    XHCITransferRequestBlock setupTrb = {};
    setupTrb.parameter = setupParam;
    setupTrb.status = 8;
    const uint32_t trt = length == 0 ? XHCI_TRB_SETUP_TRT_NO_DATA :
        (in ? XHCI_TRB_SETUP_TRT_IN : XHCI_TRB_SETUP_TRT_OUT);
    setupTrb.control = (XHCI_TRB_TYPE_SETUP_STAGE << XHCI_TRB_TYPE_SHIFT) |
        XHCI_TRB_IDT |
        (trt << XHCI_TRB_SETUP_TRT_SHIFT);
    enqueue_ep0_trb(slot, setupTrb);

    if (length > 0) {
        XHCITransferRequestBlock dataTrb = {};
        dataTrb.parameter = dataPhys;
        dataTrb.status = length;
        dataTrb.control = (XHCI_TRB_TYPE_DATA_STAGE << XHCI_TRB_TYPE_SHIFT) |
            (in ? XHCI_TRB_DATA_DIR_IN : 0) | (actual && in ? XHCI_TRB_ISP : 0);
        slot.pendingDataPhys = enqueue_ep0_trb(slot, dataTrb);
    } else {
        slot.pendingDataPhys = 0;
    }
    if (!actual) {
        slot.pendingDataPhys = 0;
    }
    slot.lastDataResidual = 0;

    XHCITransferRequestBlock statusTrb = {};
    statusTrb.status = 0;
    statusTrb.control = (XHCI_TRB_TYPE_STATUS_STAGE << XHCI_TRB_TYPE_SHIFT) |
        XHCI_TRB_IOC |
        (!in ? XHCI_TRB_STATUS_DIR_IN : 0);
    const uint64_t statusTrbPhys = enqueue_ep0_trb(slot, statusTrb);

    slot.pendingTransferPhys = statusTrbPhys;
    slot.transferPending = true;
    slot.transferCompleted = false;
    slot.lastTransferCompletionCode = 0;
    asm volatile("" ::: "memory");
    mmio_write32(state.doorbellBase, slot.slotId * 4, 1);

    const bool ok = wait_transfer(state, slot, timeoutMs);
    slot.pendingDataPhys = 0;
    if (actual) {
        *actual = ok ? (slot.lastDataResidual <= length ? length - slot.lastDataResidual : 0) : 0;
    }
    if (ok && in && data && length > 0) {
        memcpy(data, dma, length);
    }
    if (dma && dmaPages) {
        PMM::FreeFrames(dataPhys, dmaPages);
    }
    if (!ok) {
        log_str("[usb:xhci] control failed slot=");
        log_dec(slot.slotId);
        log_str(" cc=");
        log_dec(slot.lastTransferCompletionCode);
        log_str("(");
        log_str(completion_code_name(slot.lastTransferCompletionCode));
        log_str(")\n");
        recover_ep0(state, slot, slot.lastTransferCompletionCode != 0);
    }
    return ok;
}

// The lock lights: a SET_REPORT (output) whenever the keyboard core's differ
// from what this keyboard shows. From the tick's poll, never from event
// handling: the control transfer drains the event ring while it waits.
void sync_keyboard_leds(XHCIControllerState& state, XHCISlotState& slot) {
    const uint8_t leds = Keyboard::get().lockLeds();
    if (!slot.keyboardReady || slot.keyboardLedFailures >= 3 ||
        (slot.keyboardLedsKnown && slot.keyboardLeds == leds)) {
        return;
    }
    // With report IDs the report starts with its ID.
    const uint8_t reportId = slot.keyboardLayout.valid ? slot.keyboardLayout.reportId : 0;
    uint8_t report[2] = {reportId, leds};
    UsbSetupPacket setup = {};
    setup.requestType = 0x21;
    setup.request = USB_REQUEST_SET_REPORT;
    setup.value = static_cast<uint16_t>(0x0200 | reportId);   // output report
    setup.index = slot.keyboardInterface;
    setup.length = reportId != 0 ? 2 : 1;
    if (xhci_control_transfer(state, slot, setup, reportId != 0 ? report : report + 1, setup.length,
                              kLedTransferTimeoutMs)) {
        slot.keyboardLedsKnown = true;
        slot.keyboardLeds = leds;
        slot.keyboardLedFailures = 0;
    } else if (++slot.keyboardLedFailures == 3) {
        log_str("[usb:kbd] keyboard does not take its lights\n");
    }
}

bool get_descriptor(XHCIControllerState& state, XHCISlotState& slot, uint8_t type, uint16_t length, void* out) {
    UsbSetupPacket setup = {};
    setup.requestType = 0x80;
    setup.request = USB_REQUEST_GET_DESCRIPTOR;
    setup.value = static_cast<uint16_t>(type << 8);
    setup.length = length;
    return xhci_control_transfer(state, slot, setup, out, length);
}

bool get_hid_report_descriptor(
    XHCIControllerState& state,
    XHCISlotState& slot,
    uint8_t interfaceNumber,
    uint16_t length,
    void* out
) {
    UsbSetupPacket setup = {};
    setup.requestType = 0x81;
    setup.request = USB_REQUEST_GET_DESCRIPTOR;
    setup.value = static_cast<uint16_t>(USB_DESCRIPTOR_HID_REPORT << 8);
    setup.index = interfaceNumber;
    setup.length = length;
    return xhci_control_transfer(state, slot, setup, out, length);
}

bool set_configuration(XHCIControllerState& state, XHCISlotState& slot, uint8_t configValue) {
    UsbSetupPacket setup = {};
    setup.requestType = 0x00;
    setup.request = USB_REQUEST_SET_CONFIGURATION;
    setup.value = configValue;
    setup.length = 0;
    return xhci_control_transfer(state, slot, setup, nullptr, 0);
}

bool hub_control_transfer(
    XHCIControllerState& state,
    XHCISlotState& hubSlot,
    uint8_t requestType,
    uint8_t request,
    uint16_t value,
    uint16_t index,
    void* data,
    uint16_t length
) {
    UsbSetupPacket setup = {};
    setup.requestType = requestType;
    setup.request = request;
    setup.value = value;
    setup.index = index;
    setup.length = length;
    return xhci_control_transfer(state, hubSlot, setup, data, length);
}

bool hub_get_descriptor(
    XHCIControllerState& state,
    XHCISlotState& hubSlot,
    uint8_t descriptorType,
    void* out,
    uint16_t length
) {
    return hub_control_transfer(
        state,
        hubSlot,
        0xA0,
        USB_REQUEST_GET_DESCRIPTOR,
        static_cast<uint16_t>(descriptorType << 8),
        0,
        out,
        length
    );
}

bool hub_get_port_status(XHCIControllerState& state, XHCISlotState& hubSlot, uint8_t port, uint32_t& status) {
    uint8_t bytes[4];
    memset(bytes, 0, sizeof(bytes));
    if (!hub_control_transfer(state, hubSlot, 0xA3, USB_REQUEST_GET_STATUS, 0, port, bytes, sizeof(bytes))) {
        return false;
    }
    status = static_cast<uint32_t>(bytes[0]) |
        (static_cast<uint32_t>(bytes[1]) << 8) |
        (static_cast<uint32_t>(bytes[2]) << 16) |
        (static_cast<uint32_t>(bytes[3]) << 24);
    return true;
}

bool hub_set_port_feature(XHCIControllerState& state, XHCISlotState& hubSlot, uint8_t port, uint16_t feature) {
    return hub_control_transfer(state, hubSlot, 0x23, USB_REQUEST_SET_FEATURE, feature, port, nullptr, 0);
}

bool hub_clear_port_feature(XHCIControllerState& state, XHCISlotState& hubSlot, uint8_t port, uint16_t feature) {
    return hub_control_transfer(state, hubSlot, 0x23, USB_REQUEST_CLEAR_FEATURE, feature, port, nullptr, 0);
}

bool read_hub_descriptor(
    XHCIControllerState& state,
    XHCISlotState& hubSlot,
    uint8_t& portCount,
    uint16_t& characteristics,
    uint8_t& powerGoodDelay
) {
    uint8_t descriptor[64];
    memset(descriptor, 0, sizeof(descriptor));

    uint8_t descriptorType = USB_DESCRIPTOR_HUB;
    bool ok = hub_get_descriptor(state, hubSlot, descriptorType, descriptor, 8);
    if (!ok) {
        memset(descriptor, 0, sizeof(descriptor));
        descriptorType = USB_DESCRIPTOR_SUPERSPEED_HUB;
        ok = hub_get_descriptor(state, hubSlot, descriptorType, descriptor, 12);
    }
    if (!ok || descriptor[0] < 7) {
        log_str("[usb:hub] descriptor read failed slot=");
        log_dec(hubSlot.slotId);
        log_str("\n");
        return false;
    }

    uint16_t descriptorLength = descriptor[0];
    if (descriptorLength > sizeof(descriptor)) {
        descriptorLength = sizeof(descriptor);
    }
    if (descriptorLength > 12) {
        memset(descriptor, 0, sizeof(descriptor));
        if (!hub_get_descriptor(state, hubSlot, descriptorType, descriptor, descriptorLength)) {
            log_str("[usb:hub] full descriptor read failed slot=");
            log_dec(hubSlot.slotId);
            log_str("\n");
            return false;
        }
    }

    portCount = descriptor[2];
    characteristics = static_cast<uint16_t>(descriptor[3] | (descriptor[4] << 8));
    powerGoodDelay = descriptor[5];
    return portCount != 0;
}

void clear_hub_port_changes(XHCIControllerState& state, XHCISlotState& hubSlot, uint8_t port, uint32_t status) {
    if (status & USB_HUB_PORT_CONNECTION_CHANGE) {
        hub_clear_port_feature(state, hubSlot, port, USB_HUB_FEATURE_C_PORT_CONNECTION);
    }
    if (status & USB_HUB_PORT_ENABLE_CHANGE) {
        hub_clear_port_feature(state, hubSlot, port, USB_HUB_FEATURE_C_PORT_ENABLE);
    }
    if (status & USB_HUB_PORT_OVER_CURRENT_CHANGE) {
        hub_clear_port_feature(state, hubSlot, port, USB_HUB_FEATURE_C_PORT_OVER_CURRENT);
    }
    if (status & USB_HUB_PORT_RESET_CHANGE) {
        hub_clear_port_feature(state, hubSlot, port, USB_HUB_FEATURE_C_PORT_RESET);
    }
}

bool update_hub_slot_context(
    XHCIControllerState& state,
    XHCISlotState& hubSlot,
    uint8_t portCount,
    uint16_t characteristics
) {
    hubSlot.hubPortCount = portCount;
    hubSlot.ttThinkTime = static_cast<uint8_t>((characteristics >> 5) & 0x3);

    memset(hubSlot.inputContext, 0, hubSlot.inputContextPages * PMM::PAGE_SIZE);
    auto* control = input_control_context(state, hubSlot);
    control[1] = 1U << 0;
    populate_slot_context(state, hubSlot, max_endpoint_context_dci(hubSlot, 1));

    if (!command_evaluate_context(state, hubSlot.slotId, hubSlot.inputContextPhys)) {
        log_str("[usb:hub] evaluate context failed slot=");
        log_dec(hubSlot.slotId);
        log_str("\n");
        return false;
    }
    return true;
}

uint8_t hub_child_speed_id(const XHCISlotState& hubSlot, uint32_t portStatus) {
    if (hubSlot.speedId >= 4) {
        return hubSlot.speedId;
    }
    if (portStatus & USB_HUB_PORT_LOW_SPEED) {
        return 2;
    }
    if (portStatus & USB_HUB_PORT_HIGH_SPEED) {
        return 3;
    }
    return 1;
}

bool reset_hub_port(XHCIControllerState& state, XHCISlotState& hubSlot, uint8_t port, uint32_t& status) {
    if (!hub_set_port_feature(state, hubSlot, port, USB_HUB_FEATURE_PORT_RESET)) {
        log_str("[usb:hub] port reset request failed slot=");
        log_dec(hubSlot.slotId);
        log_str(" port=");
        log_dec(port);
        log_str("\n");
        return false;
    }

    for (uint32_t i = 0; i < XHCI_PORT_RESET_TIMEOUT; ++i) {
        handle_controller_interrupt(state);
        if (!hub_get_port_status(state, hubSlot, port, status)) {
            return false;
        }
        if ((status & USB_HUB_PORT_CONNECTION) == 0) {
            return false;
        }
        if ((status & USB_HUB_PORT_RESET_CHANGE) || ((status & USB_HUB_PORT_RESET) == 0 && (status & USB_HUB_PORT_ENABLE))) {
            clear_hub_port_changes(state, hubSlot, port, status);
            hub_get_port_status(state, hubSlot, port, status);
            return (status & USB_HUB_PORT_CONNECTION) && (status & USB_HUB_PORT_ENABLE);
        }
        io_wait();
    }

    log_str("[usb:hub] port reset timeout slot=");
    log_dec(hubSlot.slotId);
    log_str(" port=");
    log_dec(port);
    log_str(" status=");
    log_hex(status);
    log_str("\n");
    return false;
}

XHCIEnumerationTarget make_child_target(const XHCISlotState& hubSlot, uint8_t hubPort, uint8_t speedId) {
    XHCIEnumerationTarget target = {};
    target.portId = hubSlot.rootPortId;
    target.rootPortId = hubSlot.rootPortId;
    target.speedId = speedId;
    target.routeDepth = static_cast<uint8_t>(hubSlot.routeDepth + 1);
    target.routeString = hubSlot.routeString |
        (static_cast<uint32_t>(hubPort & 0x0F) << (hubSlot.routeDepth * 4));

    if (speedId <= 2) {
        if (hubSlot.speedId == 3) {
            target.ttHubSlotId = hubSlot.slotId;
            target.ttPortId = hubPort;
            target.ttThinkTime = hubSlot.ttThinkTime;
        } else {
            target.ttHubSlotId = hubSlot.ttHubSlotId;
            target.ttPortId = hubSlot.ttPortId;
            target.ttThinkTime = hubSlot.ttThinkTime;
        }
    }
    return target;
}

bool enumerate_hub(XHCIControllerState& state, XHCISlotState& hubSlot) {
    if (hubSlot.routeDepth >= XHCI_MAX_HUB_DEPTH) {
        log_str("[usb:hub] max depth reached slot=");
        log_dec(hubSlot.slotId);
        log_str("\n");
        return false;
    }

    uint8_t portCount = 0;
    uint16_t characteristics = 0;
    uint8_t powerGoodDelay = 0;
    if (!read_hub_descriptor(state, hubSlot, portCount, characteristics, powerGoodDelay)) {
        return false;
    }

    log_str("[usb:hub] slot=");
    log_dec(hubSlot.slotId);
    log_str(" ports=");
    log_dec(portCount);
    log_str(" route=");
    log_hex(hubSlot.routeString);
    log_str(" root=");
    log_dec(hubSlot.rootPortId);
    log_str("\n");

    update_hub_slot_context(state, hubSlot, portCount, characteristics);

    uint8_t portsToScan = portCount;
    if (portsToScan > XHCI_MAX_HUB_PORTS) {
        portsToScan = XHCI_MAX_HUB_PORTS;
    }

    for (uint8_t port = 1; port <= portsToScan; ++port) {
        hub_set_port_feature(state, hubSlot, port, USB_HUB_FEATURE_PORT_POWER);
    }

    spin_delay(static_cast<uint32_t>(powerGoodDelay ? powerGoodDelay : 50) * 10000);

    bool foundChild = false;
    for (uint8_t port = 1; port <= portsToScan; ++port) {
        uint32_t status = 0;
        if (!hub_get_port_status(state, hubSlot, port, status)) {
            continue;
        }
        clear_hub_port_changes(state, hubSlot, port, status);

        log_str("[usb:hub] slot=");
        log_dec(hubSlot.slotId);
        log_str(" port=");
        log_dec(port);
        log_str(" status=");
        log_hex(status);
        log_str("\n");

        if ((status & USB_HUB_PORT_CONNECTION) == 0) {
            continue;
        }
        if (!reset_hub_port(state, hubSlot, port, status)) {
            continue;
        }

        const uint8_t speedId = hub_child_speed_id(hubSlot, status);
        XHCIEnumerationTarget child = make_child_target(hubSlot, port, speedId);
        log_str("[usb:hub] enumerate child hub-slot=");
        log_dec(hubSlot.slotId);
        log_str(" port=");
        log_dec(port);
        log_str(" speed=");
        log_dec(speedId);
        log_str(" route=");
        log_hex(child.routeString);
        log_str("\n");

        if (enumerate_device(state, child)) {
            foundChild = true;
        }
    }

    return foundChild;
}

// ---------------------------------------------------------------------------
// USB Ethernet: CDC-ECM (the class QEMU's usb-net, many RTL8153 adapters, and
// docks offer). One adapter, on whichever controller finds it first. Each
// Ethernet frame is one bulk transfer (a zero-length packet ends a frame that
// fills its last packet); the notification endpoint reports the cable.
// src/drivers/net/usb_net.cpp is the NetDevice over it; the stack polls it on
// every tick, since the xHCI interrupt handler must not wake anyone.
// ---------------------------------------------------------------------------

constexpr uint8_t USB_DESCRIPTOR_STRING = 0x03;
constexpr uint8_t USB_DESCRIPTOR_CS_INTERFACE = 0x24;
constexpr uint8_t USB_CLASS_COMM = 0x02;
constexpr uint8_t USB_CLASS_CDC_DATA = 0x0A;
constexpr uint8_t USB_CDC_SUBCLASS_ETHERNET = 0x06;
constexpr uint8_t USB_CDC_UNION_TYPE = 0x06;
constexpr uint8_t USB_CDC_ETHERNET_TYPE = 0x0F;
constexpr uint8_t USB_CDC_NOTIFY_NETWORK_CONNECTION = 0x00;
constexpr uint8_t USB_CDC_SET_ETHERNET_PACKET_FILTER = 0x43;
constexpr uint16_t USB_CDC_PACKET_TYPE_ALL_MULTICAST = 1 << 1;
constexpr uint16_t USB_CDC_PACKET_TYPE_DIRECTED = 1 << 2;
constexpr uint16_t USB_CDC_PACKET_TYPE_BROADCAST = 1 << 3;
constexpr uint8_t USB_REQUEST_SET_INTERFACE = 0x0B;
constexpr uint8_t USB_ENDPOINT_TYPE_BULK = 0x02;
constexpr uint8_t XHCI_ENDPOINT_TYPE_BULK_OUT = 2;
constexpr uint8_t XHCI_ENDPOINT_TYPE_BULK_IN = 6;
constexpr uint32_t XHCI_COMPLETION_SHORT_PACKET = 13;
constexpr uint32_t XHCI_COMPLETION_STOPPED = 26;
constexpr uint32_t XHCI_COMPLETION_STOPPED_LENGTH_INVALID = 27;
constexpr uint32_t XHCI_TRANSFER_EVENT_LENGTH_MASK = 0xFFFFFF;

constexpr uint32_t USBNET_RX_BUFFERS = 32;
constexpr uint32_t USBNET_TX_BUFFERS = 64;
constexpr uint32_t USBNET_BUFFER_BYTES = 2048;
constexpr uint32_t USBNET_NOTIFY_BYTES = 16;

// A transfer ring of the 256-TRB kind every endpoint here uses, a link TRB in
// its last entry.
struct XHCIRing {
    XHCITransferRequestBlock* trbs;
    uint64_t phys;
    uint32_t enqueue;
    bool cycle;
};

bool ring_allocate(XHCIRing& ring) {
    ring.trbs = reinterpret_cast<XHCITransferRequestBlock*>(
        alloc_dma_pages(pages_for_bytes(XHCI_TRANSFER_RING_TRBS * sizeof(XHCITransferRequestBlock)), ring.phys));
    ring.enqueue = 0;
    ring.cycle = true;
    if (!ring.trbs) {
        return false;
    }
    auto& link = ring.trbs[XHCI_TRANSFER_RING_TRBS - 1];
    link.parameter = ring.phys;
    link.status = 0;
    link.control = (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) | XHCI_LINK_TOGGLE_CYCLE;
    return true;
}

uint64_t ring_trb_phys(const XHCIRing& ring, uint32_t index) {
    return ring.phys + static_cast<uint64_t>(index) * sizeof(XHCITransferRequestBlock);
}

// Writes the TRB with the producer's cycle bit and returns its index.
uint32_t ring_enqueue(XHCIRing& ring, XHCITransferRequestBlock trb) {
    const uint32_t index = ring.enqueue;
    trb.control = (trb.control & ~XHCI_TRB_CYCLE) | (ring.cycle ? XHCI_TRB_CYCLE : 0);
    ring.trbs[index] = trb;
    if (index + 1 >= XHCI_TRANSFER_RING_TRBS - 1) {
        auto& link = ring.trbs[XHCI_TRANSFER_RING_TRBS - 1];
        link.parameter = ring.phys;
        link.status = 0;
        asm volatile("" ::: "memory");
        link.control = (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) | XHCI_LINK_TOGGLE_CYCLE |
            (ring.cycle ? XHCI_TRB_CYCLE : 0);
        ring.enqueue = 0;
        ring.cycle = !ring.cycle;
    } else {
        ring.enqueue = index + 1;
    }
    return index;
}

// The TRB index an event points at, or UINT32_MAX when it is not this ring's.
uint32_t ring_index_of(const XHCIRing& ring, uint64_t trbPhys) {
    if (trbPhys < ring.phys) {
        return UINT32_MAX;
    }
    const uint64_t index = (trbPhys - ring.phys) / sizeof(XHCITransferRequestBlock);
    return index < XHCI_TRANSFER_RING_TRBS - 1 ? static_cast<uint32_t>(index) : UINT32_MAX;
}

// ---------------------------------------------------------------------------
// Consumer Control: the media keys of USB keyboards (Mute, Volume Up/Down,
// play/pause, ..., and whatever a keyboard's firmware makes of Fn+key), of
// headsets' buttons and media remotes. A boot keyboard's own reports cannot
// carry them, so they come on a HID interface of their own (most keyboards'
// second one) or, on a keyboard without a boot interface, under a report ID
// of the keyboard's reports. Enumeration reads each such interface's report
// descriptor (hid::parseConsumerControl, include/drivers/hid/hid_report.hpp)
// and, for one with consumer fields, polls its interrupt-IN endpoint like
// the keyboard's, or reads the keyboard's own reports
// (usb_consumer_shared_report; a mouse's too). Each report is diffed against the keys
// held: Mute, Volume Increment and Volume Decrement go to Keyboard::keyChanged
// as KeyMute/KeyVolumeUp/KeyVolumeDown (repeat and the desktop follow from
// there), every other usage pressed is logged ("[usb:hid] ... consumer usage
// 0x00cd pressed", at most USB_CONSUMER_LOGS_PER_WINDOW lines per window), so
// a keyboard's log says what its keys send. Releases are not logged.
// Everything runs under the big kernel lock; the event path never issues
// commands, so an endpoint that halts (STALL) stays quiet until the device
// is enumerated again.
// ---------------------------------------------------------------------------

constexpr uint8_t USB_CONSUMER_MAX = 4;
constexpr uint8_t USB_CONSUMER_MAX_ERRORS = 8;
constexpr uint16_t USB_CONSUMER_MAX_PACKET = 1024;   // the report buffer is a page
constexpr uint64_t USB_CONSUMER_LOG_WINDOW_MS = 10000;
constexpr uint8_t USB_CONSUMER_LOGS_PER_WINDOW = 20;

struct UsbConsumerHeld {
    uint16_t usage;
    uint8_t reportId;
};

struct UsbConsumerControl {
    bool active;
    bool ownEndpoint;          // false: the reports come in the keyboard's (same interface)
    bool pending;
    XHCIControllerState* controller;
    uint8_t slotId;
    uint8_t rootPortId;
    uint8_t interfaceNumber;
    uint8_t dci;
    uint8_t errors;            // transfer errors in a row
    uint8_t heldCount;
    uint8_t mappedSeen;        // the mapped keys logged once each (bit per key)
    uint16_t maxPacket;
    uint64_t pendingPhys;
    XHCIRing ring;
    uint8_t* report;
    uint64_t reportPhys;
    UsbConsumerHeld held[hid::kMaxPressed];
    uint64_t logWindowMs;
    uint8_t logsInWindow;
    uint32_t logsDropped;
    hid::ConsumerLayout layout;
};

UsbConsumerControl g_usbConsumer[USB_CONSUMER_MAX] = {};

void log_hex4(uint16_t value) {
    static constexpr char digits[] = "0123456789abcdef";
    char text[7] = {'0', 'x', digits[(value >> 12) & 0xF], digits[(value >> 8) & 0xF], digits[(value >> 4) & 0xF],
                    digits[value & 0xF], 0};
    log_str(text);
}

const char* usb_consumer_key_name(uint16_t usage) {
    switch (usage) {
    case hid::kUsageMute: return "mute";
    case hid::kUsageVolumeIncrement: return "volume-up";
    case hid::kUsageVolumeDecrement: return "volume-down";
    default: return nullptr;
    }
}

// One line per press. A mapped key is logged the first time only (it shows
// the path works); an unmapped one every time, within the window's budget.
void usb_consumer_log_press(UsbConsumerControl& c, uint16_t usage) {
    const char* name = usb_consumer_key_name(usage);
    if (name) {
        const uint8_t bit = static_cast<uint8_t>(usage == hid::kUsageMute ? 1 : usage == hid::kUsageVolumeIncrement ? 2 : 4);
        if (c.mappedSeen & bit) {
            return;
        }
        c.mappedSeen |= bit;
    }
    const uint64_t now = time_get_uptime_ms();
    if (now - c.logWindowMs >= USB_CONSUMER_LOG_WINDOW_MS || now < c.logWindowMs) {
        c.logWindowMs = now;
        c.logsInWindow = 0;
    }
    if (c.logsInWindow >= USB_CONSUMER_LOGS_PER_WINDOW) {
        ++c.logsDropped;
        return;
    }
    ++c.logsInWindow;
    log_str("[usb:hid] slot=");
    log_dec(c.slotId);
    log_str(" if=");
    log_dec(c.interfaceNumber);
    log_str(" consumer usage ");
    log_hex4(usage);
    log_str(" pressed");
    if (name) {
        log_str(" (");
        log_str(name);
        log_str(" key, logged once)");
    }
    if (c.logsDropped) {
        log_str(" [");
        log_dec(c.logsDropped);
        log_str(" presses not logged before]");
        c.logsDropped = 0;
    }
    log_str("\n");
}

void usb_consumer_release_all(UsbConsumerControl& c) {
    for (uint8_t i = 0; i < c.heldCount; ++i) {
        const uint16_t key = hid::consumerKeyCode(c.held[i].usage);
        if (key != KeyNone) {
            Keyboard::get().keyChanged(key, false, "[usb:consumer]");
        }
    }
    c.heldCount = 0;
}

// One report against the keys held: releases first, then presses, only for
// the usages of this report's ID.
void usb_consumer_apply(UsbConsumerControl& c, const uint8_t* report, uint32_t length) {
    const hid::ConsumerPressed pressed = hid::decodeConsumerControl(c.layout, report, length);
    if (!pressed.spoken) {
        return;
    }
    auto inReport = [&pressed](uint16_t usage) {
        for (uint8_t i = 0; i < pressed.count; ++i) {
            if (pressed.usages[i] == usage) return true;
        }
        return false;
    };
    uint8_t kept = 0;
    for (uint8_t i = 0; i < c.heldCount; ++i) {
        const UsbConsumerHeld held = c.held[i];
        if (held.reportId != pressed.reportId || inReport(held.usage)) {
            c.held[kept++] = held;
            continue;
        }
        const uint16_t key = hid::consumerKeyCode(held.usage);
        if (key != KeyNone) {
            Keyboard::get().keyChanged(key, false, "[usb:consumer]");
            g_inputActivity = true;
        }
    }
    c.heldCount = kept;
    for (uint8_t i = 0; i < pressed.count; ++i) {
        const uint16_t usage = pressed.usages[i];
        bool held = false;
        for (uint8_t h = 0; h < c.heldCount && !held; ++h) {
            held = c.held[h].usage == usage;
        }
        if (held || c.heldCount >= hid::kMaxPressed) {
            continue;   // already down (perhaps from another report), or no room to track its release
        }
        c.held[c.heldCount++] = {usage, pressed.reportId};
        usb_consumer_log_press(c, usage);
        const uint16_t key = hid::consumerKeyCode(usage);
        if (key != KeyNone) {
            Keyboard::get().keyChanged(key, true, "[usb:consumer]");
            g_inputActivity = true;
        }
    }
}

void usb_consumer_submit(UsbConsumerControl& c) {
    if (!c.active || !c.ownEndpoint || c.pending || !c.report || !c.ring.trbs) {
        return;
    }
    memset(c.report, 0, c.maxPacket);
    XHCITransferRequestBlock trb = {};
    trb.parameter = c.reportPhys;
    trb.status = c.maxPacket;
    trb.control = (XHCI_TRB_TYPE_NORMAL << XHCI_TRB_TYPE_SHIFT) | XHCI_TRB_ISP | XHCI_TRB_IOC;
    c.pendingPhys = ring_trb_phys(c.ring, ring_enqueue(c.ring, trb));
    c.pending = true;
    asm volatile("" ::: "memory");
    mmio_write32(c.controller->doorbellBase, c.slotId * 4, c.dci);
}

bool usb_consumer_transfer_event(XHCIControllerState& state, uint8_t slotId, uint32_t endpointId,
                                 const XHCITransferRequestBlock& event, uint32_t code) {
    for (UsbConsumerControl& c : g_usbConsumer) {
        if (!c.active || !c.ownEndpoint || c.controller != &state || c.slotId != slotId || c.dci != endpointId) {
            continue;
        }
        if (!c.pending || event_trb_pointer(event) != c.pendingPhys) {
            return true;   // this endpoint's, but not the TRB in flight (a stop)
        }
        c.pending = false;
        if (code == XHCI_COMPLETION_SUCCESS || code == XHCI_COMPLETION_SHORT_PACKET) {
            const uint32_t residual = event.status & XHCI_TRANSFER_EVENT_LENGTH_MASK;
            c.errors = 0;
            usb_consumer_apply(c, c.report, residual < c.maxPacket ? c.maxPacket - residual : 0);
        } else {
            ++c.errors;
            log_str("[usb:hid] slot=");
            log_dec(slotId);
            log_str(" consumer control interrupt cc=");
            log_dec(code);
            log_str("(");
            log_str(completion_code_name(code));
            log_str(")");
            if (c.errors >= USB_CONSUMER_MAX_ERRORS) {
                // Do not keep a failing endpoint busy (and the log full).
                log_str(", giving up on it\n");
                usb_consumer_release_all(c);
                c.active = false;
                state.slots[slotId].consumerReady = false;
                return true;
            }
            log_str("\n");
        }
        usb_consumer_submit(c);
        return true;
    }
    return false;
}

// A report from a keyboard or mouse whose consumer fields share its
// interface (a receiver's mouse interface carries its keyboard's media keys).
void usb_consumer_shared_report(XHCIControllerState& state, uint8_t slotId, uint8_t interfaceNumber,
                                const uint8_t* report, uint32_t length) {
    for (UsbConsumerControl& c : g_usbConsumer) {
        if (c.active && !c.ownEndpoint && c.controller == &state && c.slotId == slotId &&
            c.interfaceNumber == interfaceNumber) {
            usb_consumer_apply(c, report, length);
        }
    }
}

void usb_consumer_slot_reset(XHCIControllerState& state, uint8_t slotId) {
    for (UsbConsumerControl& c : g_usbConsumer) {
        if (c.active && c.controller == &state && c.slotId == slotId) {
            usb_consumer_release_all(c);
            c.active = false;
            c.pending = false;
        }
    }
}

// The device is gone (or being enumerated again): keys it held are let go,
// or a volume key held while it was pulled out would repeat for good.
void usb_consumer_port_gone(XHCIControllerState& state, uint8_t rootPortId) {
    for (UsbConsumerControl& c : g_usbConsumer) {
        if (c.active && c.controller == &state && c.rootPortId == rootPortId) {
            usb_consumer_release_all(c);
            c.active = false;
            c.pending = false;
            state.slots[c.slotId].consumerReady = false;
        }
    }
}

// Where one of the mapped keys is, for the log.
void log_consumer_key_source(const hid::ConsumerLayout& layout, uint16_t usage) {
    log_str(usb_consumer_key_name(usage));
    for (uint8_t i = 0; i < layout.bitCount; ++i) {
        if (layout.bits[i].usage == usage) {
            log_str(" bit ");
            log_dec(layout.bits[i].bitOffset);
            log_str(" of report ");
            log_dec(layout.bits[i].reportId);
            return;
        }
    }
    log_str(hid::hasUsage(layout, usage) ? " in an array" : " absent");
}

void log_consumer_layout(const XHCISlotState& slot, uint8_t interfaceNumber, const hid::ConsumerLayout& layout) {
    log_str("[usb:hid] slot=");
    log_dec(slot.slotId);
    log_str(" if=");
    log_dec(interfaceNumber);
    log_str(" consumer control: ");
    log_consumer_key_source(layout, hid::kUsageMute);
    log_str(", ");
    log_consumer_key_source(layout, hid::kUsageVolumeIncrement);
    log_str(", ");
    log_consumer_key_source(layout, hid::kUsageVolumeDecrement);
    log_str("; ");
    log_dec(layout.bitCount);
    log_str(" button usages");
    for (uint8_t i = 0; i < layout.arrayCount; ++i) {
        const hid::ConsumerArray& a = layout.arrays[i];
        log_str(", array report ");
        log_dec(a.reportId);
        log_str(" ");
        log_dec(a.count);
        log_str("x");
        log_dec(a.size);
        log_str(" bits values ");
        log_dec(static_cast<uint64_t>(a.logicalMinimum < 0 ? 0 : a.logicalMinimum));
        log_str("..");
        log_dec(static_cast<uint64_t>(a.logicalMaximum < 0 ? 0 : a.logicalMaximum));
    }
    log_str(layout.usesReportIds ? "; report IDs\n" : "\n");
}

// Starts reading a Consumer Control interface: on its own interrupt-IN
// endpoint (configured as the keyboard's is, Max ESIT Payload included), or
// in the keyboard's reports (`shared`).
bool setup_usb_consumer(XHCIControllerState& state, XHCISlotState& slot, uint8_t interfaceNumber,
                        uint8_t endpointAddress, uint16_t maxPacket, uint8_t interval,
                        const hid::ConsumerLayout& layout, bool shared) {
    UsbConsumerControl* entry = nullptr;
    for (UsbConsumerControl& c : g_usbConsumer) {
        if (!c.active) {
            entry = &c;
            break;
        }
    }
    if (!entry) {
        log_str("[usb:hid] no room for another consumer control interface\n");
        return false;
    }
    UsbConsumerControl& c = *entry;
    // The ring and report pages of an earlier device are used again.
    XHCIRing ring = c.ring;
    uint8_t* report = c.report;
    const uint64_t reportPhys = c.reportPhys;
    c = {};
    c.ring = ring;
    c.report = report;
    c.reportPhys = reportPhys;
    c.controller = &state;
    c.slotId = slot.slotId;
    c.rootPortId = slot.rootPortId;
    c.interfaceNumber = interfaceNumber;
    c.ownEndpoint = !shared;
    c.layout = layout;
    log_consumer_layout(slot, interfaceNumber, layout);

    if (shared) {
        c.active = true;
        log_str("[usb:hid] slot=");
        log_dec(slot.slotId);
        log_str(" consumer control read from if=");
        log_dec(interfaceNumber);
        log_str("'s own reports (keyboard or mouse)\n");
        return true;
    }

    const uint8_t dci = endpoint_dci(endpointAddress);
    if (dci < 2 || dci >= 32) {
        return false;
    }
    c.dci = dci;
    c.maxPacket = static_cast<uint16_t>(maxPacket & 0x7FF);
    if (c.maxPacket == 0) c.maxPacket = 8;
    if (c.maxPacket > USB_CONSUMER_MAX_PACKET) c.maxPacket = USB_CONSUMER_MAX_PACKET;
    if (!c.ring.trbs) {
        if (!ring_allocate(c.ring)) {
            log_str("[usb:hid] consumer control ring allocation failed\n");
            return false;
        }
    } else {
        memset(c.ring.trbs, 0, XHCI_TRANSFER_RING_TRBS * sizeof(XHCITransferRequestBlock));
        c.ring.enqueue = 0;
        c.ring.cycle = true;
        auto& link = c.ring.trbs[XHCI_TRANSFER_RING_TRBS - 1];
        link.parameter = c.ring.phys;
        link.control = (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) | XHCI_LINK_TOGGLE_CYCLE;
    }
    if (!c.report) {
        c.report = reinterpret_cast<uint8_t*>(alloc_dma_pages(1, c.reportPhys));
        if (!c.report) {
            log_str("[usb:hid] consumer control report allocation failed\n");
            return false;
        }
    }

    memset(slot.inputContext, 0, slot.inputContextPages * PMM::PAGE_SIZE);
    auto* control = input_control_context(state, slot);
    control[1] = (1U << 0) | (1U << dci);
    populate_slot_context(state, slot, max_endpoint_context_dci(slot, dci));
    auto* endpoint = input_endpoint_context(state, slot, dci);
    memset(endpoint, 0, state.contextSize);
    endpoint[0] = static_cast<uint32_t>(xhci_interrupt_interval(slot.speedId, interval ? interval : 10)) << 16;
    endpoint[1] = (3U << 1) |
        (static_cast<uint32_t>(XHCI_ENDPOINT_TYPE_INTERRUPT_IN) << 3) |
        (static_cast<uint32_t>(c.maxPacket) << 16);
    endpoint[2] = static_cast<uint32_t>(c.ring.phys | 1U);
    endpoint[3] = static_cast<uint32_t>(c.ring.phys >> 32);
    endpoint[4] = c.maxPacket | (static_cast<uint32_t>(c.maxPacket) << 16);   // average TRB length, Max ESIT Payload
    if (!command_configure_endpoint(state, slot.slotId, slot.inputContextPhys, false)) {
        log_str("[usb:hid] consumer control configure endpoint failed\n");
        return false;
    }
    // No SET_IDLE: a consumer interface reports on change by default, and
    // the diff ignores repeats of the same report anyway.
    slot.consumerDci = dci;
    slot.consumerReady = true;
    c.active = true;
    log_str("[usb:hid] slot=");
    log_dec(slot.slotId);
    log_str(" consumer control ready dci=");
    log_dec(dci);
    log_str(" max=");
    log_dec(c.maxPacket);
    log_str("\n");
    usb_consumer_submit(c);
    return true;
}

struct UsbEcmFunction {
    uint8_t configValue;
    uint8_t controlInterface;
    uint8_t dataInterface;
    uint8_t dataAlternate;
    uint8_t inAddress;
    uint8_t outAddress;
    uint16_t inMaxPacket;
    uint16_t outMaxPacket;
    uint8_t notifyAddress;
    uint16_t notifyMaxPacket;
    uint8_t notifyInterval;
    uint8_t macStringIndex;
    uint16_t maxSegment;
};

enum class UsbNetBuffer : uint8_t { Free, Posted, Ready };

struct UsbNetState {
    bool ready;
    bool linkUp;
    bool rxNeedsRecovery;
    bool txNeedsRecovery;
    XHCIControllerState* controller;
    uint8_t slotId;
    uint8_t inDci;
    uint8_t outDci;
    uint8_t notifyDci;
    uint16_t outMaxPacket;
    uint16_t vendor;
    uint16_t product;
    uint8_t mac[6];
    uint8_t controlInterface;
    XHCIRing rxRing;
    XHCIRing txRing;
    XHCIRing notifyRing;
    uint8_t* rxBuffers;
    uint64_t rxBuffersPhys;
    uint8_t* txBuffers;
    uint64_t txBuffersPhys;
    uint8_t* notifyBuffer;
    uint64_t notifyBufferPhys;
    uint64_t pendingNotifyPhys;
    bool notifyPending;
    UsbNetBuffer rxState[USBNET_RX_BUFFERS];
    uint8_t rxTrbBuffer[XHCI_TRANSFER_RING_TRBS];   // which buffer each RX TRB fills
    bool txTrbIsFrame[XHCI_TRANSFER_RING_TRBS];     // false for a zero-length packet
    uint8_t readyBuffer[USBNET_RX_BUFFERS];         // completed frames, oldest first
    uint16_t readyLength[USBNET_RX_BUFFERS];
    uint32_t readyHead;
    uint32_t readyCount;
    uint32_t txNext;
    uint32_t txInFlight;
    uint32_t rxErrors;
    uint32_t txErrors;
};

UsbNetState g_usbnet = {};

bool get_descriptor_at(XHCIControllerState& state, XHCISlotState& slot, uint8_t type, uint8_t index,
                       uint16_t languageId, uint16_t length, void* out) {
    UsbSetupPacket setup = {};
    setup.requestType = 0x80;
    setup.request = USB_REQUEST_GET_DESCRIPTOR;
    setup.value = static_cast<uint16_t>((type << 8) | index);
    setup.index = languageId;
    setup.length = length;
    return xhci_control_transfer(state, slot, setup, out, length);
}

// Finds a CDC Ethernet function in one configuration: the communication
// interface (class 2, subclass 6) with its Ethernet functional descriptor and
// notification endpoint, and the data interface's alternate setting with a
// bulk IN and a bulk OUT endpoint (the Union descriptor names it).
bool parse_ecm_configuration(const uint8_t* d, uint16_t total, UsbEcmFunction& out) {
    out = {};
    out.configValue = d[5];
    out.maxSegment = 1514;
    bool haveControl = false;
    bool haveUnion = false;
    bool inControl = false;
    bool inData = false;
    uint8_t currentInterface = 0;
    uint8_t currentAlternate = 0;
    uint8_t inAddress = 0;
    uint8_t outAddress = 0;
    uint16_t inMax = 0;
    uint16_t outMax = 0;
    for (uint16_t offset = 0; offset + 2 <= total;) {
        const uint8_t len = d[offset];
        const uint8_t type = d[offset + 1];
        if (len < 2 || offset + len > total) {
            break;
        }
        if (type == USB_DESCRIPTOR_INTERFACE && len >= 9) {
            if (inData && inAddress && outAddress) {
                break;   // the previous data alternate setting had both
            }
            currentInterface = d[offset + 2];
            currentAlternate = d[offset + 3];
            const uint8_t cls = d[offset + 5];
            const uint8_t sub = d[offset + 6];
            inControl = cls == USB_CLASS_COMM && sub == USB_CDC_SUBCLASS_ETHERNET && !haveControl;
            if (inControl) {
                haveControl = true;
                out.controlInterface = currentInterface;
            }
            inData = haveControl && cls == USB_CLASS_CDC_DATA &&
                (!haveUnion || currentInterface == out.dataInterface);
            inAddress = outAddress = 0;
        } else if (type == USB_DESCRIPTOR_CS_INTERFACE && len >= 3 && inControl) {
            const uint8_t subtype = d[offset + 2];
            if (subtype == USB_CDC_UNION_TYPE && len >= 5) {
                haveUnion = true;
                out.dataInterface = d[offset + 4];
            } else if (subtype == USB_CDC_ETHERNET_TYPE && len >= 13) {
                out.macStringIndex = d[offset + 3];
                out.maxSegment = static_cast<uint16_t>(d[offset + 8] | (d[offset + 9] << 8));
            }
        } else if (type == USB_DESCRIPTOR_ENDPOINT && len >= 7) {
            const uint8_t address = d[offset + 2];
            const uint8_t kind = d[offset + 3] & 0x3;
            const uint16_t maxPacket = static_cast<uint16_t>((d[offset + 4] | (d[offset + 5] << 8)) & 0x7FF);
            if (inControl && kind == USB_ENDPOINT_TYPE_INTERRUPT && (address & USB_ENDPOINT_IN)) {
                out.notifyAddress = address;
                out.notifyMaxPacket = maxPacket;
                out.notifyInterval = d[offset + 6];
            } else if (inData && kind == USB_ENDPOINT_TYPE_BULK) {
                if (address & USB_ENDPOINT_IN) {
                    inAddress = address;
                    inMax = maxPacket;
                } else {
                    outAddress = address;
                    outMax = maxPacket;
                }
            }
        }
        offset = static_cast<uint16_t>(offset + len);
    }
    if (!(inData && inAddress && outAddress && inMax && outMax)) {
        return false;
    }
    out.dataInterface = currentInterface;
    out.dataAlternate = currentAlternate;
    out.inAddress = inAddress;
    out.outAddress = outAddress;
    out.inMaxPacket = inMax;
    out.outMaxPacket = outMax;
    return true;
}

uint8_t hex_digit_value(uint16_t c) {
    if (c >= '0' && c <= '9') return static_cast<uint8_t>(c - '0');
    if (c >= 'a' && c <= 'f') return static_cast<uint8_t>(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return static_cast<uint8_t>(c - 'A' + 10);
    return 0xFF;
}

// iMACAddress is a string of 12 hex digits (UTF-16LE).
bool read_ecm_mac(XHCIControllerState& state, XHCISlotState& slot, uint8_t stringIndex, uint8_t mac[6]) {
    if (stringIndex == 0) {
        return false;
    }
    uint8_t languages[4] = {};
    uint16_t languageId = 0x0409;
    if (get_descriptor_at(state, slot, USB_DESCRIPTOR_STRING, 0, 0, sizeof(languages), languages) &&
        languages[0] >= 4) {
        languageId = static_cast<uint16_t>(languages[2] | (languages[3] << 8));
    }
    uint8_t text[2 + 24] = {};
    if (!get_descriptor_at(state, slot, USB_DESCRIPTOR_STRING, stringIndex, languageId, sizeof(text), text) ||
        text[0] < sizeof(text)) {
        return false;
    }
    for (int i = 0; i < 6; ++i) {
        const uint8_t high = hex_digit_value(static_cast<uint16_t>(text[2 + i * 4] | (text[3 + i * 4] << 8)));
        const uint8_t low = hex_digit_value(static_cast<uint16_t>(text[4 + i * 4] | (text[5 + i * 4] << 8)));
        if (high > 15 || low > 15) {
            return false;
        }
        mac[i] = static_cast<uint8_t>((high << 4) | low);
    }
    return true;
}

void usbnet_post_rx(XHCIControllerState& state, uint32_t buffer) {
    UsbNetState& net = g_usbnet;
    XHCITransferRequestBlock trb = {};
    trb.parameter = net.rxBuffersPhys + static_cast<uint64_t>(buffer) * USBNET_BUFFER_BYTES;
    trb.status = USBNET_BUFFER_BYTES;
    trb.control = (XHCI_TRB_TYPE_NORMAL << XHCI_TRB_TYPE_SHIFT) | XHCI_TRB_ISP | XHCI_TRB_IOC;
    const uint32_t index = ring_enqueue(net.rxRing, trb);
    net.rxTrbBuffer[index] = static_cast<uint8_t>(buffer);
    net.rxState[buffer] = UsbNetBuffer::Posted;
    asm volatile("" ::: "memory");
    mmio_write32(state.doorbellBase, net.slotId * 4, net.inDci);
}

void usbnet_submit_notify(XHCIControllerState& state) {
    UsbNetState& net = g_usbnet;
    if (!net.notifyDci || net.notifyPending) {
        return;
    }
    memset(net.notifyBuffer, 0, USBNET_NOTIFY_BYTES);
    XHCITransferRequestBlock trb = {};
    trb.parameter = net.notifyBufferPhys;
    trb.status = USBNET_NOTIFY_BYTES;
    trb.control = (XHCI_TRB_TYPE_NORMAL << XHCI_TRB_TYPE_SHIFT) | XHCI_TRB_ISP | XHCI_TRB_IOC;
    net.pendingNotifyPhys = ring_trb_phys(net.notifyRing, ring_enqueue(net.notifyRing, trb));
    net.notifyPending = true;
    asm volatile("" ::: "memory");
    mmio_write32(state.doorbellBase, net.slotId * 4, net.notifyDci);
}

bool usbnet_error_halts(uint32_t code) {
    return code != XHCI_COMPLETION_SUCCESS && code != XHCI_COMPLETION_SHORT_PACKET &&
        code != XHCI_COMPLETION_STOPPED && code != XHCI_COMPLETION_STOPPED_LENGTH_INVALID;
}

// From drain_events: no commands here (they drain the event ring themselves),
// only ring bookkeeping and resubmission.
void usbnet_transfer_event(XHCIControllerState& state, const XHCITransferRequestBlock& event, uint32_t endpointId,
                           uint32_t code) {
    UsbNetState& net = g_usbnet;
    const uint64_t trbPhys = event_trb_pointer(event);
    if (endpointId == net.inDci) {
        const uint32_t index = ring_index_of(net.rxRing, trbPhys);
        if (index == UINT32_MAX) {
            return;
        }
        const uint32_t buffer = net.rxTrbBuffer[index];
        if (buffer >= USBNET_RX_BUFFERS || net.rxState[buffer] != UsbNetBuffer::Posted) {
            return;
        }
        if (usbnet_error_halts(code)) {
            net.rxState[buffer] = UsbNetBuffer::Free;
            if (net.rxErrors++ < 8) {
                log_str("[usb:net] receive cc=");
                log_dec(code);
                log_str("(");
                log_str(completion_code_name(code));
                log_str(")\n");
            }
            net.rxNeedsRecovery = true;
            return;
        }
        const uint32_t residual = event.status & XHCI_TRANSFER_EVENT_LENGTH_MASK;
        const uint32_t length = residual < USBNET_BUFFER_BYTES ? USBNET_BUFFER_BYTES - residual : 0;
        if (length == 0 || net.readyCount >= USBNET_RX_BUFFERS) {
            usbnet_post_rx(state, buffer);   // a zero-length packet ending a frame
            return;
        }
        const uint32_t slot = (net.readyHead + net.readyCount) % USBNET_RX_BUFFERS;
        net.readyBuffer[slot] = static_cast<uint8_t>(buffer);
        net.readyLength[slot] = static_cast<uint16_t>(length);
        ++net.readyCount;
        net.rxState[buffer] = UsbNetBuffer::Ready;
    } else if (endpointId == net.outDci) {
        const uint32_t index = ring_index_of(net.txRing, trbPhys);
        if (index == UINT32_MAX) {
            return;
        }
        if (usbnet_error_halts(code)) {
            if (net.txErrors++ < 8) {
                log_str("[usb:net] transmit cc=");
                log_dec(code);
                log_str("(");
                log_str(completion_code_name(code));
                log_str(")\n");
            }
            net.txNeedsRecovery = true;
        }
        if (net.txTrbIsFrame[index] && net.txInFlight > 0) {
            --net.txInFlight;
        }
    } else if (endpointId == net.notifyDci && net.notifyPending && trbPhys == net.pendingNotifyPhys) {
        net.notifyPending = false;
        const uint32_t residual = event.status & XHCI_TRANSFER_EVENT_LENGTH_MASK;
        if (!usbnet_error_halts(code) && residual <= USBNET_NOTIFY_BYTES - 8 &&
            net.notifyBuffer[0] == 0xA1 && net.notifyBuffer[1] == USB_CDC_NOTIFY_NETWORK_CONNECTION) {
            const bool up = (net.notifyBuffer[2] | (net.notifyBuffer[3] << 8)) != 0;
            if (up != net.linkUp) {
                net.linkUp = up;
                log_str(up ? "[usb:net] link up\n" : "[usb:net] link down\n");
            }
        }
        if (usbnet_error_halts(code)) {
            return;   // a halted notification endpoint: the link stays as it was
        }
        usbnet_submit_notify(state);
    }
}

// A halted bulk endpoint: Reset Endpoint, then move its dequeue pointer past
// what was queued (those transfers are lost), as Linux's xhci does.
void usbnet_recover(XHCIControllerState& state, uint8_t dci, XHCIRing& ring) {
    const bool reset = command_reset_endpoint(state, g_usbnet.slotId, dci, false) ||
        command_stop_endpoint(state, g_usbnet.slotId, dci, false);
    const bool moved = command_set_tr_dequeue(state, g_usbnet.slotId, dci,
                                              ring_trb_phys(ring, ring.enqueue), ring.cycle);
    log_str("[usb:net] endpoint ");
    log_dec(dci);
    log_str(reset && moved ? " recovered\n" : " could not be recovered\n");
}

void usbnet_service_recovery() {
    UsbNetState& net = g_usbnet;
    XHCIControllerState& state = *net.controller;
    if (net.rxNeedsRecovery) {
        net.rxNeedsRecovery = false;
        usbnet_recover(state, net.inDci, net.rxRing);
        for (uint32_t i = 0; i < USBNET_RX_BUFFERS; ++i) {
            if (net.rxState[i] != UsbNetBuffer::Ready) {
                usbnet_post_rx(state, i);
            }
        }
    }
    if (net.txNeedsRecovery) {
        net.txNeedsRecovery = false;
        usbnet_recover(state, net.outDci, net.txRing);
        net.txInFlight = 0;
    }
}

bool usbnet_events_waiting(const XHCIControllerState& state) {
    const XHCITransferRequestBlock& event = state.eventRing[state.eventDequeue];
    return ((event.control & XHCI_TRB_CYCLE) != 0) == state.eventCycle;
}

void log_mac(const uint8_t mac[6]) {
    static constexpr char digits[] = "0123456789abcdef";
    char text[18];
    for (int i = 0; i < 6; ++i) {
        text[i * 3] = digits[mac[i] >> 4];
        text[i * 3 + 1] = digits[mac[i] & 0xF];
        text[i * 3 + 2] = i == 5 ? '\0' : ':';
    }
    log_str(text);
}

// Brings up a CDC-ECM function found in one of the device's configurations.
// 1: it is the adapter now; 0: no ECM function (the caller carries on);
// -1: there was one but it failed.
int setup_usb_ethernet(XHCIControllerState& state, XHCISlotState& slot, uint8_t configCount,
                       uint16_t vendor, uint16_t product) {
    if (g_usbnet.ready || configCount == 0) {
        return 0;
    }
    static uint8_t config[XHCI_MAX_CONFIG_DESCRIPTOR_BYTES];
    UsbEcmFunction ecm = {};
    bool found = false;
    for (uint8_t index = 0; index < configCount && index < 8 && !found; ++index) {
        uint8_t header[9] = {};
        if (!get_descriptor_at(state, slot, USB_DESCRIPTOR_CONFIGURATION, index, 0, sizeof(header), header)) {
            continue;
        }
        uint16_t total = static_cast<uint16_t>(header[2] | (header[3] << 8));
        if (total < sizeof(header)) {
            continue;
        }
        if (total > sizeof(config)) {
            total = sizeof(config);
        }
        memset(config, 0, sizeof(config));
        if (get_descriptor_at(state, slot, USB_DESCRIPTOR_CONFIGURATION, index, 0, total, config)) {
            found = parse_ecm_configuration(config, total, ecm);
        }
    }
    if (!found) {
        return 0;
    }

    UsbNetState& net = g_usbnet;
    net = {};
    net.controller = &state;
    net.slotId = slot.slotId;
    net.vendor = vendor;
    net.product = product;
    net.controlInterface = ecm.controlInterface;
    net.inDci = endpoint_dci(ecm.inAddress);
    net.outDci = endpoint_dci(ecm.outAddress);
    net.notifyDci = ecm.notifyAddress ? endpoint_dci(ecm.notifyAddress) : 0;
    net.outMaxPacket = ecm.outMaxPacket;

    log_str("[usb:net] cdc-ecm slot=");
    log_dec(slot.slotId);
    log_str(" config=");
    log_dec(ecm.configValue);
    log_str(" data-if=");
    log_dec(ecm.dataInterface);
    log_str(" alt=");
    log_dec(ecm.dataAlternate);
    log_str(" in=");
    log_hex(ecm.inAddress);
    log_str("/");
    log_dec(ecm.inMaxPacket);
    log_str(" out=");
    log_hex(ecm.outAddress);
    log_str("/");
    log_dec(ecm.outMaxPacket);
    log_str("\n");

    if (!set_configuration(state, slot, ecm.configValue)) {
        log_str("[usb:net] set configuration failed\n");
        return -1;
    }
    slot.configured = true;

    net.rxBuffers = reinterpret_cast<uint8_t*>(
        alloc_dma_pages(pages_for_bytes(USBNET_RX_BUFFERS * USBNET_BUFFER_BYTES), net.rxBuffersPhys));
    net.txBuffers = reinterpret_cast<uint8_t*>(
        alloc_dma_pages(pages_for_bytes(USBNET_TX_BUFFERS * USBNET_BUFFER_BYTES), net.txBuffersPhys));
    net.notifyBuffer = reinterpret_cast<uint8_t*>(alloc_dma_pages(1, net.notifyBufferPhys));
    if (!net.rxBuffers || !net.txBuffers || !net.notifyBuffer || !ring_allocate(net.rxRing) ||
        !ring_allocate(net.txRing) || (net.notifyDci && !ring_allocate(net.notifyRing))) {
        log_str("[usb:net] allocation failed\n");
        return -1;
    }

    // One Configure Endpoint for the bulk pair (and the notification endpoint).
    memset(slot.inputContext, 0, slot.inputContextPages * PMM::PAGE_SIZE);
    auto* control = input_control_context(state, slot);
    control[1] = (1U << 0) | (1U << net.inDci) | (1U << net.outDci) | (net.notifyDci ? (1U << net.notifyDci) : 0);
    uint8_t maxDci = net.inDci > net.outDci ? net.inDci : net.outDci;
    if (net.notifyDci > maxDci) {
        maxDci = net.notifyDci;
    }
    populate_slot_context(state, slot, maxDci);
    auto bulk = [&](uint8_t dci, uint8_t xhciType, uint16_t maxPacket, const XHCIRing& ring) {
        auto* endpoint = input_endpoint_context(state, slot, dci);
        memset(endpoint, 0, state.contextSize);
        endpoint[1] = (3U << 1) | (static_cast<uint32_t>(xhciType) << 3) | (static_cast<uint32_t>(maxPacket) << 16);
        endpoint[2] = static_cast<uint32_t>(ring.phys | 1U);
        endpoint[3] = static_cast<uint32_t>(ring.phys >> 32);
        endpoint[4] = 1024;   // average TRB length
    };
    bulk(net.inDci, XHCI_ENDPOINT_TYPE_BULK_IN, ecm.inMaxPacket, net.rxRing);
    bulk(net.outDci, XHCI_ENDPOINT_TYPE_BULK_OUT, ecm.outMaxPacket, net.txRing);
    if (net.notifyDci) {
        auto* endpoint = input_endpoint_context(state, slot, net.notifyDci);
        memset(endpoint, 0, state.contextSize);
        const uint16_t maxPacket = ecm.notifyMaxPacket ? ecm.notifyMaxPacket : 16;
        endpoint[0] = static_cast<uint32_t>(xhci_interrupt_interval(slot.speedId,
                                                                    ecm.notifyInterval ? ecm.notifyInterval : 32)) << 16;
        endpoint[1] = (3U << 1) | (static_cast<uint32_t>(XHCI_ENDPOINT_TYPE_INTERRUPT_IN) << 3) |
            (static_cast<uint32_t>(maxPacket) << 16);
        endpoint[2] = static_cast<uint32_t>(net.notifyRing.phys | 1U);
        endpoint[3] = static_cast<uint32_t>(net.notifyRing.phys >> 32);
        endpoint[4] = maxPacket;
    }
    if (!command_configure_endpoint(state, slot.slotId, slot.inputContextPhys, false)) {
        log_str("[usb:net] configure endpoint failed\n");
        return -1;
    }

    // The data interface's alternate setting with the endpoints (0 has none).
    UsbSetupPacket setup = {};
    setup.requestType = 0x01;
    setup.request = USB_REQUEST_SET_INTERFACE;
    setup.value = ecm.dataAlternate;
    setup.index = ecm.dataInterface;
    if (!xhci_control_transfer(state, slot, setup, nullptr, 0)) {
        log_str("[usb:net] set interface failed\n");
        return -1;
    }

    if (!read_ecm_mac(state, slot, ecm.macStringIndex, net.mac)) {
        // A locally administered address from the device's ids.
        net.mac[0] = 0x02;
        net.mac[1] = 0x55;
        net.mac[2] = static_cast<uint8_t>(vendor >> 8);
        net.mac[3] = static_cast<uint8_t>(vendor);
        net.mac[4] = static_cast<uint8_t>(product >> 8);
        net.mac[5] = static_cast<uint8_t>(product);
        log_str("[usb:net] no MAC address string, using a made-up one\n");
    }

    setup = {};
    setup.requestType = 0x21;
    setup.request = USB_CDC_SET_ETHERNET_PACKET_FILTER;
    setup.value = USB_CDC_PACKET_TYPE_DIRECTED | USB_CDC_PACKET_TYPE_BROADCAST | USB_CDC_PACKET_TYPE_ALL_MULTICAST;
    setup.index = ecm.controlInterface;
    if (!xhci_control_transfer(state, slot, setup, nullptr, 0)) {
        log_str("[usb:net] set packet filter failed (ignored)\n");
    }

    // Without a notification endpoint nothing reports the cable: assume one.
    net.linkUp = net.notifyDci == 0;
    net.ready = true;
    for (uint32_t i = 0; i < USBNET_RX_BUFFERS; ++i) {
        usbnet_post_rx(state, i);
    }
    usbnet_submit_notify(state);
    slot.usable = true;

    log_str("[usb:net] cdc-ecm ready vid=");
    log_hex(vendor);
    log_str(" pid=");
    log_hex(product);
    log_str(" MAC ");
    log_mac(net.mac);
    log_str(" max segment ");
    log_dec(ecm.maxSegment);
    log_str("\n");
    return 1;
}

bool usbnet_owns_slot(const XHCIControllerState& state, uint8_t slotId) {
    return g_usbnet.ready && g_usbnet.controller == &state && g_usbnet.slotId == slotId;
}

// ---------------------------------------------------------------------------
// USB Audio Class 1 playback (audio plan step 6: the Jabra EVOLVE 20 headset,
// QEMU's usb-audio). Enumeration finds the class's streaming interface with
// an isochronous OUT endpoint, reads the AudioControl interface's terminals
// and units (the feature unit on the output path is the hardware volume) and
// every alternate setting's format, and registers the function as an audio
// device (Audio::registerDevice, built in, so no .idrv indirection).
//
// The stream: open picks the alternate setting for the format, adds the
// endpoint (Configure Endpoint), SET_INTERFACE, and SET_CUR of the sampling
// frequency when the endpoint has that control. The kernel's PCM ring is
// played through a transfer ring of isochronous TDs, one per service
// interval of the endpoint (1 ms at full speed: 192 bytes at 48 kHz stereo),
// each reading its bytes straight out of the PCM ring (a TD crossing the
// ring's end or a 64 KiB boundary takes a second TRB). TDs cover at most one
// lap of the ring ahead of what has completed and are queued again as they
// complete, so the stream never stops; the TD that ends a period asks for an
// interrupt (IOC), whose event moves the position and calls
// Audio::periodInterrupt. Every TD is "as soon as possible" (SIA): the xHC
// schedules each one service interval after the one before.
//
// Hot-plug: a port that changes (unplugged, or connected again) drops the
// audio device on it (Audio::unregisterDevice, Disable Slot), and the next
// enumeration registers it again with the same context, so its slot in the
// registry comes back. Everything runs under the big kernel lock; the event
// path (usb_audio_transfer_event, inside drain_events) never issues commands.
// ---------------------------------------------------------------------------

constexpr uint8_t USB_CLASS_AUDIO = 0x01;
constexpr uint8_t USB_AUDIO_SUBCLASS_CONTROL = 0x01;
constexpr uint8_t USB_AUDIO_SUBCLASS_STREAMING = 0x02;
constexpr uint8_t USB_DESCRIPTOR_CS_ENDPOINT = 0x25;
constexpr uint8_t USB_ENDPOINT_TYPE_ISOCH = 0x01;
constexpr uint8_t UAC_HEADER = 0x01;
constexpr uint8_t UAC_INPUT_TERMINAL = 0x02;
constexpr uint8_t UAC_OUTPUT_TERMINAL = 0x03;
constexpr uint8_t UAC_MIXER_UNIT = 0x04;
constexpr uint8_t UAC_SELECTOR_UNIT = 0x05;
constexpr uint8_t UAC_FEATURE_UNIT = 0x06;
constexpr uint8_t UAC_PROCESSING_UNIT = 0x07;
constexpr uint8_t UAC_EXTENSION_UNIT = 0x08;
constexpr uint8_t UAC_AS_GENERAL = 0x01;
constexpr uint8_t UAC_FORMAT_TYPE = 0x02;
constexpr uint8_t UAC_EP_GENERAL = 0x01;
constexpr uint8_t UAC_SET_CUR = 0x01;
constexpr uint8_t UAC_GET_CUR = 0x81;
constexpr uint8_t UAC_GET_MIN = 0x82;
constexpr uint8_t UAC_GET_MAX = 0x83;
constexpr uint8_t UAC_GET_RES = 0x84;
constexpr uint8_t UAC_FU_MUTE = 0x01;
constexpr uint8_t UAC_FU_VOLUME = 0x02;
constexpr uint8_t UAC_EP_SAMPLING_FREQ = 0x01;   // control selector, and bit 0 of the CS endpoint's bmAttributes
constexpr uint16_t UAC_FORMAT_PCM = 0x0001;
constexpr uint8_t XHCI_ENDPOINT_TYPE_ISOCH_OUT = 1;
constexpr uint32_t XHCI_TRB_TYPE_ISOCH = 5;
constexpr uint32_t XHCI_TRB_TYPE_DISABLE_SLOT_COMMAND = 10;
constexpr uint32_t XHCI_TRB_CHAIN = 1u << 4;
constexpr uint32_t XHCI_TRB_SIA = 1u << 31;
constexpr uint32_t XHCI_COMPLETION_RING_UNDERRUN = 14;
constexpr uint32_t XHCI_COMPLETION_RING_OVERRUN = 15;
constexpr uint32_t XHCI_COMPLETION_MISSED_SERVICE = 23;
constexpr uint32_t XHCI_COMPLETION_STOPPED_SHORT = 28;

constexpr uint32_t UAUDIO_DEVICES = 2;          // headsets at once (contexts kept for replugs)
constexpr uint32_t UAUDIO_MAX_ALTS = 8;
constexpr uint32_t UAUDIO_MAX_RATES = 8;
constexpr uint32_t UAUDIO_MAX_ENTITIES = 24;
constexpr uint32_t UAUDIO_MAX_SOURCES = 4;
constexpr uint32_t UAUDIO_RING_TRBS = 512;      // two pages; the last entry is the link
constexpr uint32_t UAUDIO_MAX_TDS = 448;        // TDs in flight
constexpr uint32_t UAUDIO_TD_MAX_TRBS = 3;      // ring end + a 64 KiB boundary
constexpr uint64_t UAUDIO_STALL_MS = 1000;      // no completion this long while running: restart

// A terminal or unit of the AudioControl interface.
struct UacEntity {
    uint8_t id;
    uint8_t subtype;
    uint16_t terminalType;   // terminals
    uint8_t channels;        // input terminals
    uint8_t sourceCount;
    uint8_t sources[UAUDIO_MAX_SOURCES];
    uint8_t controlCount;    // feature units: bmaControls entries (master, then each channel)
    uint16_t controls[9];
};

// An alternate setting of a streaming interface that has an OUT data endpoint.
struct UacAlt {
    uint8_t interface;
    uint8_t alternate;
    uint8_t terminalLink;
    uint16_t formatTag;
    uint8_t formatType;
    uint8_t channels;
    uint8_t subframe;        // bytes per sample
    uint8_t bits;
    bool continuous;         // a range rates[0]..rates[1] rather than a list
    uint8_t rateCount;
    uint32_t rates[UAUDIO_MAX_RATES];
    uint8_t endpoint;
    uint8_t endpointAttributes;
    uint16_t maxPacket;      // bytes per transaction
    uint8_t transactions;    // per service interval (high speed: 1 + additional)
    uint8_t interval;        // bInterval
    uint8_t synchAddress;
    uint8_t feedbackEndpoint;
    uint8_t csAttributes;    // the class-specific endpoint's bmAttributes
};

struct UacParse {
    bool haveControl;
    uint8_t acInterface;
    uint16_t adc;
    uint8_t entityCount;
    UacEntity entities[UAUDIO_MAX_ENTITIES];
    uint8_t altCount;
    UacAlt alts[UAUDIO_MAX_ALTS];
};

struct UacTd {
    uint16_t firstTrb;
    uint8_t trbs;
    uint64_t endBytes;       // stream bytes queued up to the end of this TD
};

// One audio function. Plain storage: contexts stay valid for good (the audio
// registry keeps them), and a replugged headset gets its old one back.
struct UsbAudioDevice {
    bool used;
    bool present;
    uint32_t attachCount;
    XHCIControllerState* controller;
    uint8_t slotId;
    uint8_t rootPortId;
    uint8_t speedId;
    uint16_t vendor;
    uint16_t product;
    char serial[32];
    char label[64];

    uint8_t acInterface;
    uint8_t altCount;
    UacAlt alts[UAUDIO_MAX_ALTS];
    uint8_t featureUnit;     // 0: none
    bool masterVolume;
    bool masterMute;
    uint16_t channelVolume;  // bit N: channel N has its own volume
    uint16_t channelMute;
    uint8_t volumeChannel;   // the channel volumes are read from (0: master)
    bool hasVolume;
    bool hasMute;
    int32_t volMin;
    int32_t volMax;
    int32_t volRes;          // the step the driver uses (1/256 dB)
    uint32_t volSteps;
    int32_t volStepCentiDb;
    uint32_t volZeroStep;
    uint32_t volStep;
    bool muted;

    // The stream.
    bool open;
    bool running;
    bool epConfigured;
    bool needsRestart;
    uint32_t openAttach;     // attachCount when it was opened
    uint8_t altIndex;
    uint8_t dci;
    uint32_t rate;
    uint32_t channels;
    uint32_t frameBytes;
    uint32_t periodBytes;
    uint32_t ringBytes;
    uint32_t tdsPerSecond;
    uint8_t* ring;
    uint64_t ringPhys;
    uint32_t ringPages;
    XHCITransferRequestBlock* trbs;
    uint64_t trbsPhys;
    uint32_t enqueue;
    bool cycle;
    UacTd tds[UAUDIO_MAX_TDS];
    uint32_t tdHead;
    uint32_t tdCount;
    uint32_t trbsInFlight;
    uint64_t frac;           // rate remainder carried from TD to TD
    uint64_t queuedBytes;
    uint64_t doneBytes;
    uint64_t periods;
    uint64_t lastEventMs;
    uint64_t underruns;
    uint64_t missed;
    uint64_t errors;
    uint64_t restarts;
};

UsbAudioDevice g_usbAudio[UAUDIO_DEVICES] = {};

// One log line, written at once (other CPUs' lines do not split it).
struct UaLine {
    char text[224];
    size_t n = 0;

    UaLine() { s("[usb-audio] "); }
    UaLine& s(const char* t) {
        while (t && *t && n + 2 < sizeof(text)) text[n++] = *t++;
        return *this;
    }
    UaLine& d(uint64_t v) {
        char digits[21];
        int i = 20;
        digits[i] = '\0';
        do {
            digits[--i] = static_cast<char>('0' + v % 10);
            v /= 10;
        } while (v);
        return s(&digits[i]);
    }
    UaLine& i(int64_t v) {
        if (v < 0) {
            s("-");
            return d(static_cast<uint64_t>(-v));
        }
        return d(static_cast<uint64_t>(v));
    }
    UaLine& hex(uint64_t v, int digits) {
        static constexpr char kDigits[] = "0123456789abcdef";
        s("0x");
        for (int shift = (digits - 1) * 4; shift >= 0; shift -= 4) {
            const char c[2] = {kDigits[(v >> shift) & 0xF], 0};
            s(c);
        }
        return *this;
    }
    // A value in hundredths, as "-12.50".
    UaLine& centi(int64_t v) {
        if (v < 0) {
            s("-");
            v = -v;
        }
        d(static_cast<uint64_t>(v / 100));
        s(".");
        const char c[3] = {static_cast<char>('0' + v % 100 / 10), static_cast<char>('0' + v % 10), 0};
        return s(c);
    }
    // A UAC volume (1/256 dB) as dB.
    UaLine& db(int32_t v) { return centi(static_cast<int64_t>(v) * 100 / 256).s(" dB"); }
    void end() {
        text[n++] = '\n';
        text[n] = '\0';
        Cereal::get().write(text);
    }
};

uint32_t uac_u24(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16);
}

const char* uac_terminal_name(uint16_t type) {
    switch (type) {
        case 0x0101: return "USB streaming";
        case 0x0201: return "microphone";
        case 0x0204: return "headset microphone";
        case 0x0301: return "speaker";
        case 0x0302: return "headphones";
        case 0x0402: return "headset";
        case 0x0403: return "speakerphone";
        default: break;
    }
    switch (type >> 8) {
        case 0x01: return "USB";
        case 0x02: return "input";
        case 0x03: return "output";
        case 0x04: return "bidirectional";
        case 0x05: return "telephony";
        case 0x06: return "external";
        case 0x07: return "embedded";
        default: return "unknown";
    }
}

const char* uac_sync_name(uint8_t attributes) {
    switch ((attributes >> 2) & 3) {
        case 0: return "none";
        case 1: return "asynchronous";
        case 2: return "adaptive";
        default: return "synchronous";
    }
}

// The xHCI Interval of an isochronous endpoint: 2^Interval microframes
// (xHCI 6.2.3.6; Linux's xhci_parse_exponent_interval). bInterval is an
// exponent at full and high speed alike, in frames at full speed.
uint8_t uac_xhci_interval(uint8_t speedId, uint8_t bInterval) {
    uint8_t exponent = static_cast<uint8_t>((bInterval < 1 ? 1 : bInterval > 16 ? 16 : bInterval) - 1);
    if (speedId == 1) {
        exponent = static_cast<uint8_t>(exponent + 3);   // full speed: 1 frame = 2^3 microframes
    }
    return exponent > 15 ? 15 : exponent;
}

bool uac_alt_usable(const UacAlt& alt) {
    return alt.endpoint && alt.formatTag == UAC_FORMAT_PCM && alt.formatType == 1 && alt.subframe == 2 &&
        alt.bits == 16 && alt.channels >= 1 && alt.rateCount > 0 && alt.maxPacket > 0;
}

bool uac_alt_has_rate(const UacAlt& alt, uint32_t rate) {
    if (alt.continuous) {
        return alt.rateCount >= 2 && rate >= alt.rates[0] && rate <= alt.rates[1];
    }
    for (uint8_t i = 0; i < alt.rateCount; ++i) {
        if (alt.rates[i] == rate) return true;
    }
    return false;
}

void uac_log_alt(const UacAlt& alt, bool hasEndpoint, uint8_t speedId) {
    UaLine line;
    line.s("streaming interface ").d(alt.interface).s(" alt ").d(alt.alternate).s(": ");
    if (!hasEndpoint) {
        line.s("no data endpoint").s(alt.alternate == 0 ? " (zero bandwidth)" : "").end();
        return;
    }
    if (alt.formatTag == UAC_FORMAT_PCM) {
        line.s("PCM");
    } else {
        line.s("format ").hex(alt.formatTag, 4);
    }
    line.s(" type ").d(alt.formatType).s(", ").d(alt.channels).s(" ch, ").d(alt.subframe).s("-byte subframes, ")
        .d(alt.bits).s(" bits, ");
    if (alt.continuous && alt.rateCount >= 2) {
        line.d(alt.rates[0]).s("-").d(alt.rates[1]).s(" Hz");
    } else {
        for (uint8_t r = 0; r < alt.rateCount; ++r) line.s(r ? "/" : "").d(alt.rates[r]);
        line.s(" Hz");
    }
    line.s(", terminal ").d(alt.terminalLink).end();
    const uint32_t microframes = 1u << uac_xhci_interval(speedId, alt.interval);
    UaLine ep;
    ep.s("  endpoint ").hex(alt.endpoint, 2).s((alt.endpoint & USB_ENDPOINT_IN) ? " in" : " out")
        .s(", isochronous, ").d(alt.maxPacket).s(" B x").d(alt.transactions).s(" every ").d(microframes * 125)
        .s(" us (bInterval ").d(alt.interval).s("), sync ").s(uac_sync_name(alt.endpointAttributes))
        .s(", sampling-frequency control ").s((alt.csAttributes & UAC_EP_SAMPLING_FREQ) ? "yes" : "no");
    if (alt.feedbackEndpoint || alt.synchAddress) {
        ep.s(", feedback endpoint ").hex(alt.feedbackEndpoint ? alt.feedbackEndpoint : alt.synchAddress, 2)
            .s(" (not read: nominal packet sizes)");
    }
    ep.s((alt.endpoint & USB_ENDPOINT_IN) ? " - capture, not used"
         : uac_alt_usable(alt)            ? ""
                                          : " - not playable here (16-bit PCM only)")
        .end();
}

// Reads the audio function's descriptors out of the configuration, logging
// every one: the AudioControl interface's terminals and units, and each
// streaming interface's alternate settings.
void uac_parse(const uint8_t* d, uint16_t total, uint8_t speedId, UacParse& p) {
    p = {};
    enum class In : uint8_t { None, Control, Streaming };
    In in = In::None;
    UacAlt cur = {};
    bool curValid = false;
    bool curHasEndpoint = false;
    bool lastWasData = false;
    auto finishAlt = [&]() {
        if (!curValid) return;
        uac_log_alt(cur, curHasEndpoint, speedId);
        if (curHasEndpoint && !(cur.endpoint & USB_ENDPOINT_IN) && p.altCount < UAUDIO_MAX_ALTS) {
            p.alts[p.altCount++] = cur;
        }
        curValid = false;
    };
    auto addEntity = [&](uint8_t id, uint8_t subtype) -> UacEntity* {
        if (p.entityCount >= UAUDIO_MAX_ENTITIES) return nullptr;
        UacEntity& e = p.entities[p.entityCount++];
        e = {};
        e.id = id;
        e.subtype = subtype;
        return &e;
    };
    auto addSources = [&](UacEntity* e, const uint8_t* list, uint8_t count) {
        for (uint8_t i = 0; e && i < count && e->sourceCount < UAUDIO_MAX_SOURCES; ++i) {
            e->sources[e->sourceCount++] = list[i];
        }
    };
    for (uint16_t o = 0; o + 2 <= total;) {
        const uint8_t len = d[o];
        const uint8_t type = d[o + 1];
        if (len < 2 || o + len > total) break;
        if (type == USB_DESCRIPTOR_INTERFACE && len >= 9) {
            finishAlt();
            const uint8_t cls = d[o + 5];
            const uint8_t sub = d[o + 6];
            if (cls == USB_CLASS_AUDIO && sub == USB_AUDIO_SUBCLASS_CONTROL) {
                in = In::Control;
                if (!p.haveControl) {
                    p.haveControl = true;
                    p.acInterface = d[o + 2];
                }
            } else if (cls == USB_CLASS_AUDIO && sub == USB_AUDIO_SUBCLASS_STREAMING) {
                in = In::Streaming;
                cur = {};
                cur.interface = d[o + 2];
                cur.alternate = d[o + 3];
                curValid = true;
                curHasEndpoint = false;
                lastWasData = false;
            } else {
                in = In::None;
            }
        } else if (type == USB_DESCRIPTOR_CS_INTERFACE && len >= 3 && in == In::Control) {
            const uint8_t sub = d[o + 2];
            UaLine line;
            if (sub == UAC_HEADER && len >= 8) {
                p.adc = static_cast<uint16_t>(d[o + 3] | (d[o + 4] << 8));
                line.s("control interface ").d(p.acInterface).s(": UAC ").hex(p.adc, 4).s(", streaming interfaces");
                for (uint8_t i = 0; i < d[o + 7] && 8 + i < len; ++i) line.s(" ").d(d[o + 8 + i]);
                line.end();
            } else if (sub == UAC_INPUT_TERMINAL && len >= 12) {
                UacEntity* e = addEntity(d[o + 3], sub);
                const uint16_t tt = static_cast<uint16_t>(d[o + 4] | (d[o + 5] << 8));
                if (e) {
                    e->terminalType = tt;
                    e->channels = d[o + 7];
                }
                line.s("input terminal ").d(d[o + 3]).s(": ").hex(tt, 4).s(" (").s(uac_terminal_name(tt)).s("), ")
                    .d(d[o + 7]).s(" ch, config ").hex(static_cast<uint16_t>(d[o + 8] | (d[o + 9] << 8)), 4).end();
            } else if (sub == UAC_OUTPUT_TERMINAL && len >= 9) {
                UacEntity* e = addEntity(d[o + 3], sub);
                const uint16_t tt = static_cast<uint16_t>(d[o + 4] | (d[o + 5] << 8));
                if (e) e->terminalType = tt;
                addSources(e, &d[o + 7], 1);
                line.s("output terminal ").d(d[o + 3]).s(" <- ").d(d[o + 7]).s(": ").hex(tt, 4).s(" (")
                    .s(uac_terminal_name(tt)).s(")").end();
            } else if ((sub == UAC_MIXER_UNIT || sub == UAC_SELECTOR_UNIT) && len >= 5) {
                const uint8_t pins = d[o + 4];
                UacEntity* e = addEntity(d[o + 3], sub);
                const uint8_t count = static_cast<uint8_t>(5 + pins <= len ? pins : len - 5);
                addSources(e, &d[o + 5], count);
                line.s(sub == UAC_MIXER_UNIT ? "mixer unit " : "selector unit ").d(d[o + 3]).s(" <-");
                for (uint8_t i = 0; i < count; ++i) line.s(" ").d(d[o + 5 + i]);
                line.end();
            } else if (sub == UAC_FEATURE_UNIT && len >= 7) {
                UacEntity* e = addEntity(d[o + 3], sub);
                addSources(e, &d[o + 4], 1);
                const uint8_t size = d[o + 5] ? d[o + 5] : 1;
                const uint8_t count = static_cast<uint8_t>((len - 7) / size);
                line.s("feature unit ").d(d[o + 3]).s(" <- ").d(d[o + 4]).s(":");
                for (uint8_t i = 0; i < count && i < 9; ++i) {
                    const uint16_t c = static_cast<uint16_t>(d[o + 6 + i * size] | (size > 1 ? d[o + 7 + i * size] << 8 : 0));
                    if (e) {
                        e->controls[i] = c;
                        e->controlCount = static_cast<uint8_t>(i + 1);
                    }
                    line.s(i == 0 ? " master" : " ch");
                    if (i) line.d(i);
                    line.s(" ").hex(c, size > 1 ? 4 : 2);
                    if (c & 1) line.s("=mute");
                    if (c & 2) line.s(c & 1 ? "+volume" : "=volume");
                }
                line.end();
            } else if ((sub == UAC_PROCESSING_UNIT || sub == UAC_EXTENSION_UNIT) && len >= 7) {
                const uint8_t pins = d[o + 6];
                UacEntity* e = addEntity(d[o + 3], sub);
                const uint8_t count = static_cast<uint8_t>(7 + pins <= len ? pins : len - 7);
                addSources(e, &d[o + 7], count);
                line.s(sub == UAC_PROCESSING_UNIT ? "processing unit " : "extension unit ").d(d[o + 3]).s(" <-");
                for (uint8_t i = 0; i < count; ++i) line.s(" ").d(d[o + 7 + i]);
                line.end();
            } else {
                line.s("control descriptor subtype ").d(sub).s(" (").d(len).s(" bytes)").end();
            }
        } else if (type == USB_DESCRIPTOR_CS_INTERFACE && len >= 3 && in == In::Streaming && curValid) {
            const uint8_t sub = d[o + 2];
            if (sub == UAC_AS_GENERAL && len >= 7) {
                cur.terminalLink = d[o + 3];
                cur.formatTag = static_cast<uint16_t>(d[o + 5] | (d[o + 6] << 8));
            } else if (sub == UAC_FORMAT_TYPE && len >= 8) {
                cur.formatType = d[o + 3];
                cur.channels = d[o + 4];
                cur.subframe = d[o + 5];
                cur.bits = d[o + 6];
                const uint8_t n = d[o + 7];
                if (n == 0 && len >= 14) {
                    cur.continuous = true;
                    cur.rates[0] = uac_u24(&d[o + 8]);
                    cur.rates[1] = uac_u24(&d[o + 11]);
                    cur.rateCount = 2;
                } else {
                    for (uint8_t i = 0; i < n && 8 + 3 * i + 3 <= len && cur.rateCount < UAUDIO_MAX_RATES; ++i) {
                        cur.rates[cur.rateCount++] = uac_u24(&d[o + 8 + 3 * i]);
                    }
                }
            }
        } else if (type == USB_DESCRIPTOR_ENDPOINT && len >= 7 && in == In::Streaming && curValid) {
            const uint8_t address = d[o + 2];
            const uint8_t attributes = d[o + 3];
            const uint16_t raw = static_cast<uint16_t>(d[o + 4] | (d[o + 5] << 8));
            lastWasData = false;
            if ((attributes & 3) == USB_ENDPOINT_TYPE_ISOCH) {
                if (((attributes >> 4) & 3) == 1) {
                    cur.feedbackEndpoint = address;   // explicit feedback (asynchronous OUT)
                } else if (!curHasEndpoint) {
                    curHasEndpoint = true;
                    lastWasData = true;
                    cur.endpoint = address;
                    cur.endpointAttributes = attributes;
                    cur.maxPacket = static_cast<uint16_t>(raw & 0x7FF);
                    cur.transactions = static_cast<uint8_t>(1 + ((raw >> 11) & 3));
                    cur.interval = d[o + 6];
                    cur.synchAddress = len >= 9 ? d[o + 8] : 0;
                }
            }
        } else if (type == USB_DESCRIPTOR_CS_ENDPOINT && len >= 4 && in == In::Streaming && curValid && lastWasData) {
            if (d[o + 2] == UAC_EP_GENERAL) {
                cur.csAttributes = d[o + 3];
            }
            lastWasData = false;
        }
        o = static_cast<uint16_t>(o + len);
    }
    finishAlt();
}

const UacEntity* uac_entity(const UacParse& p, uint8_t id) {
    for (uint8_t i = 0; i < p.entityCount; ++i) {
        if (p.entities[i].id == id) return &p.entities[i];
    }
    return nullptr;
}

// The chain of entities from `from` back to the terminal `target` (path[0] is
// `from`); its length, 0 if `from` does not reach it.
uint8_t uac_path(const UacParse& p, uint8_t from, uint8_t target, uint8_t* path, uint8_t depth) {
    if (depth >= 8) return 0;
    path[depth] = from;
    if (from == target) return static_cast<uint8_t>(depth + 1);
    const UacEntity* e = uac_entity(p, from);
    if (!e || e->subtype == UAC_INPUT_TERMINAL) return 0;
    for (uint8_t s = 0; s < e->sourceCount; ++s) {
        const uint8_t n = uac_path(p, e->sources[s], target, path, static_cast<uint8_t>(depth + 1));
        if (n) return n;
    }
    return 0;
}

// Reads a string descriptor as ASCII (others shown as '?').
bool usb_read_string(XHCIControllerState& state, XHCISlotState& slot, uint8_t index, char* out, size_t size) {
    if (size) out[0] = '\0';
    if (!index || size < 2) return false;
    uint8_t languages[4] = {};
    uint16_t languageId = 0x0409;
    if (get_descriptor_at(state, slot, USB_DESCRIPTOR_STRING, 0, 0, sizeof(languages), languages) &&
        languages[0] >= 4) {
        languageId = static_cast<uint16_t>(languages[2] | (languages[3] << 8));
    }
    static uint8_t text[255];
    memset(text, 0, sizeof(text));
    if (!get_descriptor_at(state, slot, USB_DESCRIPTOR_STRING, index, languageId, sizeof(text), text) ||
        text[0] < 4 || text[1] != USB_DESCRIPTOR_STRING) {
        return false;
    }
    const size_t chars = (static_cast<size_t>(text[0]) - 2) / 2;
    size_t n = 0;
    for (size_t c = 0; c < chars && n + 1 < size; ++c) {
        const uint16_t ch = static_cast<uint16_t>(text[2 + 2 * c] | (text[3 + 2 * c] << 8));
        out[n++] = ch >= 0x20 && ch < 0x7F ? static_cast<char>(ch) : '?';
    }
    while (n && out[n - 1] == ' ') --n;
    out[n] = '\0';
    return n > 0;
}

bool command_disable_slot(XHCIControllerState& state, uint8_t slotId) {
    XHCITransferRequestBlock command = {};
    command.control = (XHCI_TRB_TYPE_DISABLE_SLOT_COMMAND << XHCI_TRB_TYPE_SHIFT) |
        (static_cast<uint32_t>(slotId) << XHCI_TRB_SLOT_ID_SHIFT);
    return submit_command(state, command, nullptr);
}

bool uac_request(UsbAudioDevice& d, uint8_t requestType, uint8_t request, uint16_t value, uint16_t index,
                 void* data, uint16_t length) {
    if (!d.present || !d.controller) return false;
    UsbSetupPacket setup = {};
    setup.requestType = requestType;
    setup.request = request;
    setup.value = value;
    setup.index = index;
    setup.length = length;
    return xhci_control_transfer(*d.controller, d.controller->slots[d.slotId], setup, data, length);
}

// GET_CUR/MIN/MAX/RES of a feature unit control (mute: 1 byte, volume: 2).
bool uac_fu_get(UsbAudioDevice& d, uint8_t request, uint8_t selector, uint8_t channel, int32_t& out) {
    uint8_t b[2] = {};
    const uint16_t length = selector == UAC_FU_MUTE ? 1 : 2;
    if (!uac_request(d, 0xA1, request, static_cast<uint16_t>((selector << 8) | channel),
                     static_cast<uint16_t>((d.featureUnit << 8) | d.acInterface), b, length)) {
        return false;
    }
    out = selector == UAC_FU_MUTE ? b[0] : static_cast<int16_t>(b[0] | (b[1] << 8));
    return true;
}

bool uac_fu_set(UsbAudioDevice& d, uint8_t selector, uint8_t channel, int32_t value) {
    uint8_t b[2] = {static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8)};
    return uac_request(d, 0x21, UAC_SET_CUR, static_cast<uint16_t>((selector << 8) | channel),
                       static_cast<uint16_t>((d.featureUnit << 8) | d.acInterface), b,
                       selector == UAC_FU_MUTE ? 1 : 2);
}

bool uac_set_interface(UsbAudioDevice& d, uint8_t interface, uint8_t alternate) {
    return uac_request(d, 0x01, USB_REQUEST_SET_INTERFACE, alternate, interface, nullptr, 0);
}

// The device value of a volume step; the top step is the device's maximum
// (its range need not be a whole number of steps).
int32_t uac_step_value(const UsbAudioDevice& d, uint32_t step) {
    if (step + 1 >= d.volSteps) return d.volMax;
    return d.volMin + static_cast<int32_t>(step) * d.volRes;
}

uint32_t uac_value_step(const UsbAudioDevice& d, int32_t value) {
    if (value >= d.volMax) return d.volSteps - 1;
    if (value <= d.volMin) return 0;
    const uint32_t step = static_cast<uint32_t>((value - d.volMin + d.volRes / 2) / d.volRes);
    return step >= d.volSteps ? d.volSteps - 1 : step;
}

// Adds (or drops) the stream's isochronous OUT endpoint with Configure
// Endpoint. Context as Linux's xhci_endpoint_init for an isochronous
// endpoint: CErr 0 (isochronous TDs are never retried), Interval from
// bInterval, Max Burst = high speed's additional transactions, Max ESIT
// Payload = one service interval's bytes, which is also the average TRB
// length.
bool uac_configure_endpoint(UsbAudioDevice& d, const UacAlt& alt, bool add) {
    XHCIControllerState& state = *d.controller;
    XHCISlotState& slot = state.slots[d.slotId];
    const uint8_t dci = endpoint_dci(alt.endpoint);
    memset(slot.inputContext, 0, slot.inputContextPages * PMM::PAGE_SIZE);
    auto* control = input_control_context(state, slot);
    if (add) {
        control[1] = (1U << 0) | (1U << dci);
    } else {
        control[0] = 1U << dci;
        control[1] = 1U << 0;
    }
    populate_slot_context(state, slot, max_endpoint_context_dci(slot, add ? dci : 1));
    if (add) {
        auto* ep = input_endpoint_context(state, slot, dci);
        memset(ep, 0, state.contextSize);
        const uint32_t esit = static_cast<uint32_t>(alt.maxPacket) * alt.transactions;
        ep[0] = (static_cast<uint32_t>(uac_xhci_interval(slot.speedId, alt.interval)) << 16) |
            (((esit >> 16) & 0xFF) << 24);
        ep[1] = (static_cast<uint32_t>(XHCI_ENDPOINT_TYPE_ISOCH_OUT) << 3) |
            (static_cast<uint32_t>(alt.transactions - 1) << 8) |
            (static_cast<uint32_t>(alt.maxPacket) << 16);
        ep[2] = static_cast<uint32_t>(d.trbsPhys | 1U);   // DCS = 1: the fresh ring's cycle
        ep[3] = static_cast<uint32_t>(d.trbsPhys >> 32);
        ep[4] = (esit & 0xFFFF) | ((esit & 0xFFFF) << 16);
    }
    return command_configure_endpoint(state, d.slotId, slot.inputContextPhys, false);
}

void uac_ring_reset(UsbAudioDevice& d) {
    memset(d.trbs, 0, UAUDIO_RING_TRBS * sizeof(XHCITransferRequestBlock));
    auto& link = d.trbs[UAUDIO_RING_TRBS - 1];
    link.parameter = d.trbsPhys;
    link.status = 0;
    link.control = (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) | XHCI_LINK_TOGGLE_CYCLE;   // valid once written on a wrap
    d.enqueue = 0;
    d.cycle = true;
    d.tdHead = 0;
    d.tdCount = 0;
    d.trbsInFlight = 0;
}

// Queues the next TD: the next service interval's frames (rate / TDs per
// second, the remainder carried, so 44.1 kHz alternates 44 and 45 frames),
// straight out of the PCM ring. false when one lap of the ring (or the TRB
// ring) is already in flight.
bool uac_queue_td(UsbAudioDevice& d) {
    if (d.tdCount >= UAUDIO_MAX_TDS || d.trbsInFlight + UAUDIO_TD_MAX_TRBS >= UAUDIO_RING_TRBS - 8) {
        return false;
    }
    const uint64_t next = d.frac + d.rate;
    const uint32_t bytes = static_cast<uint32_t>(next / d.tdsPerSecond) * d.frameBytes;
    if (d.queuedBytes + bytes - d.doneBytes > d.ringBytes) {
        return false;
    }

    uint64_t segPhys[UAUDIO_TD_MAX_TRBS];
    uint32_t segLen[UAUDIO_TD_MAX_TRBS];
    uint32_t segments = 0;
    uint32_t offset = static_cast<uint32_t>(d.queuedBytes % d.ringBytes);
    uint32_t left = bytes;
    do {
        uint32_t len = left;
        if (len > d.ringBytes - offset) len = d.ringBytes - offset;
        const uint64_t phys = d.ringPhys + offset;
        const uint64_t toBoundary = 0x10000 - (phys & 0xFFFF);   // a TRB's buffer never crosses 64 KiB
        if (len > toBoundary) len = static_cast<uint32_t>(toBoundary);
        segPhys[segments] = phys;
        segLen[segments] = len;
        ++segments;
        left -= len;
        offset = (offset + len) % d.ringBytes;
    } while (left && segments < UAUDIO_TD_MAX_TRBS);
    if (left) {
        return false;   // cannot happen with packets of at most 3 KiB
    }

    const uint64_t start = d.queuedBytes;
    const uint64_t end = start + bytes;
    // The TD that ends a period (a boundary in (start, end]) interrupts.
    const bool ioc = bytes && start / d.periodBytes != end / d.periodBytes;
    const uint32_t maxPacket = d.alts[d.altIndex].maxPacket ? d.alts[d.altIndex].maxPacket : 1;
    const uint32_t packets = bytes ? (bytes + maxPacket - 1) / maxPacket : 1;

    const uint32_t first = d.enqueue;
    uint32_t firstControl = 0;
    uint32_t transferred = 0;
    for (uint32_t s = 0; s < segments; ++s) {
        const bool last = s + 1 == segments;
        // TD Size: packets left after this TRB (xHCI 4.11.2.4; Linux's
        // xhci_td_remainder), 0 on the last.
        uint32_t tdSize = 0;
        if (!last) {
            tdSize = packets - (transferred + segLen[s]) / maxPacket;
            if (tdSize > 31) tdSize = 31;
        }
        XHCITransferRequestBlock trb = {};
        trb.parameter = segPhys[s];
        trb.status = segLen[s] | (tdSize << 17);   // interrupter 0
        // First TRB: Isoch, SIA (TBC and TLBPC 0: full/high speed, one
        // burst); the rest Normal, chained.
        uint32_t control = s == 0 ? (XHCI_TRB_TYPE_ISOCH << XHCI_TRB_TYPE_SHIFT) | XHCI_TRB_SIA
                                  : (XHCI_TRB_TYPE_NORMAL << XHCI_TRB_TYPE_SHIFT);
        if (!last) control |= XHCI_TRB_CHAIN;
        if (last && ioc) control |= XHCI_TRB_IOC;
        control |= d.cycle ? XHCI_TRB_CYCLE : 0;
        if (s == 0) {
            // Handed to the xHC last, once the rest of the TD is written.
            firstControl = control;
            control ^= XHCI_TRB_CYCLE;
        }
        trb.control = control;
        d.trbs[d.enqueue] = trb;
        transferred += segLen[s];
        if (d.enqueue + 1 >= UAUDIO_RING_TRBS - 1) {
            auto& link = d.trbs[UAUDIO_RING_TRBS - 1];
            link.parameter = d.trbsPhys;
            link.status = 0;
            asm volatile("" ::: "memory");
            link.control = (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) | XHCI_LINK_TOGGLE_CYCLE |
                (last ? 0 : XHCI_TRB_CHAIN) | (d.cycle ? XHCI_TRB_CYCLE : 0);
            d.enqueue = 0;
            d.cycle = !d.cycle;
        } else {
            ++d.enqueue;
        }
    }
    asm volatile("" ::: "memory");
    *reinterpret_cast<volatile uint32_t*>(reinterpret_cast<uint8_t*>(&d.trbs[first]) + 12) = firstControl;

    UacTd& td = d.tds[(d.tdHead + d.tdCount) % UAUDIO_MAX_TDS];
    td.firstTrb = static_cast<uint16_t>(first);
    td.trbs = static_cast<uint8_t>(segments);
    td.endBytes = end;
    ++d.tdCount;
    d.trbsInFlight += segments;
    d.queuedBytes = end;
    d.frac = next % d.tdsPerSecond;
    return true;
}

uint32_t uac_fill(UsbAudioDevice& d) {
    uint32_t queued = 0;
    while (d.running && uac_queue_td(d)) ++queued;
    return queued;
}

void uac_doorbell(UsbAudioDevice& d) {
    asm volatile("" ::: "memory");
    mmio_write32(d.controller->doorbellBase, static_cast<uint32_t>(d.slotId) * 4, d.dci);
}

bool uac_td_contains(const UacTd& td, uint32_t index) {
    uint32_t at = td.firstTrb;
    for (uint8_t k = 0; k < td.trbs; ++k) {
        if (at == index) return true;
        at = at + 1 >= UAUDIO_RING_TRBS - 1 ? 0 : at + 1;
    }
    return false;
}

// The oldest `count` TDs are done (played, or skipped by the xHC).
void uac_complete(UsbAudioDevice& d, uint32_t count) {
    for (uint32_t k = 0; k < count && d.tdCount; ++k) {
        const UacTd& td = d.tds[d.tdHead];
        d.doneBytes = td.endBytes;
        d.trbsInFlight -= td.trbs;
        d.tdHead = (d.tdHead + 1) % UAUDIO_MAX_TDS;
        --d.tdCount;
    }
}

// One period interrupt for each period boundary the position passed.
void uac_report_periods(UsbAudioDevice& d) {
    const uint64_t periods = d.doneBytes / d.periodBytes;
    while (d.running && d.periods < periods) {
        ++d.periods;
        Audio::periodInterrupt(&d);
    }
}

bool uac_should_log(uint64_t count) {
    return count <= 4 || count % 1000 == 0;
}

// From drain_events: ring bookkeeping, the period interrupts and requeueing;
// never a command.
bool usb_audio_transfer_event(XHCIControllerState& state, uint8_t slotId, uint32_t endpointId,
                              const XHCITransferRequestBlock& event, uint32_t code) {
    for (UsbAudioDevice& d : g_usbAudio) {
        if (!d.present || d.controller != &state || d.slotId != slotId || !d.dci || endpointId != d.dci) {
            continue;
        }
        if (!d.running || !d.epConfigured) {
            return true;   // a stopped stream's last TD (Stopped) and the like
        }
        d.lastEventMs = time_get_uptime_ms();
        if (code == XHCI_COMPLETION_RING_UNDERRUN || code == XHCI_COMPLETION_RING_OVERRUN) {
            // The xHC ran out of TDs: every one queued was serviced (TDs
            // without IOC report nothing). Requeue and ring again.
            ++d.underruns;
            if (uac_should_log(d.underruns)) {
                UaLine().s(d.label).s(": ring underrun ").d(d.underruns).s(" after ").d(d.doneBytes).s(" bytes")
                    .end();
            }
            uac_complete(d, d.tdCount);
        } else if (code == XHCI_COMPLETION_STOPPED || code == XHCI_COMPLETION_STOPPED_LENGTH_INVALID ||
                   code == XHCI_COMPLETION_STOPPED_SHORT) {
            d.needsRestart = true;   // stopped behind our back: the tick restarts it
            return true;
        } else {
            const uint64_t pointer = event_trb_pointer(event);
            uint32_t found = UINT32_MAX;
            if (pointer >= d.trbsPhys && pointer < d.trbsPhys + (UAUDIO_RING_TRBS - 1) * sizeof(XHCITransferRequestBlock)) {
                const uint32_t index = static_cast<uint32_t>((pointer - d.trbsPhys) / sizeof(XHCITransferRequestBlock));
                for (uint32_t k = 0; k < d.tdCount; ++k) {
                    if (uac_td_contains(d.tds[(d.tdHead + k) % UAUDIO_MAX_TDS], index)) {
                        found = k;
                        break;
                    }
                }
            }
            if (code == XHCI_COMPLETION_MISSED_SERVICE) {
                if (uac_should_log(++d.missed)) {
                    UaLine().s(d.label).s(": missed service ").d(d.missed).end();
                }
            } else if (code != XHCI_COMPLETION_SUCCESS && code != XHCI_COMPLETION_SHORT_PACKET) {
                if (uac_should_log(++d.errors)) {
                    UaLine().s(d.label).s(": TD error ").d(d.errors).s(": cc=").d(code).s(" (")
                        .s(completion_code_name(code)).s(")").end();
                }
            }
            if (found != UINT32_MAX) {
                uac_complete(d, found + 1);
            }
        }
        uac_report_periods(d);
        if (uac_fill(d) || code == XHCI_COMPLETION_RING_UNDERRUN) {
            uac_doorbell(d);
        }
        return true;
    }
    return false;
}

// --- The IdrvAudioOps --------------------------------------------------------

UsbAudioDevice& uac_of(void* context) {
    return *static_cast<UsbAudioDevice*>(context);
}

int uac_pick_alt(const UsbAudioDevice& d, uint32_t rate, uint32_t channels) {
    for (uint8_t i = 0; i < d.altCount; ++i) {
        const UacAlt& alt = d.alts[i];
        if (uac_alt_usable(alt) && alt.channels == channels && uac_alt_has_rate(alt, rate)) {
            return i;
        }
    }
    return -1;
}

int ua_preferred_format(void* context, IdrvAudioConfig* config) {
    UsbAudioDevice& d = uac_of(context);
    if (!config) return IDRV_EINVAL;
    static constexpr uint32_t kRates[] = {48000, 44100, 96000, 32000, 24000, 22050, 16000, 11025, 8000};
    static constexpr uint32_t kChannels[] = {2, 1};
    for (uint32_t rate : kRates) {
        for (uint32_t channels : kChannels) {
            if (uac_pick_alt(d, rate, channels) >= 0) {
                config->rate = rate;
                config->channels = channels;
                config->format = IDRV_AUDIO_FORMAT_S16LE;
                return IDRV_OK;
            }
        }
    }
    for (uint8_t i = 0; i < d.altCount; ++i) {
        if (uac_alt_usable(d.alts[i])) {
            config->rate = d.alts[i].rates[0];
            config->channels = d.alts[i].channels;
            config->format = IDRV_AUDIO_FORMAT_S16LE;
            return IDRV_OK;
        }
    }
    return IDRV_ENODEV;
}

void ua_stop(void* context) {
    UsbAudioDevice& d = uac_of(context);
    if (!d.running) return;
    d.running = false;
    if (d.present && d.epConfigured && d.openAttach == d.attachCount) {
        XHCIControllerState& state = *d.controller;
        // Stop Endpoint (it fails harmlessly when the xHC had stopped it),
        // then move its dequeue pointer past everything queued.
        command_stop_endpoint(state, d.slotId, d.dci, false);
        command_set_tr_dequeue(state, d.slotId, d.dci,
                               d.trbsPhys + static_cast<uint64_t>(d.enqueue) * sizeof(XHCITransferRequestBlock), d.cycle);
    }
    d.tdHead = 0;
    d.tdCount = 0;
    d.trbsInFlight = 0;
}

void ua_close(void* context) {
    UsbAudioDevice& d = uac_of(context);
    if (!d.open) return;
    ua_stop(context);
    if (d.present && d.openAttach == d.attachCount) {
        const UacAlt& alt = d.alts[d.altIndex];
        if (d.epConfigured) {
            uac_configure_endpoint(d, alt, false);
        }
        if (d.present) {
            uac_set_interface(d, alt.interface, 0);
        }
        d.epConfigured = false;
        d.dci = 0;
    }
    if (d.ringPhys) {
        PMM::FreeFrames(d.ringPhys, d.ringPages);
    }
    d.ring = nullptr;
    d.ringPhys = 0;
    d.ringPages = 0;
    d.open = false;
    UaLine().s(d.label).s(": closed, ").d(d.periods).s(" periods, ").d(d.underruns).s(" ring underruns, ")
        .d(d.missed).s(" missed, ").d(d.errors).s(" errors").end();
}

int ua_open(void* context, const IdrvAudioConfig* config, void** ring) {
    UsbAudioDevice& d = uac_of(context);
    if (!config || !ring) return IDRV_EINVAL;
    *ring = nullptr;
    if (!d.present) return IDRV_ENODEV;
    if (d.open) return IDRV_EIO;   // one owner (the kernel's registry also says busy)
    const uint32_t frameBytes = config->channels * 2;
    if (config->format != IDRV_AUDIO_FORMAT_S16LE || !config->channels || !config->periodBytes ||
        config->periods < 2 || config->periods > 32 || config->periodBytes % frameBytes != 0 ||
        static_cast<uint64_t>(config->periodBytes) * config->periods > 4u * 1024 * 1024) {
        return IDRV_EINVAL;
    }
    const int altIndex = uac_pick_alt(d, config->rate, config->channels);
    if (altIndex < 0) {
        UaLine().s(d.label).s(": no alternate setting plays ").d(config->rate).s(" Hz ").d(config->channels)
            .s(" ch 16-bit").end();
        return IDRV_EINVAL;
    }
    const UacAlt& alt = d.alts[altIndex];
    const uint8_t exponent = uac_xhci_interval(d.speedId, alt.interval);
    uint32_t tdsPerSecond = 8000u >> exponent;
    if (!tdsPerSecond) tdsPerSecond = 1;
    const uint32_t maxTdBytes = (config->rate + tdsPerSecond - 1) / tdsPerSecond * frameBytes;
    if (maxTdBytes > static_cast<uint32_t>(alt.maxPacket) * alt.transactions) {
        UaLine().s(d.label).s(": ").d(maxTdBytes).s("-byte packets do not fit the endpoint's ")
            .d(alt.maxPacket).s(" x").d(alt.transactions).end();
        return IDRV_EINVAL;
    }

    const uint32_t ringBytes = config->periodBytes * config->periods;
    const uint32_t pages = static_cast<uint32_t>((ringBytes + PMM::PAGE_SIZE - 1) / PMM::PAGE_SIZE);
    // The kernel maps the ring into its writer (phys = virt - the direct
    // map's base): contiguous, page aligned, reached through the direct map.
    uint64_t phys = PMM::AllocFramesAbove(pages, PMM::KERNEL_HIGH_ALLOC_MIN);
    if (!phys) phys = PMM::AllocFrames(pages);
    if (!phys) return IDRV_ENOMEM;
    uint8_t* virt = reinterpret_cast<uint8_t*>(VMM::PhysToVirt(phys));
    memset(virt, 0, static_cast<size_t>(pages) * PMM::PAGE_SIZE);
    if (!d.trbs) {
        // Kept for good (the context is). Through the direct map, above the
        // low window a non-PIE program's image covers in the identity map.
        const uint32_t trbPages = pages_for_bytes(UAUDIO_RING_TRBS * sizeof(XHCITransferRequestBlock));
        uint64_t trbPhys = PMM::AllocFramesAbove(trbPages, PMM::KERNEL_HIGH_ALLOC_MIN);
        if (!trbPhys) trbPhys = PMM::AllocFrames(trbPages);
        if (!trbPhys) {
            PMM::FreeFrames(phys, pages);
            return IDRV_ENOMEM;
        }
        d.trbsPhys = trbPhys;
        d.trbs = reinterpret_cast<XHCITransferRequestBlock*>(VMM::PhysToVirt(trbPhys));
    }

    const uint32_t attach = d.attachCount;
    d.altIndex = static_cast<uint8_t>(altIndex);
    d.dci = endpoint_dci(alt.endpoint);
    d.rate = config->rate;
    d.channels = config->channels;
    d.frameBytes = frameBytes;
    d.periodBytes = config->periodBytes;
    d.ringBytes = ringBytes;
    d.tdsPerSecond = tdsPerSecond;
    d.ring = virt;
    d.ringPhys = phys;
    d.ringPages = pages;
    d.running = false;
    d.periods = 0;
    d.doneBytes = 0;
    d.queuedBytes = 0;
    d.underruns = d.missed = d.errors = d.restarts = 0;
    uac_ring_reset(d);
    d.open = true;
    d.openAttach = attach;

    // The endpoint first (bandwidth), then the alternate setting, as Linux's
    // usb_set_interface does; then the rate, where the endpoint has the control.
    const char* failed = nullptr;
    if (!uac_configure_endpoint(d, alt, true)) {
        failed = "configure endpoint";
    } else {
        d.epConfigured = true;
        if (!uac_set_interface(d, alt.interface, alt.alternate)) {
            failed = "SET_INTERFACE";
        }
    }
    if (!failed && d.present && d.attachCount == attach && (alt.csAttributes & UAC_EP_SAMPLING_FREQ)) {
        uint8_t rate[3] = {static_cast<uint8_t>(config->rate), static_cast<uint8_t>(config->rate >> 8),
                           static_cast<uint8_t>(config->rate >> 16)};
        if (!uac_request(d, 0x22, UAC_SET_CUR, UAC_EP_SAMPLING_FREQ << 8, alt.endpoint, rate, 3)) {
            UaLine().s(d.label).s(": SET_CUR sampling frequency failed (carrying on)").end();
        } else {
            uint8_t now[3] = {};
            if (uac_request(d, 0xA2, UAC_GET_CUR, UAC_EP_SAMPLING_FREQ << 8, alt.endpoint, now, 3)) {
                UaLine().s(d.label).s(": sampling frequency ").d(uac_u24(now)).s(" Hz").end();
            }
        }
    }
    if (!failed && (!d.present || d.attachCount != attach)) {
        failed = "the device went away";
    }
    if (failed) {
        UaLine().s(d.label).s(": open failed: ").s(failed).end();
        ua_close(context);
        return IDRV_EIO;
    }
    UaLine().s(d.label).s(": open ").d(d.rate).s(" Hz ").d(d.channels).s(" ch, interface ").d(alt.interface)
        .s(" alt ").d(alt.alternate).s(", endpoint ").hex(alt.endpoint, 2).s(" (dci ").d(d.dci).s("), ")
        .d(d.rate / d.tdsPerSecond * d.frameBytes).s(" B per TD, ").d(d.tdsPerSecond).s(" TDs/s, ring ")
        .d(config->periods).s(" x ").d(d.periodBytes).s(" B").end();
    *ring = virt;
    return IDRV_OK;
}

int ua_start(void* context) {
    UsbAudioDevice& d = uac_of(context);
    if (!d.present || !d.open || d.openAttach != d.attachCount || !d.epConfigured) return IDRV_EIO;
    if (d.running) return IDRV_OK;
    d.queuedBytes = 0;
    d.doneBytes = 0;
    d.periods = 0;
    d.frac = 0;
    d.tdHead = 0;
    d.tdCount = 0;
    d.trbsInFlight = 0;
    d.needsRestart = false;
    d.running = true;
    d.lastEventMs = time_get_uptime_ms();
    uac_fill(d);
    uac_doorbell(d);
    return IDRV_OK;
}

uint32_t ua_position(void* context) {
    UsbAudioDevice& d = uac_of(context);
    return d.open && d.ringBytes ? static_cast<uint32_t>(d.doneBytes % d.ringBytes) : 0;
}

uint64_t ua_periods_done(void* context) {
    return uac_of(context).periods;
}

int ua_volume_range(void* context, IdrvAudioVolumeRange* range, uint32_t* step, uint32_t* muted) {
    UsbAudioDevice& d = uac_of(context);
    if (!range) return IDRV_EINVAL;
    *range = {};
    if (d.hasVolume) {
        range->steps = d.volSteps;
        range->stepCentiDb = d.volStepCentiDb;
        range->zeroDbStep = d.volZeroStep;
    }
    range->hasMute = d.hasMute ? 1 : 0;
    if (step) *step = d.hasVolume ? d.volStep : 0;
    if (muted) *muted = d.muted ? 1 : 0;
    return IDRV_OK;
}

int ua_set_volume(void* context, uint32_t step, uint32_t mute) {
    UsbAudioDevice& d = uac_of(context);
    if (!d.hasVolume && !d.hasMute) return IDRV_EINVAL;
    if (d.hasVolume && step >= d.volSteps) step = d.volSteps - 1;
    if (!d.present) return IDRV_ENODEV;
    bool ok = true;
    if (d.hasVolume) {
        const int32_t value = uac_step_value(d, step);
        if (d.masterVolume) {
            ok = uac_fu_set(d, UAC_FU_VOLUME, 0, value) && ok;
        } else {
            for (uint8_t ch = 1; ch < 9; ++ch) {
                if (d.channelVolume & (1u << ch)) ok = uac_fu_set(d, UAC_FU_VOLUME, ch, value) && ok;
            }
        }
    }
    if (d.hasMute) {
        if (d.masterMute) {
            ok = uac_fu_set(d, UAC_FU_MUTE, 0, mute ? 1 : 0) && ok;
        } else {
            for (uint8_t ch = 1; ch < 9; ++ch) {
                if (d.channelMute & (1u << ch)) ok = uac_fu_set(d, UAC_FU_MUTE, ch, mute ? 1 : 0) && ok;
            }
        }
    }
    if (!ok) return IDRV_EIO;
    if (d.hasVolume) d.volStep = step;
    d.muted = mute != 0;
    return IDRV_OK;
}

uint32_t ua_jacks(void*) {
    return 0;   // a headset is not a jack
}

void ua_describe(void* context, char* text, uint32_t size) {
    const UsbAudioDevice& d = uac_of(context);
    if (!text || !size) return;
    uint32_t i = 0;
    for (; d.label[i] && i + 1 < size; ++i) text[i] = d.label[i];
    text[i] = '\0';
}

const IdrvAudioOps kUsbAudioOps = {
    "usb-audio",
    sizeof(IdrvAudioOps),
    0,
    ua_open,
    ua_start,
    ua_stop,
    ua_close,
    ua_position,
    ua_periods_done,
    ua_volume_range,
    ua_set_volume,
    ua_jacks,
    ua_describe,
    ua_preferred_format,
};

// Reads the feature unit's volume range and current settings.
void uac_read_volume(UsbAudioDevice& d) {
    d.hasVolume = false;
    d.hasMute = false;
    if (!d.featureUnit) {
        UaLine().s("no feature unit on the output path: no hardware volume").end();
        return;
    }
    if (d.masterVolume || d.channelVolume) {
        uint8_t channel = 0;
        if (!d.masterVolume) {
            while (channel < 9 && !(d.channelVolume & (1u << channel))) ++channel;
        }
        d.volumeChannel = channel;
        int32_t min = 0, max = 0, res = 0, cur = 0;
        if (uac_fu_get(d, UAC_GET_MIN, UAC_FU_VOLUME, channel, min) &&
            uac_fu_get(d, UAC_GET_MAX, UAC_FU_VOLUME, channel, max) &&
            uac_fu_get(d, UAC_GET_RES, UAC_FU_VOLUME, channel, res) &&
            uac_fu_get(d, UAC_GET_CUR, UAC_FU_VOLUME, channel, cur) && max > min) {
            // GET_RES is unsigned in practice; steps finer than 1/4 dB are
            // grouped, so the step stays a sensible size in centi-dB.
            int32_t step = res > 0 ? res : (res < 0 ? -res : 1);
            if (step < 64) step = (64 + step - 1) / step * step;
            d.volMin = min;
            d.volMax = max;
            d.volRes = step;
            d.volSteps = static_cast<uint32_t>((max - min) / step) + 1;
            d.volStepCentiDb = step * 100 / 256 > 0 ? step * 100 / 256 : 1;
            const int32_t zero = min >= 0 ? 0 : (0 - min) / step;
            d.volZeroStep = static_cast<uint32_t>(zero) >= d.volSteps ? d.volSteps - 1 : static_cast<uint32_t>(zero);
            d.volStep = uac_value_step(d, cur);
            d.hasVolume = true;
            UaLine line;
            line.s("volume: feature unit ").d(d.featureUnit);
            if (d.masterVolume) {
                line.s(" master");
            } else {
                line.s(" channel ").d(channel).s(" (each channel set alike)");
            }
            line.s(", ").db(min).s(" to ").db(max).s(" by ").db(res)
                .s(" (raw ").hex(static_cast<uint16_t>(min), 4).s("..").hex(static_cast<uint16_t>(max), 4)
                .s(" res ").hex(static_cast<uint16_t>(res), 4).s("): ").d(d.volSteps).s(" steps of ")
                .centi(d.volStepCentiDb).s(" dB, 0 dB at ").d(d.volZeroStep).s("; now ").db(cur).s(" = step ")
                .d(d.volStep).end();
        } else {
            UaLine().s("volume: feature unit ").d(d.featureUnit).s(" did not answer GET_MIN/MAX/RES/CUR (or an empty range): no hardware volume").end();
        }
    }
    if (d.masterMute || d.channelMute) {
        uint8_t channel = 0;
        if (!d.masterMute) {
            while (channel < 9 && !(d.channelMute & (1u << channel))) ++channel;
        }
        int32_t cur = 0;
        d.hasMute = true;
        if (uac_fu_get(d, UAC_GET_CUR, UAC_FU_MUTE, channel, cur)) {
            d.muted = cur != 0;
        }
        UaLine().s("mute: feature unit ").d(d.featureUnit).s(d.masterMute ? " master" : " per channel").s(", now ")
            .s(d.muted ? "on" : "off").end();
    }
}

// Enumeration found the device's configuration: is there an audio function
// to play through? Registers it (true) or leaves the device alone (false).
bool setup_usb_audio(XHCIControllerState& state, XHCISlotState& slot, const uint8_t* config, uint16_t total,
                     uint16_t vendor, uint16_t product, uint8_t productString, uint8_t serialString) {
    bool streaming = false;
    for (uint16_t o = 0; o + 9 <= total;) {
        const uint8_t len = config[o];
        if (len < 2 || o + len > total) break;
        if (config[o + 1] == USB_DESCRIPTOR_INTERFACE && config[o + 5] == USB_CLASS_AUDIO &&
            config[o + 6] == USB_AUDIO_SUBCLASS_STREAMING) {
            streaming = true;
        }
        o = static_cast<uint16_t>(o + len);
    }
    if (!streaming) return false;

    UaLine().s("device ").hex(vendor, 4).s(":").hex(product, 4).s(" slot ").d(slot.slotId).s(" root port ")
        .d(slot.rootPortId).s(" speed ").d(slot.speedId).s(" (").s(port_speed_name(slot.speedId)).s("), config ")
        .d(config[5]).s(", ").d(total).s(" bytes of descriptors").end();
    static UacParse parse;
    uac_parse(config, total, slot.speedId, parse);
    uint8_t usable = 0;
    for (uint8_t i = 0; i < parse.altCount; ++i) usable = static_cast<uint8_t>(usable + (uac_alt_usable(parse.alts[i]) ? 1 : 0));
    if (!parse.haveControl || usable == 0) {
        UaLine().s(parse.haveControl ? "no 16-bit PCM playback alternate setting: not used"
                                     : "no AudioControl interface: not used").end();
        return false;
    }

    // The playback path: from an output terminal that is not USB streaming
    // back to the streaming input terminal the first playable setting feeds.
    uint8_t link = 0;
    for (uint8_t i = 0; i < parse.altCount && !link; ++i) {
        if (uac_alt_usable(parse.alts[i])) link = parse.alts[i].terminalLink;
    }
    uint8_t path[8] = {};
    uint8_t pathLength = 0;
    for (uint8_t i = 0; i < parse.entityCount && !pathLength; ++i) {
        const UacEntity& e = parse.entities[i];
        if (e.subtype == UAC_OUTPUT_TERMINAL && (e.terminalType >> 8) != 0x01) {
            pathLength = uac_path(parse, e.id, link, path, 0);
        }
    }
    uint8_t featureUnit = 0;
    const UacEntity* fu = nullptr;
    {
        UaLine line;
        line.s("playback path:");
        if (!pathLength) line.s(" none found from terminal ").d(link);
        for (uint8_t k = pathLength; k-- > 0;) {
            const UacEntity* e = uac_entity(parse, path[k]);
            line.s(k + 1 == pathLength ? " " : " -> ");
            if (!e) {
                line.s("?").d(path[k]);
                continue;
            }
            switch (e->subtype) {
                case UAC_INPUT_TERMINAL: line.s("input terminal "); break;
                case UAC_OUTPUT_TERMINAL: line.s("output terminal "); break;
                case UAC_FEATURE_UNIT: line.s("feature unit "); break;
                case UAC_MIXER_UNIT: line.s("mixer unit "); break;
                case UAC_SELECTOR_UNIT: line.s("selector unit "); break;
                default: line.s("unit "); break;
            }
            line.d(e->id);
            if (e->subtype == UAC_OUTPUT_TERMINAL) line.s(" (").s(uac_terminal_name(e->terminalType)).s(")");
        }
        line.end();
    }
    for (uint8_t k = 0; k < pathLength && !featureUnit; ++k) {   // the one nearest the output
        const UacEntity* e = uac_entity(parse, path[k]);
        if (!e || e->subtype != UAC_FEATURE_UNIT) continue;
        bool any = false;
        for (uint8_t c = 0; c < e->controlCount; ++c) any = any || (e->controls[c] & 3);
        if (any) {
            featureUnit = e->id;
            fu = e;
        }
    }

    char label[64] = {};
    char serial[32] = {};
    if (!usb_read_string(state, slot, productString, label, sizeof(label))) {
        static constexpr char kHex[] = "0123456789abcdef";
        const char* prefix = "USB audio ";
        size_t n = 0;
        while (prefix[n]) {
            label[n] = prefix[n];
            ++n;
        }
        for (int shift = 12; shift >= 0; shift -= 4) label[n++] = kHex[(vendor >> shift) & 0xF];
        label[n++] = ':';
        for (int shift = 12; shift >= 0; shift -= 4) label[n++] = kHex[(product >> shift) & 0xF];
        label[n] = '\0';
    }
    usb_read_string(state, slot, serialString, serial, sizeof(serial));

    // Its context: the one this device had before (unplugged and back: the
    // same serial, else the same vendor:product, as a headset plugged into
    // another port; QEMU's serial is the port path), else a fresh one, else
    // any that is gone.
    UsbAudioDevice* d = nullptr;
    for (UsbAudioDevice& c : g_usbAudio) {
        if (c.used && !c.present && c.vendor == vendor && c.product == product && strcmp(c.serial, serial) == 0) {
            d = &c;
            break;
        }
    }
    for (UsbAudioDevice& c : g_usbAudio) {
        if (!d && c.used && !c.present && c.vendor == vendor && c.product == product) d = &c;
    }
    for (UsbAudioDevice& c : g_usbAudio) {
        if (!d && !c.used) d = &c;
    }
    for (UsbAudioDevice& c : g_usbAudio) {
        if (!d && !c.present) d = &c;
    }
    if (!d) {
        UaLine().s(label).s(": no free audio context (").d(UAUDIO_DEVICES).s(" in use): not used").end();
        return false;
    }

    // A stream left open from before the unplug keeps its ring until its
    // owner closes it; nothing of it touches this attachment.
    d->running = false;
    d->epConfigured = false;
    d->needsRestart = false;
    d->dci = 0;
    d->controller = &state;
    d->slotId = slot.slotId;
    d->rootPortId = slot.rootPortId;
    d->speedId = slot.speedId;
    d->vendor = vendor;
    d->product = product;
    memcpy(d->serial, serial, sizeof(d->serial));
    memcpy(d->label, label, sizeof(d->label));
    d->acInterface = parse.acInterface;
    d->altCount = parse.altCount;
    memcpy(d->alts, parse.alts, sizeof(d->alts));
    d->featureUnit = featureUnit;
    d->masterVolume = d->masterMute = false;
    d->channelVolume = d->channelMute = 0;
    if (fu) {
        d->masterVolume = fu->controlCount > 0 && (fu->controls[0] & UAC_FU_VOLUME) != 0;
        d->masterMute = fu->controlCount > 0 && (fu->controls[0] & UAC_FU_MUTE) != 0;
        for (uint8_t c = 1; c < fu->controlCount && c < 9; ++c) {
            if (fu->controls[c] & 2) d->channelVolume = static_cast<uint16_t>(d->channelVolume | (1u << c));
            if (fu->controls[c] & 1) d->channelMute = static_cast<uint16_t>(d->channelMute | (1u << c));
        }
    }
    d->present = true;   // the class requests below go through uac_request
    uac_read_volume(*d);
    if (!d->present) {
        return false;   // its port changed while we asked (unplugged again)
    }
    ++d->attachCount;
    d->used = true;

    IdrvAudioConfig preferred = {};
    ua_preferred_format(d, &preferred);
    UaLine().s(label).s(serial[0] ? " (serial " : "").s(serial).s(serial[0] ? ")" : "").s(": playback ready, prefers ")
        .d(preferred.rate).s(" Hz ").d(preferred.channels).s(" ch 16-bit").end();
    if (!Audio::registerDevice(&kUsbAudioOps, d)) {
        UaLine().s(label).s(": the audio registry is full").end();
        d->present = false;
        return false;
    }
    return true;
}

// The root port changed (unplugged, or about to be enumerated again): the
// audio devices on it are gone. Their slots are disabled so nothing touches
// them again; the next enumeration starts in a fresh one.
void usb_audio_port_gone(XHCIControllerState& state, uint8_t rootPortId) {
    for (UsbAudioDevice& d : g_usbAudio) {
        if (!d.present || d.controller != &state || d.rootPortId != rootPortId) {
            continue;
        }
        const uint8_t slotId = d.slotId;
        d.present = false;
        d.running = false;
        d.epConfigured = false;
        d.dci = 0;
        UaLine().s(d.label).s(": gone from port ").d(rootPortId).s(d.open ? " (its stream was open)" : "").end();
        Audio::unregisterDevice(&d);
        XHCISlotState& slot = state.slots[slotId];
        if (slot.allocated) {
            if (command_disable_slot(state, slotId)) {
                state.dcbaa[slotId] = 0;
            }
            slot.allocated = false;
            slot.usable = false;
            slot.configured = false;
        }
    }
}

// From the tick's poll (never inside drain_events): restarts a stream whose
// endpoint stopped completing TDs.
void usb_audio_service() {
    for (UsbAudioDevice& d : g_usbAudio) {
        if (!d.present || !d.running || !d.epConfigured) continue;
        const uint64_t now = time_get_uptime_ms();
        if (!d.needsRestart && now - d.lastEventMs < UAUDIO_STALL_MS) continue;
        XHCIControllerState& state = *d.controller;
        XHCISlotState& slot = state.slots[d.slotId];
        const uint32_t epState = output_endpoint_context(state, slot, d.dci)[0] & 7;
        ++d.restarts;
        if (uac_should_log(d.restarts)) {
            UaLine().s(d.label).s(": no completion for ").d(now - d.lastEventMs).s(" ms (endpoint state ")
                .d(epState).s("), restarting the stream (").d(d.restarts).s(")").end();
        }
        d.running = false;   // its Stopped event is not a completion
        if (epState == 2) {
            command_reset_endpoint(state, d.slotId, d.dci, false);
        } else if (epState == 1) {
            command_stop_endpoint(state, d.slotId, d.dci, false);
        }
        command_set_tr_dequeue(state, d.slotId, d.dci,
                               d.trbsPhys + static_cast<uint64_t>(d.enqueue) * sizeof(XHCITransferRequestBlock), d.cycle);
        if (!d.present || !d.epConfigured) continue;   // unplugged meanwhile
        d.running = true;
        d.needsRestart = false;
        d.lastEventMs = time_get_uptime_ms();
        uac_complete(d, d.tdCount);   // what was queued is lost: the position moves past it
        uac_report_periods(d);
        uac_fill(d);
        uac_doorbell(d);
    }
}

// ---------------------------------------------------------------------------
// USB devices for driver modules (IdrvKernelApi usb*, plans/linux-ethernet.md
// step 5: Linux's USB drivers through the layer's USB core). Enumeration
// keeps a record of each device no built-in driver took (no keyboard, mouse,
// hub or audio function) with all its configuration descriptors; a device
// only the built-in CDC-ECM driver would take waits for the boot modules
// (usbmod::settle, after ModuleLoader's scan), so a module (Linux's
// cdc_ether, r8152 ...) is asked first. Records are offered to the modules'
// probe() from the tick (umod_service), never from inside the event ring:
// a module may be in the middle of a call of its own then.
//
// A module's transfers are bulk and interrupt TDs on rings of the device's
// endpoints, split at page boundaries (the buffer is kernel memory, not
// necessarily contiguous); their events are matched here, turned into
// completions with Linux's status codes and kept until the module reaps
// them (usbReap, which reads the controller's events first, as the module
// runs with interrupts off). A halted endpoint stays so until usbClearHalt;
// a cancelled TD's TRBs become No-Ops behind a Stop Endpoint.
// Everything runs under the big kernel lock.
// ---------------------------------------------------------------------------

constexpr uint32_t UMOD_MAX_DEVICES = 8;
constexpr uint32_t UMOD_MAX_DRIVERS = 8;
constexpr uint32_t UMOD_TDS = 64;            // queued transfers per endpoint
constexpr uint32_t UMOD_DONE = 256;          // completions waiting per device
constexpr uint32_t UMOD_MAX_CONFIG_BYTES = 4096;
constexpr uint32_t XHCI_TRB_TYPE_NOOP_TRANSFER = 8;
constexpr uint32_t XHCI_COMPLETION_DATA_BUFFER = 2;
constexpr uint32_t XHCI_COMPLETION_BABBLE = 3;
constexpr uint32_t XHCI_COMPLETION_USB_TRANSACTION = 4;
constexpr uint32_t XHCI_COMPLETION_STALL = 6;
constexpr uint8_t XHCI_ENDPOINT_TYPE_INTERRUPT_OUT = 3;
constexpr int UMOD_ENOENT = -2;
constexpr int UMOD_ENOMEM = -12;
constexpr int UMOD_EBUSY = -16;
constexpr int UMOD_EINVAL = -22;
constexpr int UMOD_EPIPE = -32;
constexpr int UMOD_ENOTSUP = -95;
constexpr int UMOD_EPROTO = -71;
constexpr int UMOD_EOVERFLOW = -75;
constexpr int UMOD_ECONNRESET = -104;
constexpr int UMOD_ESHUTDOWN = -108;
constexpr int UMOD_ETIMEDOUT = -110;

struct UmodTd {
    void* cookie;
    uint32_t firstIndex;
    uint32_t trbs;
    uint32_t length;
    bool queued;
};

struct UmodEndpoint {
    bool configured;
    bool halted;
    uint8_t address;
    uint8_t attributes;
    uint16_t maxPacket;
    XHCIRing ring;
    uint32_t trbsUsed;
    UmodTd tds[UMOD_TDS];
    uint8_t trbTd[XHCI_TRANSFER_RING_TRBS];       // TD slot + 1 of each TRB, 0 for none
    uint32_t trbOffset[XHCI_TRANSFER_RING_TRBS];  // where the TRB's bytes start in its TD
    uint32_t trbLength[XHCI_TRANSFER_RING_TRBS];
    uint32_t order[UMOD_TDS];                     // TD slots in submission order
    uint32_t orderHead;
    uint32_t orderCount;
};

struct UmodDevice {
    bool present;
    bool gone;
    bool builtin;          // a built-in driver (audio, CDC-ECM) has it
    bool deferredEcm;      // the built-in CDC-ECM driver takes it unless a module does
    bool offerPending;     // modules have not all been asked yet
    bool eventPending;     // its owner has completions it has not heard of
    int owner;             // driver index, or -1
    XHCIControllerState* controller;
    uint8_t slotId;
    uint8_t rootPortId;
    uint8_t configValue;
    uint8_t altOf[32];
    IdrvUsbDeviceInfo info;
    uint8_t* configs[IDRV_USB_MAX_CONFIGS];
    UmodEndpoint* endpoints[32];                  // by DCI
    IdrvUsbCompletion done[UMOD_DONE];
    uint32_t doneHead;
    uint32_t doneCount;
    uint32_t doneLost;
};

struct UmodDriver {
    const IdrvUsbDriverOps* ops;
    void* context;
};

UmodDevice g_umod[UMOD_MAX_DEVICES] = {};
UmodDriver g_umodDrivers[UMOD_MAX_DRIVERS] = {};
uint32_t g_umodDriverCount = 0;
bool g_umodSettled = false;    // the boot modules are loaded

UmodDevice* umod_of(void* handle) {
    UmodDevice* d = static_cast<UmodDevice*>(handle);
    if (d < &g_umod[0] || d >= &g_umod[UMOD_MAX_DEVICES] || !d->present) {
        return nullptr;
    }
    return d;
}

UmodDevice* umod_by_slot(XHCIControllerState& state, uint8_t slotId) {
    for (UmodDevice& d : g_umod) {
        if (d.present && d.controller == &state && d.slotId == slotId) {
            return &d;
        }
    }
    return nullptr;
}

uint8_t umod_linux_speed(uint8_t speedId) {
    switch (speedId) {
    case 1: return 2;   // full
    case 2: return 1;   // low
    case 3: return 3;   // high
    case 4: return 5;   // super
    case 5: return 6;   // super+
    default: return 0;
    }
}

void umod_complete(UmodDevice& d, void* cookie, int32_t status, uint32_t actual) {
    if (d.doneCount >= UMOD_DONE) {
        ++d.doneLost;   // the module stopped reaping: its transfer is lost
        return;
    }
    IdrvUsbCompletion& c = d.done[(d.doneHead + d.doneCount) % UMOD_DONE];
    c.cookie = cookie;
    c.status = status;
    c.actual = actual;
    ++d.doneCount;
}

void umod_ring_reset(UmodEndpoint& ep) {
    memset(ep.ring.trbs, 0, XHCI_TRANSFER_RING_TRBS * sizeof(XHCITransferRequestBlock));
    auto& link = ep.ring.trbs[XHCI_TRANSFER_RING_TRBS - 1];
    link.parameter = ep.ring.phys;
    link.control = (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) | XHCI_LINK_TOGGLE_CYCLE;
    ep.ring.enqueue = 0;
    ep.ring.cycle = true;
    ep.trbsUsed = 0;
    memset(ep.trbTd, 0, sizeof(ep.trbTd));
}

// Ends a TD: its completion queued, its TRBs given back.
void umod_finish_td(UmodDevice& d, UmodEndpoint& ep, uint32_t slot, int32_t status, uint32_t actual) {
    UmodTd& td = ep.tds[slot];
    if (!td.queued) {
        return;
    }
    td.queued = false;
    uint32_t index = td.firstIndex;
    for (uint32_t i = 0; i < td.trbs; ++i) {
        if (ep.trbTd[index] == slot + 1) {
            ep.trbTd[index] = 0;
        }
        index = index + 1 >= XHCI_TRANSFER_RING_TRBS - 1 ? 0 : index + 1;
    }
    ep.trbsUsed = ep.trbsUsed >= td.trbs ? ep.trbsUsed - td.trbs : 0;
    // out of the submission order (usually its head)
    for (uint32_t i = 0; i < ep.orderCount; ++i) {
        const uint32_t at = (ep.orderHead + i) % UMOD_TDS;
        if (ep.order[at] != slot) {
            continue;
        }
        for (uint32_t j = i; j + 1 < ep.orderCount; ++j) {
            ep.order[(ep.orderHead + j) % UMOD_TDS] = ep.order[(ep.orderHead + j + 1) % UMOD_TDS];
        }
        --ep.orderCount;
        break;
    }
    umod_complete(d, td.cookie, status, actual);
}

void umod_finish_all(UmodDevice& d, UmodEndpoint& ep, int32_t status) {
    while (ep.orderCount > 0) {
        umod_finish_td(d, ep, ep.order[ep.orderHead], status, 0);
    }
}

int32_t umod_status_of(uint32_t code) {
    switch (code) {
    case XHCI_COMPLETION_SUCCESS:
    case XHCI_COMPLETION_SHORT_PACKET:
        return 0;
    case XHCI_COMPLETION_STALL:
        return UMOD_EPIPE;
    case XHCI_COMPLETION_BABBLE:
        return UMOD_EOVERFLOW;
    default:
        return UMOD_EPROTO;   // transaction and data buffer errors and the rest
    }
}

bool umod_transfer_event(XHCIControllerState& state, uint8_t slotId, uint32_t endpointId,
                         const XHCITransferRequestBlock& event, uint32_t code) {
    UmodDevice* d = umod_by_slot(state, slotId);
    if (!d || endpointId >= 32 || !d->endpoints[endpointId]) {
        return false;
    }
    UmodEndpoint& ep = *d->endpoints[endpointId];
    if (code == XHCI_COMPLETION_STOPPED || code == XHCI_COMPLETION_STOPPED_LENGTH_INVALID) {
        return true;   // a Stop Endpoint's: the TD resumes, or usbCancel ended it
    }
    const uint32_t index = ring_index_of(ep.ring, event_trb_pointer(event));
    if (index == UINT32_MAX || ep.trbTd[index] == 0) {
        return true;
    }
    const uint32_t slot = ep.trbTd[index] - 1u;
    const uint32_t residual = event.status & XHCI_TRANSFER_EVENT_LENGTH_MASK;
    const uint32_t trbDone = residual < ep.trbLength[index] ? ep.trbLength[index] - residual : 0;
    const int32_t status = umod_status_of(code);
    const uint32_t actual = status == 0 ? ep.trbOffset[index] + trbDone : ep.trbOffset[index];
    if (status != 0) {
        ep.halted = true;   // every error but a short packet halts the endpoint
    }
    umod_finish_td(*d, ep, slot, status, actual);
    d->eventPending = true;
    return true;
}

// The device on that root port went: its transfers end, and the module hears
// of it from usbReap (-ESHUTDOWN); a record nobody took is dropped now.
void umod_release_resources(UmodDevice& d);
void umod_port_gone(XHCIControllerState& state, uint8_t rootPortId) {
    for (UmodDevice& d : g_umod) {
        if (!d.present || d.gone || d.controller != &state || d.rootPortId != rootPortId) {
            continue;
        }
        d.gone = true;
        d.eventPending = true;
        for (UmodEndpoint* ep : d.endpoints) {
            if (ep) umod_finish_all(d, *ep, UMOD_ESHUTDOWN);
        }
        log_str("[usb] module device slot=");
        log_dec(d.slotId);
        log_str(" gone\n");
        if (d.owner < 0) {
            umod_release_resources(d);
        }
    }
}

void umod_release_resources(UmodDevice& d) {
    for (UmodEndpoint*& ep : d.endpoints) {
        if (!ep) continue;
        if (ep->ring.trbs) {
            PMM::FreeFrames(ep->ring.phys, pages_for_bytes(XHCI_TRANSFER_RING_TRBS * sizeof(XHCITransferRequestBlock)));
        }
        kfree(ep);
        ep = nullptr;
    }
    for (uint8_t*& c : d.configs) {
        if (c) kfree(c);
        c = nullptr;
    }
    d = {};
    d.owner = -1;
}

// Reads every configuration (at most IDRV_USB_MAX_CONFIGS) of a device into a
// new record. Null when the table is full or the reads fail.
UmodDevice* umod_add(XHCIControllerState& state, XHCISlotState& slot, uint8_t rootPortId,
                     const uint8_t deviceDescriptor[18]) {
    UmodDevice* d = umod_by_slot(state, slot.slotId);
    if (d) {
        umod_release_resources(*d);   // a stale record of an earlier device in this slot
    }
    d = nullptr;
    for (UmodDevice& candidate : g_umod) {
        if (!candidate.present) {
            d = &candidate;
            break;
        }
    }
    if (!d) {
        return nullptr;
    }
    *d = {};
    d->owner = -1;
    d->controller = &state;
    d->slotId = slot.slotId;
    d->rootPortId = rootPortId;
    d->info.size = sizeof(IdrvUsbDeviceInfo);
    d->info.speed = umod_linux_speed(slot.speedId);
    d->info.bus = 1;
    for (uint8_t i = 0; i < XHCI_MAX_TRACKED_CONTROLLERS; ++i) {
        if (&g_controllers[i] == &state) d->info.bus = static_cast<uint8_t>(i + 1);
    }
    d->info.address = slot.slotId;
    d->info.port = rootPortId;
    d->info.route = slot.routeString;
    memcpy(d->info.descriptor, deviceDescriptor, 18);
    const uint8_t count = deviceDescriptor[17] < IDRV_USB_MAX_CONFIGS ? deviceDescriptor[17] : IDRV_USB_MAX_CONFIGS;
    for (uint8_t index = 0; index < count; ++index) {
        uint8_t header[9] = {};
        if (!get_descriptor_at(state, slot, USB_DESCRIPTOR_CONFIGURATION, index, 0, sizeof(header), header)) {
            break;
        }
        uint32_t total = static_cast<uint32_t>(header[2] | (header[3] << 8));
        if (total < sizeof(header)) {
            break;
        }
        if (total > UMOD_MAX_CONFIG_BYTES) {
            total = UMOD_MAX_CONFIG_BYTES;
        }
        uint8_t* config = static_cast<uint8_t*>(kmalloc(total));
        if (!config) {
            break;
        }
        memset(config, 0, total);
        if (!get_descriptor_at(state, slot, USB_DESCRIPTOR_CONFIGURATION, index, 0, static_cast<uint16_t>(total), config)) {
            kfree(config);
            break;
        }
        d->configs[index] = config;
        d->info.configs[index] = config;
        d->info.configLengths[index] = static_cast<uint16_t>(total);
        d->info.configCount = static_cast<uint8_t>(index + 1);
    }
    d->present = true;
    d->offerPending = true;
    return d;
}

// Whether a configuration of the device has a CDC Ethernet (ECM) control
// interface: the built-in driver's (class 2, subclass 6).
bool umod_has_ecm(const UmodDevice& d) {
    for (uint8_t c = 0; c < d.info.configCount; ++c) {
        const uint8_t* p = d.configs[c];
        const uint32_t total = d.info.configLengths[c];
        for (uint32_t off = 0; off + 2 <= total && p[off] >= 2; off += p[off]) {
            if (p[off + 1] == USB_DESCRIPTOR_INTERFACE && p[off] >= 9 && p[off + 5] == 0x02 && p[off + 6] == 0x06) {
                return true;
            }
        }
    }
    return false;
}

const uint8_t* umod_current_config(const UmodDevice& d, uint32_t* total) {
    for (uint8_t c = 0; c < d.info.configCount; ++c) {
        if (d.configs[c] && d.configs[c][5] == d.configValue) {
            *total = d.info.configLengths[c];
            return d.configs[c];
        }
    }
    return nullptr;
}

// Calls fn(endpoint descriptor, its SuperSpeed companion or null) for each
// endpoint of interface `number`'s alternate setting `alt`. False when the
// configuration has no such alternate setting.
template <typename Fn>
bool umod_for_endpoints(const uint8_t* config, uint32_t total, uint8_t number, uint8_t alt, Fn fn) {
    bool inside = false, found = false;
    for (uint32_t off = 0; off + 2 <= total && config[off] >= 2; off += config[off]) {
        const uint8_t len = config[off], type = config[off + 1];
        if (type == USB_DESCRIPTOR_INTERFACE && len >= 9) {
            inside = config[off + 2] == number && config[off + 3] == alt;
            found = found || inside;
        } else if (type == USB_DESCRIPTOR_ENDPOINT && len >= 7 && inside) {
            const uint32_t next = off + len;
            const uint8_t* companion = (next + 6 <= total && config[next + 1] == 0x30) ? config + next : nullptr;
            fn(config + off, companion);
        }
    }
    return found;
}

// The endpoint's input context, and a ring for it (kept across configurations).
bool umod_add_endpoint(UmodDevice& d, XHCISlotState& slot, const uint8_t* desc, const uint8_t* companion,
                       uint32_t& addFlags, uint8_t& maxDci) {
    XHCIControllerState& state = *d.controller;
    const uint8_t address = desc[2];
    const uint8_t attributes = desc[3] & 0x3;
    if (attributes == 1 || attributes == 0) {
        return true;   // isochronous (and control) endpoints are not offered
    }
    const uint8_t dci = endpoint_dci(address);
    UmodEndpoint*& ep = d.endpoints[dci];
    if (!ep) {
        ep = static_cast<UmodEndpoint*>(kmalloc(sizeof(UmodEndpoint)));
        if (!ep) return false;
        memset(ep, 0, sizeof(UmodEndpoint));
        if (!ring_allocate(ep->ring)) {
            kfree(ep);
            ep = nullptr;
            return false;
        }
    }
    umod_finish_all(d, *ep, UMOD_ESHUTDOWN);
    umod_ring_reset(*ep);
    const uint16_t raw = static_cast<uint16_t>(desc[4] | (desc[5] << 8));
    ep->address = address;
    ep->attributes = attributes;
    ep->maxPacket = static_cast<uint16_t>(raw & 0x7FF);
    ep->halted = false;
    ep->configured = true;
    const bool in = (address & 0x80) != 0;
    uint8_t xhciType;
    if (attributes == 2) {
        xhciType = in ? XHCI_ENDPOINT_TYPE_BULK_IN : XHCI_ENDPOINT_TYPE_BULK_OUT;
    } else {
        xhciType = in ? XHCI_ENDPOINT_TYPE_INTERRUPT_IN : XHCI_ENDPOINT_TYPE_INTERRUPT_OUT;
    }
    uint32_t maxBurst = 0;
    if (companion) {
        maxBurst = companion[2];
    } else if (slot.speedId == 3 && attributes == 3) {
        maxBurst = (raw >> 11) & 0x3;   // high-speed interrupt: extra transactions per microframe
    }
    auto* ctx = input_endpoint_context(state, slot, dci);
    memset(ctx, 0, state.contextSize);
    if (attributes == 3) {
        ctx[0] = static_cast<uint32_t>(xhci_interrupt_interval(slot.speedId, desc[6] ? desc[6] : 1)) << 16;
    }
    ctx[1] = (3U << 1) | (static_cast<uint32_t>(xhciType) << 3) | (maxBurst << 8) |
        (static_cast<uint32_t>(ep->maxPacket) << 16);
    ctx[2] = static_cast<uint32_t>(ep->ring.phys | 1U);
    ctx[3] = static_cast<uint32_t>(ep->ring.phys >> 32);
    if (attributes == 3) {
        const uint32_t esit = static_cast<uint32_t>(ep->maxPacket) * (maxBurst + 1);
        ctx[4] = ep->maxPacket | (esit << 16);
    } else {
        ctx[4] = 3072;   // average TRB length of bulk transfers
    }
    addFlags |= 1U << dci;
    if (dci > maxDci) maxDci = dci;
    return true;
}

uint8_t umod_max_configured_dci(const UmodDevice& d) {
    uint8_t maxDci = 1;
    for (uint8_t dci = 2; dci < 32; ++dci) {
        if (d.endpoints[dci] && d.endpoints[dci]->configured) maxDci = dci;
    }
    return maxDci;
}

int umod_control(UmodDevice& d, uint8_t requestType, uint8_t request, uint16_t value, uint16_t index,
                 void* data, uint16_t length, uint32_t timeoutMs) {
    if (d.gone) return UMOD_ESHUTDOWN;
    if (length > XHCI_MAX_CONTROL_TRANSFER_BYTES) return UMOD_EINVAL;
    XHCISlotState& slot = d.controller->slots[d.slotId];
    UsbSetupPacket setup = {};
    setup.requestType = requestType;
    setup.request = request;
    setup.value = value;
    setup.index = index;
    setup.length = length;
    uint32_t actual = 0;
    if (xhci_control_transfer(*d.controller, slot, setup, data, length, timeoutMs ? timeoutMs : XHCI_TRANSFER_TIMEOUT_MS,
                              &actual)) {
        return static_cast<int>(actual);
    }
    if (d.gone) return UMOD_ESHUTDOWN;
    const uint32_t code = slot.lastTransferCompletionCode;
    if (code == XHCI_COMPLETION_STALL) return UMOD_EPIPE;
    if (code == 0) return UMOD_ETIMEDOUT;
    return umod_status_of(code) ? umod_status_of(code) : UMOD_EPROTO;
}

// Each endpoint of the configuration's alternate settings 0 (or the
// endpoints of every interface dropped first when deconfiguring).
int umod_set_configuration(UmodDevice& d, uint8_t value) {
    if (d.gone) return UMOD_ESHUTDOWN;
    XHCIControllerState& state = *d.controller;
    XHCISlotState& slot = state.slots[d.slotId];
    // Drop whatever the module (or a built-in driver) had configured.
    bool any = false;
    for (UmodEndpoint* ep : d.endpoints) {
        if (ep && ep->configured) {
            umod_finish_all(d, *ep, UMOD_ESHUTDOWN);
            ep->configured = false;
            any = true;
        }
    }
    if (any || slot.configured) {
        command_configure_endpoint(state, d.slotId, slot.inputContextPhys, true);
    }
    const int sent = umod_control(d, 0x00, USB_REQUEST_SET_CONFIGURATION, value, 0, nullptr, 0, 0);
    if (sent < 0) return sent;
    d.configValue = value;
    memset(d.altOf, 0, sizeof(d.altOf));
    slot.configured = value != 0;
    if (value == 0) return 0;
    uint32_t total = 0;
    const uint8_t* config = umod_current_config(d, &total);
    if (!config) return UMOD_EINVAL;
    memset(slot.inputContext, 0, slot.inputContextPages * PMM::PAGE_SIZE);
    uint32_t addFlags = 1U;
    uint8_t maxDci = 1;
    bool ok = true;
    for (uint32_t off = 0; off + 2 <= total && config[off] >= 2; off += config[off]) {
        if (config[off + 1] == USB_DESCRIPTOR_INTERFACE && config[off] >= 9 && config[off + 3] == 0) {
            umod_for_endpoints(config, total, config[off + 2], 0, [&](const uint8_t* e, const uint8_t* c) {
                ok = ok && umod_add_endpoint(d, slot, e, c, addFlags, maxDci);
            });
        }
    }
    if (!ok) return UMOD_ENOMEM;
    if (addFlags == 1U) return 0;   // no endpoints but ep0
    input_control_context(state, slot)[1] = addFlags;
    populate_slot_context(state, slot, maxDci);
    if (!command_configure_endpoint(state, d.slotId, slot.inputContextPhys, false)) {
        log_str("[usb] module device: configure endpoint failed\n");
        return UMOD_EPROTO;
    }
    return 0;
}

int umod_set_interface(UmodDevice& d, uint8_t number, uint8_t alt) {
    if (d.gone) return UMOD_ESHUTDOWN;
    if (number >= 32) return UMOD_EINVAL;
    XHCIControllerState& state = *d.controller;
    XHCISlotState& slot = state.slots[d.slotId];
    uint32_t total = 0;
    const uint8_t* config = umod_current_config(d, &total);
    if (!config) return UMOD_EINVAL;
    memset(slot.inputContext, 0, slot.inputContextPages * PMM::PAGE_SIZE);
    uint32_t dropFlags = 0, addFlags = 1U;
    uint8_t maxDci = 1;
    umod_for_endpoints(config, total, number, d.altOf[number], [&](const uint8_t* e, const uint8_t*) {
        const uint8_t dci = endpoint_dci(e[2]);
        UmodEndpoint* ep = d.endpoints[dci];
        if (ep && ep->configured) {
            umod_finish_all(d, *ep, UMOD_ESHUTDOWN);
            ep->configured = false;
            dropFlags |= 1U << dci;
        }
    });
    bool ok = true;
    const bool exists = umod_for_endpoints(config, total, number, alt, [&](const uint8_t* e, const uint8_t* c) {
        ok = ok && umod_add_endpoint(d, slot, e, c, addFlags, maxDci);
    });
    if (!exists) return UMOD_EINVAL;
    if (!ok) return UMOD_ENOMEM;
    const uint8_t others = umod_max_configured_dci(d);
    if (others > maxDci) maxDci = others;
    if (dropFlags || addFlags != 1U) {
        input_control_context(state, slot)[0] = dropFlags;
        input_control_context(state, slot)[1] = addFlags;
        populate_slot_context(state, slot, maxDci);
        if (!command_configure_endpoint(state, d.slotId, slot.inputContextPhys, false)) {
            log_str("[usb] module device: configure endpoint (interface) failed\n");
            return UMOD_EPROTO;
        }
    }
    const int sent = umod_control(d, 0x01, USB_REQUEST_SET_INTERFACE, alt, number, nullptr, 0, 0);
    d.altOf[number] = alt;
    // A device with one alternate setting may stall SET_INTERFACE (Linux lets that pass).
    return sent == UMOD_EPIPE ? 0 : (sent < 0 ? sent : 0);
}

int umod_submit(UmodDevice& d, uint8_t address, void* buffer, uint32_t length, uint32_t flags, void* cookie) {
    if (d.gone) return UMOD_ESHUTDOWN;
    const uint8_t dci = endpoint_dci(address);
    UmodEndpoint* ep = dci < 32 ? d.endpoints[dci] : nullptr;
    if (!ep || !ep->configured || ep->address != address) return UMOD_EINVAL;
    if (length && !buffer) return UMOD_EINVAL;
    const bool in = (address & 0x80) != 0;
    // pieces: up to each page end (the buffer need not be contiguous)
    const uint8_t* bytes = static_cast<const uint8_t*>(buffer);
    uint32_t pieces = 0;
    for (uint32_t off = 0; off < length;) {
        const uint64_t va = reinterpret_cast<uint64_t>(bytes + off);
        const uint32_t room = static_cast<uint32_t>(PMM::PAGE_SIZE - (va & (PMM::PAGE_SIZE - 1)));
        off += room < length - off ? room : length - off;
        ++pieces;
    }
    const bool zlp = !in && (flags & IDRV_USB_ZERO_PACKET) && length && ep->maxPacket && length % ep->maxPacket == 0;
    const uint32_t trbs = (pieces ? pieces : 1) + (zlp ? 1 : 0);
    if (ep->orderCount >= UMOD_TDS || ep->trbsUsed + trbs > XHCI_TRANSFER_RING_TRBS - 2) return UMOD_EBUSY;
    uint32_t slotIndex = 0;
    while (ep->tds[slotIndex].queued) ++slotIndex;   // orderCount < UMOD_TDS: one is free
    PageTable* kernel = VMM::GetKernelAddressSpace();

    UmodTd& td = ep->tds[slotIndex];
    td = {};
    td.cookie = cookie;
    td.trbs = trbs;
    td.length = length;
    td.queued = true;
    uint32_t firstIndex = UINT32_MAX;
    uint32_t off = 0;
    for (uint32_t i = 0; i < trbs; ++i) {
        uint32_t chunk = 0;
        uint64_t phys = 0;
        if (off < length) {
            const uint64_t va = reinterpret_cast<uint64_t>(bytes + off);
            const uint32_t room = static_cast<uint32_t>(PMM::PAGE_SIZE - (va & (PMM::PAGE_SIZE - 1)));
            chunk = room < length - off ? room : length - off;
            phys = kernel ? VMM::VirtualToPhysicalIn(kernel, va) : VMM::VirtualToPhysical(va);
        }
        const bool last = i + 1 == trbs;
        // TD Size: packets still to come after this TRB (xHCI 1.0+), 0 on the last
        uint32_t tdSize = 0;
        if (!last && ep->maxPacket) {
            const uint32_t after = length - off - chunk;
            tdSize = (after + ep->maxPacket - 1) / ep->maxPacket;
            if (tdSize > 31) tdSize = 31;
        }
        XHCITransferRequestBlock trb = {};
        trb.parameter = phys;
        trb.status = chunk | (tdSize << 17);
        trb.control = (XHCI_TRB_TYPE_NORMAL << XHCI_TRB_TYPE_SHIFT) | (in ? XHCI_TRB_ISP : 0) |
            (last ? XHCI_TRB_IOC : XHCI_TRB_CHAIN);
        const uint32_t index = ring_enqueue(ep->ring, trb);
        if (ep->ring.enqueue == 0 && !last) {
            // the TD goes on past the link TRB: it must chain (xHCI 4.11.5.1)
            ep->ring.trbs[XHCI_TRANSFER_RING_TRBS - 1].control |= XHCI_TRB_CHAIN;
        }
        if (i == 0) {
            firstIndex = index;
            ep->ring.trbs[index].control ^= XHCI_TRB_CYCLE;   // not the controller's until the TD is whole
        }
        ep->trbTd[index] = static_cast<uint8_t>(slotIndex + 1);
        ep->trbOffset[index] = off;
        ep->trbLength[index] = chunk;
        off += chunk;
    }
    td.firstIndex = firstIndex;
    ep->trbsUsed += trbs;
    ep->order[(ep->orderHead + ep->orderCount) % UMOD_TDS] = slotIndex;
    ++ep->orderCount;
    asm volatile("" ::: "memory");
    ep->ring.trbs[firstIndex].control ^= XHCI_TRB_CYCLE;
    asm volatile("" ::: "memory");
    if (!ep->halted) {
        mmio_write32(d.controller->doorbellBase, d.slotId * 4, dci);
    }
    return 0;
}

int umod_cancel(UmodDevice& d, uint8_t address, void* cookie) {
    const uint8_t dci = endpoint_dci(address);
    UmodEndpoint* ep = dci < 32 ? d.endpoints[dci] : nullptr;
    if (!ep) return UMOD_EINVAL;
    bool any = false;
    for (uint32_t i = 0; i < ep->orderCount; ++i) {
        const UmodTd& td = ep->tds[ep->order[(ep->orderHead + i) % UMOD_TDS]];
        if (!cookie || td.cookie == cookie) any = true;
    }
    if (!any) return UMOD_ENOENT;
    const bool headCancelled = !cookie || ep->tds[ep->order[ep->orderHead]].cookie == cookie;
    const bool stopped = !d.gone && !ep->halted && command_stop_endpoint(*d.controller, d.slotId, dci, false);
    // Their TRBs become No-Ops (cycle and chain kept), so the endpoint passes
    // over them when it runs again; the stop's own event is ignored. The TD
    // it stopped in may be cached by the controller: when that one goes, the
    // endpoint restarts at the next one left (Set TR Dequeue), as Linux does.
    for (uint32_t i = 0; i < ep->orderCount;) {
        const uint32_t slot = ep->order[(ep->orderHead + i) % UMOD_TDS];
        UmodTd& td = ep->tds[slot];
        if (cookie && td.cookie != cookie) {
            ++i;
            continue;
        }
        uint32_t index = td.firstIndex;
        for (uint32_t k = 0; k < td.trbs; ++k) {
            XHCITransferRequestBlock& trb = ep->ring.trbs[index];
            trb.parameter = 0;
            trb.status = 0;
            trb.control = (trb.control & (XHCI_TRB_CYCLE | XHCI_TRB_CHAIN)) |
                (XHCI_TRB_TYPE_NOOP_TRANSFER << XHCI_TRB_TYPE_SHIFT);
            index = index + 1 >= XHCI_TRANSFER_RING_TRBS - 1 ? 0 : index + 1;
        }
        umod_finish_td(d, *ep, slot, UMOD_ECONNRESET, 0);   // takes it out of the order
    }
    asm volatile("" ::: "memory");
    if (stopped && headCancelled) {
        uint64_t dequeue = ring_trb_phys(ep->ring, ep->ring.enqueue);
        bool cycle = ep->ring.cycle;
        if (ep->orderCount > 0) {
            const UmodTd& next = ep->tds[ep->order[ep->orderHead]];
            dequeue = ring_trb_phys(ep->ring, next.firstIndex);
            cycle = (ep->ring.trbs[next.firstIndex].control & XHCI_TRB_CYCLE) != 0;
        }
        command_set_tr_dequeue(*d.controller, d.slotId, dci, dequeue, cycle);
    }
    if (!d.gone && !ep->halted && ep->orderCount > 0) {
        mmio_write32(d.controller->doorbellBase, d.slotId * 4, dci);
    }
    return 0;
}

int umod_clear_halt(UmodDevice& d, uint8_t address) {
    if (d.gone) return UMOD_ESHUTDOWN;
    const uint8_t dci = endpoint_dci(address);
    UmodEndpoint* ep = dci < 32 ? d.endpoints[dci] : nullptr;
    if (!ep || !ep->configured) return UMOD_EINVAL;
    const int sent = umod_control(d, 0x02, 0x01 /* CLEAR_FEATURE */, 0 /* ENDPOINT_HALT */, address, nullptr, 0, 0);
    XHCIControllerState& state = *d.controller;
    if (!command_reset_endpoint(state, d.slotId, dci, false)) {
        command_stop_endpoint(state, d.slotId, dci, false);
    }
    // Restart at the next queued TD, or at the enqueue pointer.
    uint64_t dequeue = ring_trb_phys(ep->ring, ep->ring.enqueue);
    bool cycle = ep->ring.cycle;
    if (ep->orderCount > 0) {
        const UmodTd& next = ep->tds[ep->order[ep->orderHead]];
        dequeue = ring_trb_phys(ep->ring, next.firstIndex);
        cycle = (ep->ring.trbs[next.firstIndex].control & XHCI_TRB_CYCLE) != 0;
    }
    command_set_tr_dequeue(state, d.slotId, dci, dequeue, cycle);
    ep->halted = false;
    asm volatile("" ::: "memory");
    if (ep->orderCount > 0) {
        mmio_write32(state.doorbellBase, d.slotId * 4, dci);
    }
    return sent < 0 ? sent : 0;
}

// Asks the modules about each record waiting for them, then lets the
// built-in CDC-ECM driver have what none took once the boot modules are in.
// From the tick (XHCIController::poll) and usbmod::settle only.
void umod_service() {
    for (UmodDevice& d : g_umod) {
        if (!d.present || d.gone || d.owner >= 0 || d.builtin) {
            continue;
        }
        if (d.offerPending) {
            d.offerPending = false;
            for (uint32_t i = 0; i < g_umodDriverCount && d.owner < 0; ++i) {
                if (g_umodDrivers[i].ops->probe(g_umodDrivers[i].context, &d, &d.info) == 0) {
                    d.owner = static_cast<int>(i);
                }
            }
            if (d.owner >= 0) {
                log_str("[usb] slot=");
                log_dec(d.slotId);
                log_str(" vid=");
                log_hex(static_cast<uint16_t>(d.info.descriptor[8] | (d.info.descriptor[9] << 8)));
                log_str(" pid=");
                log_hex(static_cast<uint16_t>(d.info.descriptor[10] | (d.info.descriptor[11] << 8)));
                log_str(": taken by a driver module\n");
                continue;
            }
        }
        if (d.deferredEcm && g_umodSettled) {
            d.deferredEcm = false;
            XHCIControllerState& state = *d.controller;
            XHCISlotState& slot = state.slots[d.slotId];
            const uint16_t vendor = static_cast<uint16_t>(d.info.descriptor[8] | (d.info.descriptor[9] << 8));
            const uint16_t product = static_cast<uint16_t>(d.info.descriptor[10] | (d.info.descriptor[11] << 8));
            if (setup_usb_ethernet(state, slot, d.info.descriptor[17], vendor, product) > 0) {
                d.builtin = true;
            }
        }
    }
}

bool g_umodServiceBusy = false;

void umod_service_guarded() {
    if (g_umodServiceBusy) {
        return;
    }
    g_umodServiceBusy = true;
    umod_service();
    g_umodServiceBusy = false;
}

// Tells each owner of devices with new completions, at top level only: from
// the xHCI interrupt (interrupts are off while any module code runs, so it
// never lands inside one) and from the tick's poll.
bool g_umodNotifying = false;

void umod_notify() {
    if (g_umodNotifying || g_umodServiceBusy) {
        return;
    }
    g_umodNotifying = true;
    bool told[UMOD_MAX_DRIVERS] = {};
    for (UmodDevice& d : g_umod) {
        if (!d.present || !d.eventPending || d.owner < 0) {
            continue;
        }
        d.eventPending = false;
        const uint32_t owner = static_cast<uint32_t>(d.owner);
        if (told[owner]) {
            continue;
        }
        told[owner] = true;
        const IdrvUsbDriverOps* ops = g_umodDrivers[owner].ops;
        if (ops->size >= offsetof(IdrvUsbDriverOps, event) + sizeof(ops->event) && ops->event) {
            ops->event(g_umodDrivers[owner].context);
        }
    }
    g_umodNotifying = false;
}

void umod_notify_from_interrupt() {
    umod_notify();
}

bool umod_service_wanted() {
    for (const UmodDevice& d : g_umod) {
        if (d.present && d.eventPending && d.owner >= 0) {
            return true;
        }
        if (d.present && !d.gone && d.owner < 0 && !d.builtin &&
            ((d.offerPending && g_umodDriverCount > 0) || (d.deferredEcm && g_umodSettled))) {
            return true;
        }
    }
    return false;
}

bool enumerate_device(XHCIControllerState& state, const XHCIEnumerationTarget& target) {
    const uint8_t portId = target.rootPortId ? target.rootPortId : target.portId;
    const uint8_t speedId = target.speedId;
    uint8_t slotId = 0;
    if (!command_enable_slot(state, &slotId) || slotId == 0) {
        log_enumeration_failure(state, portId, slotId, "enable-slot");
        return false;
    }
    log_enumeration_stage(state, portId, slotId, "slot-enabled");

    XHCISlotState& slot = state.slots[slotId];
    if (!allocate_slot_resources(state, slot, slotId, target)) {
        log_enumeration_failure(state, portId, slotId, "allocate-slot");
        return false;
    }

    setup_address_input_context(state, slot);
    if (!command_address_device(state, slotId, slot.inputContextPhys, true)) {
        log_enumeration_failure(state, portId, slotId, "default-address");
        return false;
    }
    log_enumeration_stage(state, portId, slotId, "default-addressed");

    uint8_t descriptor[XHCI_MAX_CONFIG_DESCRIPTOR_BYTES];
    memset(descriptor, 0, sizeof(descriptor));
    if (!get_descriptor(state, slot, USB_DESCRIPTOR_DEVICE, 8, descriptor)) {
        log_enumeration_failure(state, portId, slotId, "read-device-descriptor-8");
        return false;
    }
    log_enumeration_stage(state, portId, slotId, "device-descriptor-8");

    uint16_t ep0MaxPacket = descriptor_ep0_max_packet(speedId, descriptor[7], slot.ep0MaxPacket);
    if (ep0MaxPacket > 1024) {
        ep0MaxPacket = 1024;
    }
    slot.ep0MaxPacket = ep0MaxPacket;
    setup_evaluate_ep0_context(state, slot);
    if (!command_evaluate_context(state, slotId, slot.inputContextPhys)) {
        log_enumeration_failure(state, portId, slotId, "evaluate-ep0");
        return false;
    }
    log_enumeration_stage(state, portId, slotId, "ep0-max-packet");

    setup_address_input_context(state, slot);
    if (!command_address_device(state, slotId, slot.inputContextPhys, false)) {
        log_enumeration_failure(state, portId, slotId, "assign-address");
        return false;
    }
    log_enumeration_stage(state, portId, slotId, "address-assigned");
    spin_delay(XHCI_POST_ADDRESS_DELAY);

    memset(descriptor, 0, sizeof(descriptor));
    if (!get_descriptor(state, slot, USB_DESCRIPTOR_DEVICE, 18, descriptor)) {
        log_enumeration_failure(state, portId, slotId, "read-device-descriptor");
        return false;
    }
    log_enumeration_stage(state, portId, slotId, "device-descriptor");
    const uint8_t deviceClass = descriptor[4];
    const uint16_t vendorId = static_cast<uint16_t>(descriptor[8] | (descriptor[9] << 8));
    const uint16_t productId = static_cast<uint16_t>(descriptor[10] | (descriptor[11] << 8));
    const uint8_t configCount = descriptor[17];
    const uint8_t productString = descriptor[15];
    const uint8_t serialString = descriptor[16];
    uint8_t deviceDescriptor[18];
    memcpy(deviceDescriptor, descriptor, sizeof(deviceDescriptor));

    log_str("[usb:xhci] device slot=");
    log_dec(slotId);
    log_str(" vid=");
    log_hex(static_cast<uint16_t>(descriptor[8] | (descriptor[9] << 8)));
    log_str(" pid=");
    log_hex(static_cast<uint16_t>(descriptor[10] | (descriptor[11] << 8)));
    log_str(" configs=");
    log_dec(descriptor[17]);
    log_str("\n");

    uint8_t configHeader[9];
    memset(configHeader, 0, sizeof(configHeader));
    if (!get_descriptor(state, slot, USB_DESCRIPTOR_CONFIGURATION, sizeof(configHeader), configHeader)) {
        log_enumeration_failure(state, portId, slotId, "read-config-header");
        return false;
    }
    log_enumeration_stage(state, portId, slotId, "config-header");

    uint16_t totalLength = static_cast<uint16_t>(configHeader[2] | (configHeader[3] << 8));
    if (totalLength == 0 || totalLength > sizeof(descriptor)) {
        totalLength = sizeof(descriptor);
    }

    memset(descriptor, 0, sizeof(descriptor));
    if (!get_descriptor(state, slot, USB_DESCRIPTOR_CONFIGURATION, totalLength, descriptor)) {
        log_enumeration_failure(state, portId, slotId, "read-full-descriptors");
        return false;
    }
    log_enumeration_stage(state, portId, slotId, "full-descriptors");

    const uint8_t configValue = descriptor[5];
    bool inBootKeyboardInterface = false;
    bool inReportKeyboardCandidateInterface = false;
    bool foundKeyboardEndpoint = false;
    bool deviceIsHub = deviceClass == USB_CLASS_HUB;
    uint8_t keyboardInterface = 0;
    uint8_t keyboardEndpointAddress = 0;
    uint16_t keyboardEndpointMaxPacket = 8;
    uint8_t keyboardEndpointInterval = 10;
    HIDKeyboardCandidate reportKeyboardCandidates[8] = {};
    uint8_t reportKeyboardCandidateCount = 0;
    uint16_t currentReportDescriptorLength = 0;
    uint8_t currentKeyboardInterface = 0;
    bool inBootMouseInterface = false;
    bool foundMouseEndpoint = false;
    uint8_t mouseInterface = 0;
    uint8_t mouseEndpointAddress = 0;
    uint16_t mouseEndpointMaxPacket = 3;
    uint8_t mouseEndpointInterval = 10;
    uint8_t currentMouseInterface = 0;
    uint16_t mouseReportDescriptorLength = 0;

    for (uint16_t offset = 0; offset + 2 <= totalLength;) {
        const uint8_t len = descriptor[offset];
        const uint8_t type = descriptor[offset + 1];
        if (len < 2 || offset + len > totalLength) {
            break;
        }

        if (type == USB_DESCRIPTOR_INTERFACE && len >= 9) {
            currentKeyboardInterface = descriptor[offset + 2];
            inBootKeyboardInterface =
                descriptor[offset + 5] == USB_CLASS_HID &&
                descriptor[offset + 6] == USB_HID_SUBCLASS_BOOT &&
                descriptor[offset + 7] == USB_HID_PROTOCOL_KEYBOARD;
            inReportKeyboardCandidateInterface =
                descriptor[offset + 5] == USB_CLASS_HID &&
                !inBootKeyboardInterface &&
                descriptor[offset + 7] != USB_HID_PROTOCOL_MOUSE;
            currentReportDescriptorLength = 0;
            if (inBootKeyboardInterface) {
                keyboardInterface = currentKeyboardInterface;
                log_str("[usb:kbd] boot keyboard interface=");
                log_dec(keyboardInterface);
                log_str("\n");
            }
            currentMouseInterface = descriptor[offset + 2];
            inBootMouseInterface =
                descriptor[offset + 5] == USB_CLASS_HID &&
                descriptor[offset + 6] == USB_HID_SUBCLASS_BOOT &&
                descriptor[offset + 7] == USB_HID_PROTOCOL_MOUSE;
            if (inBootMouseInterface) {
                mouseInterface = currentMouseInterface;
                log_str("[usb:mouse] boot mouse interface=");
                log_dec(mouseInterface);
                log_str("\n");
            }
            if (descriptor[offset + 5] == USB_CLASS_HUB) {
                deviceIsHub = true;
            }
        } else if (type == USB_DESCRIPTOR_HID && len >= 9) {
            currentReportDescriptorLength = 0;
            const uint8_t descriptorCount = descriptor[offset + 5];
            uint16_t hidOffset = static_cast<uint16_t>(offset + 6);
            for (uint8_t i = 0; i < descriptorCount && hidOffset + 3 <= offset + len; ++i) {
                const uint8_t hidDescriptorType = descriptor[hidOffset];
                const uint16_t hidDescriptorLength = static_cast<uint16_t>(descriptor[hidOffset + 1] | (descriptor[hidOffset + 2] << 8));
                if (hidDescriptorType == USB_DESCRIPTOR_HID_REPORT) {
                    currentReportDescriptorLength = hidDescriptorLength;
                    break;
                }
                hidOffset = static_cast<uint16_t>(hidOffset + 3);
            }
        } else if (type == USB_DESCRIPTOR_ENDPOINT && len >= 7) {
            const uint8_t endpointAddress = descriptor[offset + 2];
            const uint8_t attributes = descriptor[offset + 3];
            const uint16_t maxPacket = static_cast<uint16_t>(descriptor[offset + 4] | (descriptor[offset + 5] << 8));
            if (inBootKeyboardInterface &&
                !foundKeyboardEndpoint &&
                (endpointAddress & USB_ENDPOINT_IN) &&
                ((attributes & 0x3) == USB_ENDPOINT_TYPE_INTERRUPT)) {
                keyboardEndpointAddress = endpointAddress;
                keyboardEndpointMaxPacket = static_cast<uint16_t>((maxPacket & 0x7FF) ? (maxPacket & 0x7FF) : 8);
                keyboardEndpointInterval = descriptor[offset + 6] ? descriptor[offset + 6] : 10;
                keyboardInterface = currentKeyboardInterface;
                foundKeyboardEndpoint = true;
            }
            if (inReportKeyboardCandidateInterface &&
                currentReportDescriptorLength > 0 &&
                (endpointAddress & USB_ENDPOINT_IN) &&
                ((attributes & 0x3) == USB_ENDPOINT_TYPE_INTERRUPT)) {
                bool knownInterface = false;
                for (uint8_t i = 0; i < reportKeyboardCandidateCount; ++i) {
                    if (reportKeyboardCandidates[i].interfaceNumber == currentKeyboardInterface) {
                        knownInterface = true;
                        break;
                    }
                }
                if (!knownInterface && reportKeyboardCandidateCount < sizeof(reportKeyboardCandidates) / sizeof(reportKeyboardCandidates[0])) {
                    HIDKeyboardCandidate& candidate = reportKeyboardCandidates[reportKeyboardCandidateCount++];
                    candidate.interfaceNumber = currentKeyboardInterface;
                    candidate.endpointAddress = endpointAddress;
                    candidate.endpointMaxPacket = static_cast<uint16_t>((maxPacket & 0x7FF) ? (maxPacket & 0x7FF) : 8);
                    candidate.endpointInterval = descriptor[offset + 6] ? descriptor[offset + 6] : 10;
                    candidate.reportDescriptorLength = currentReportDescriptorLength;
                }
            }
            if (inBootMouseInterface &&
                !foundMouseEndpoint &&
                (endpointAddress & USB_ENDPOINT_IN) &&
                ((attributes & 0x3) == USB_ENDPOINT_TYPE_INTERRUPT)) {
                mouseEndpointAddress = endpointAddress;
                mouseEndpointMaxPacket = static_cast<uint16_t>((maxPacket & 0x7FF) ? (maxPacket & 0x7FF) : 3);
                mouseEndpointInterval = descriptor[offset + 6] ? descriptor[offset + 6] : 10;
                mouseInterface = currentMouseInterface;
                mouseReportDescriptorLength = currentReportDescriptorLength;
                foundMouseEndpoint = true;
            }
        }

        offset += len;
    }

    // A device with no keyboard, mouse or hub may be a USB Ethernet adapter,
    // in any of its configurations (QEMU's usb-net and RTL8153s keep CDC-ECM
    // in the second).
    // Such a device is also one a driver module may take (umod_*): its record
    // is offered from the tick. One with CDC-ECM waits for the modules
    // (before the boot modules are in, or while any is registered), and the
    // built-in driver gets it only if none takes it.
    if (!foundKeyboardEndpoint && !foundMouseEndpoint && !deviceIsHub && reportKeyboardCandidateCount == 0) {
        UmodDevice* record = umod_add(state, slot, portId, deviceDescriptor);
        if (record && umod_has_ecm(*record) && (!g_umodSettled || g_umodDriverCount > 0)) {
            record->deferredEcm = true;
            log_enumeration_stage(state, portId, slotId, "usb-ethernet-waits-for-modules");
            return true;
        }
        const int ethernet = setup_usb_ethernet(state, slot, configCount, vendorId, productId);
        if (ethernet > 0 && record) {
            record->builtin = true;
        }
        if (ethernet != 0) {
            if (ethernet < 0) {
                log_enumeration_failure(state, portId, slotId, "usb-ethernet");
                return false;
            }
            log_enumeration_stage(state, portId, slotId, "usb-ethernet");
            return true;
        }
    }

    if (!set_configuration(state, slot, configValue)) {
        log_enumeration_failure(state, portId, slotId, "set-configuration");
        return false;
    }
    slot.configured = true;
    log_enumeration_stage(state, portId, slotId, "configuration-set");

    // A USB Audio Class 1 playback function (a headset, a USB DAC) becomes an
    // audio output device; its other interfaces (a headset's HID buttons) are
    // handled below as usual.
    if (setup_usb_audio(state, slot, descriptor, totalLength, vendorId, productId, productString, serialString)) {
        log_enumeration_stage(state, portId, slotId, "usb-audio");
        if (UmodDevice* record = umod_by_slot(state, slotId)) {
            record->builtin = true;   // not a module's to take
        }
    }

    HIDKeyboardReportLayout keyboardLayout = boot_keyboard_layout();
    if (!foundKeyboardEndpoint) {
        for (uint8_t candidateIndex = 0; candidateIndex < reportKeyboardCandidateCount; ++candidateIndex) {
            const HIDKeyboardCandidate& candidate = reportKeyboardCandidates[candidateIndex];
            uint8_t reportDescriptor[XHCI_MAX_HID_REPORT_DESCRIPTOR_BYTES];
            memset(reportDescriptor, 0, sizeof(reportDescriptor));
            uint16_t reportLength = candidate.reportDescriptorLength;
            if (reportLength > sizeof(reportDescriptor)) {
                reportLength = sizeof(reportDescriptor);
            }

            HIDKeyboardReportLayout parsedLayout = {};
            HIDKeyboardParseStatus parseStatus = HIDKeyboardParseStatus::NotKeyboard;
            const bool gotReport = reportLength > 0 &&
                get_hid_report_descriptor(state, slot, candidate.interfaceNumber, reportLength, reportDescriptor);
            if (gotReport) {
                log_hid_report_prefix(candidate.interfaceNumber, reportDescriptor, reportLength);
                parseStatus = parse_hid_keyboard_report_descriptor(reportDescriptor, reportLength, parsedLayout);
            }
            if (gotReport && parseStatus == HIDKeyboardParseStatus::Keyboard) {
                keyboardInterface = candidate.interfaceNumber;
                keyboardEndpointAddress = candidate.endpointAddress;
                keyboardEndpointMaxPacket = candidate.endpointMaxPacket;
                keyboardEndpointInterval = candidate.endpointInterval;
                keyboardLayout = parsedLayout;
                foundKeyboardEndpoint = true;
                log_str("[usb:kbd] report keyboard interface=");
                log_dec(keyboardInterface);
                log_str(" report-len=");
                log_dec(reportLength);
                log_str(" id=");
                log_dec(keyboardLayout.reportId);
                log_str("\n");
                break;
            }

            log_str("[usb:kbd] interface ");
            log_dec(candidate.interfaceNumber);
            log_str(" report descriptor ");
            if (!gotReport) {
                log_str("read failed\n");
            } else if (parseStatus == HIDKeyboardParseStatus::KeyboardWithoutKeys) {
                log_str("has keyboard collection but no key input field\n");
            } else {
                log_str("did not describe a keyboard\n");
            }
        }
    }

    // Consumer Control (the media keys): the first HID interface, other than
    // a boot keyboard or mouse, whose report descriptor has consumer Input
    // fields; a report-protocol keyboard's own interface counts too, its
    // reports then carry both (under different report IDs). A STALLed or
    // failed read costs nothing but the line in the log.
    bool foundConsumer = false;
    bool consumerShared = false;
    uint8_t consumerCandidate = 0;
    static hid::ConsumerLayout consumerLayout;   // ~0.7 KiB: enumeration runs under the big kernel lock
    for (uint8_t candidateIndex = 0; candidateIndex < reportKeyboardCandidateCount && !foundConsumer; ++candidateIndex) {
        const HIDKeyboardCandidate& candidate = reportKeyboardCandidates[candidateIndex];
        const bool isKeyboard = foundKeyboardEndpoint && !keyboardLayout.bootProtocol &&
            candidate.interfaceNumber == keyboardInterface;
        static uint8_t reportDescriptor[XHCI_MAX_HID_REPORT_DESCRIPTOR_BYTES];
        uint16_t reportLength = candidate.reportDescriptorLength;
        if (reportLength > sizeof(reportDescriptor)) {
            reportLength = sizeof(reportDescriptor);
        }
        memset(reportDescriptor, 0, sizeof(reportDescriptor));
        if (reportLength == 0 ||
            !get_hid_report_descriptor(state, slot, candidate.interfaceNumber, reportLength, reportDescriptor)) {
            log_str("[usb:hid] if=");
            log_dec(candidate.interfaceNumber);
            log_str(" report descriptor read failed\n");
            continue;
        }
        if (!isKeyboard) {
            log_hid_report_prefix(candidate.interfaceNumber, reportDescriptor, reportLength);
        }
        const hid::ParseResult result = hid::parseConsumerControl(reportDescriptor, reportLength, consumerLayout);
        if (result == hid::ParseResult::Ok) {
            foundConsumer = true;
            consumerShared = isKeyboard;
            consumerCandidate = candidateIndex;
        } else if (result == hid::ParseResult::Malformed) {
            log_str("[usb:hid] if=");
            log_dec(candidate.interfaceNumber);
            log_str(" report descriptor rejected (malformed), length=");
            log_dec(reportLength);
            log_str("\n");
        }
    }

    bool endpointsOk = true;
    bool selectedInterface = false;
    if (foundKeyboardEndpoint) {
        selectedInterface = true;
        if (!configure_keyboard_endpoint(
            state,
            slot,
            keyboardInterface,
            keyboardEndpointAddress,
            keyboardEndpointMaxPacket,
            keyboardEndpointInterval,
            keyboardLayout
        )) {
            log_enumeration_failure(state, portId, slotId, "enable-keyboard-endpoint");
            endpointsOk = false;
        } else {
            log_enumeration_stage(state, portId, slotId, "keyboard-endpoint-enabled");
        }
    } else {
        log_str("[usb:kbd] no keyboard endpoint\n");
    }
    bool mouseHasConsumer = false;
    static hid::ConsumerLayout mouseConsumerLayout;   // static, as consumerLayout
    if (foundMouseEndpoint) {
        selectedInterface = true;
        // Report protocol, as Linux's usbhid runs mice: the boot report need
        // not carry the wheel (Logitech's c077 leaves it out), so the layout
        // comes from the report descriptor (hid::parseMouse). Without a
        // usable one the mouse stays on the boot protocol.
        static uint8_t mouseDescriptor[XHCI_MAX_HID_REPORT_DESCRIPTOR_BYTES];
        static hid::MouseLayout mouseLayout;
        bool haveMouseLayout = false;
        uint16_t length = mouseReportDescriptorLength;
        if (length > sizeof(mouseDescriptor)) {
            length = sizeof(mouseDescriptor);
        }
        memset(mouseDescriptor, 0, sizeof(mouseDescriptor));
        if (length == 0) {
            log_str("[usb:mouse] if=");
            log_dec(mouseInterface);
            log_str(" has no report descriptor\n");
        } else if (!get_hid_report_descriptor(state, slot, mouseInterface, length, mouseDescriptor)) {
            log_str("[usb:mouse] if=");
            log_dec(mouseInterface);
            log_str(" report descriptor read failed\n");
        } else {
            log_hid_report_prefix(mouseInterface, mouseDescriptor, length, 128);
            const hid::ParseResult parsed = hid::parseMouse(mouseDescriptor, length, mouseLayout);
            if (parsed == hid::ParseResult::Ok) {
                haveMouseLayout = true;
                mouseHasConsumer =
                    hid::parseConsumerControl(mouseDescriptor, length, mouseConsumerLayout) == hid::ParseResult::Ok;
            } else {
                log_str("[usb:mouse] if=");
                log_dec(mouseInterface);
                log_str(parsed == hid::ParseResult::Malformed ? " report descriptor rejected (malformed), length="
                                                              : " report descriptor has no relative mouse report, length=");
                log_dec(length);
                log_str("\n");
            }
        }
        if (!configure_mouse_endpoint(
            state,
            slot,
            mouseInterface,
            mouseEndpointAddress,
            mouseEndpointMaxPacket,
            mouseEndpointInterval,
            haveMouseLayout ? &mouseLayout : nullptr
        )) {
            log_enumeration_failure(state, portId, slotId, "enable-mouse-endpoint");
            endpointsOk = false;
            mouseHasConsumer = false;
        } else {
            log_enumeration_stage(state, portId, slotId, "mouse-endpoint-enabled");
            mouseHasConsumer = mouseHasConsumer && slot.mouseReportProtocol;
        }
    } else {
        log_str("[usb:mouse] no boot mouse endpoint\n");
    }
    // After the keyboard and mouse: their Configure Endpoint commands do not
    // count this endpoint in Context Entries before it is there. A failure
    // leaves the rest of the device working.
    if (foundConsumer) {
        const HIDKeyboardCandidate& candidate = reportKeyboardCandidates[consumerCandidate];
        if (setup_usb_consumer(state, slot, candidate.interfaceNumber, candidate.endpointAddress,
                               candidate.endpointMaxPacket, candidate.endpointInterval, consumerLayout,
                               consumerShared)) {
            selectedInterface = true;
            log_enumeration_stage(state, portId, slotId, "consumer-control-enabled");
        } else {
            log_str("[usb:hid] consumer control setup failed\n");
        }
    }
    // Consumer keys in the mouse's reports (a receiver's keyboard sends its
    // media keys under another report ID of the mouse interface).
    if (mouseHasConsumer &&
        setup_usb_consumer(state, slot, mouseInterface, 0, 0, 0, mouseConsumerLayout, true)) {
        selectedInterface = true;
    }

    if (deviceIsHub) {
        enumerate_hub(state, slot);
    }

    slot.usable = slot.configured && endpointsOk;
    if (selectedInterface && !endpointsOk) {
        log_enumeration_failure(state, portId, slotId, "final-state");
        return false;
    }

    log_str("[usb:xhci] configured slot=");
    log_dec(slotId);
    log_str(" config=");
    log_dec(configValue);
    log_str(" total=");
    log_dec(totalLength);
    log_str(" usable=");
    log_dec(slot.usable ? 1 : 0);
    log_str("\n");
    log_enumeration_stage(state, portId, slotId, slot.usable ? "usable" : "configured-no-endpoints");
    return true;
}

bool reset_connected_port(XHCIControllerState& state, uint8_t portIndex) {
    const uint8_t portId = static_cast<uint8_t>(portIndex + 1);
    uint32_t status = mmio_read32(port_base(state, portIndex), XHCI_PORTSC);
    if ((status & XHCI_PORTSC_CCS) == 0) {
        return false;
    }

    log_enumeration_stage(state, portId, 0, "port-reset-started");
    portsc_write(state, portIndex, status, XHCI_PORTSC_PR, XHCI_PORTSC_CHANGE_MASK);
    if (!wait_for_port_reset_complete(state, portIndex, status)) {
        log_enumeration_failure(state, portId, 0, "port-reset-complete", status, true);
        return false;
    }
    log_enumeration_stage(state, portId, 0, "port-reset-completed");

    portsc_write(state, portIndex, status, 0, XHCI_PORTSC_CHANGE_MASK);
    spin_delay(XHCI_PORT_POST_RESET_DELAY);

    if (!wait_for_port_enabled(state, portIndex, status)) {
        log_enumeration_failure(state, portId, 0, "port-enabled", status, true);
        return false;
    }
    log_enumeration_stage(state, portId, 0, "port-enabled");

    return true;
}

bool bring_up_connected_port(XHCIControllerState& state, uint8_t portIndex) {
    const uint8_t portId = static_cast<uint8_t>(portIndex + 1);
    if (state.portBusy[portIndex]) {
        return false;
    }
    state.portBusy[portIndex] = true;

    // Whatever was on this port is gone (unplugged) or about to be reset and
    // enumerated afresh: an audio device there stops being one now, and the
    // next enumeration registers it again (the same context: its slot in the
    // audio registry comes back).
    usb_audio_port_gone(state, portId);
    usb_consumer_port_gone(state, portId);   // and its volume keys let go
    umod_port_gone(state, portId);           // a module's device: its transfers end

    uint32_t status = mmio_read32(port_base(state, portIndex), XHCI_PORTSC);
    if ((status & XHCI_PORTSC_CCS) == 0) {
        log_enumeration_stage(state, portId, 0, "disconnected");
        portsc_write(state, portIndex, status, 0, XHCI_PORTSC_CHANGE_MASK);
        state.portBusy[portIndex] = false;
        return false;
    }

    log_enumeration_stage(state, portId, 0, "port-connected");
    if (state.hccParams1 & XHCI_HCCPARAMS1_PPC) {
        portsc_write(state, portIndex, status, XHCI_PORTSC_PP, XHCI_PORTSC_CHANGE_MASK);
        spin_delay(XHCI_PORT_SETTLE_DELAY);
        status = mmio_read32(port_base(state, portIndex), XHCI_PORTSC);
    }

    portsc_write(state, portIndex, status, 0, XHCI_PORTSC_CHANGE_MASK);
    spin_delay(XHCI_PORT_SETTLE_DELAY);

    for (uint8_t attempt = 0; attempt < XHCI_ENUMERATION_RETRIES; ++attempt) {
        log_str("[usb:xhci] bus=");
        log_dec(state.bus);
        log_str(" port=");
        log_dec(portId);
        log_str(" addr=0 stage=enumeration-attempt try=");
        log_dec(static_cast<uint64_t>(attempt) + 1);
        log_str("\n");

        if (!reset_connected_port(state, portIndex)) {
            continue;
        }

        status = mmio_read32(port_base(state, portIndex), XHCI_PORTSC);
        log_port_status(portId, status);
        XHCIEnumerationTarget target = {};
        target.portId = portId;
        target.rootPortId = portId;
        target.speedId = port_speed_id(status);
        if (enumerate_device(state, target)) {
            state.portBusy[portIndex] = false;
            return true;
        }

        log_enumeration_failure(state, portId, 0, "enumeration-attempt");
        spin_delay(XHCI_PORT_SETTLE_DELAY);
    }

    log_enumeration_failure(state, portId, 0, "final-state");
    state.portBusy[portIndex] = false;
    return false;
}

void initialize_root_ports(XHCIControllerState& state) {
    log_str("[usb:xhci] root ports=");
    log_dec(state.maxPorts);
    log_str(" ppc=");
    log_dec((state.hccParams1 & XHCI_HCCPARAMS1_PPC) ? 1 : 0);
    log_str("\n");

    for (uint8_t portIndex = 0; portIndex < state.maxPorts; ++portIndex) {
        uint32_t status = mmio_read32(port_base(state, portIndex), XHCI_PORTSC);
        if (state.hccParams1 & XHCI_HCCPARAMS1_PPC) {
            portsc_write(state, portIndex, status, XHCI_PORTSC_PP, XHCI_PORTSC_CHANGE_MASK);
            for (uint32_t i = 0; i < 100000; ++i) {
                io_wait();
            }
            status = mmio_read32(port_base(state, portIndex), XHCI_PORTSC);
        }

        portsc_write(state, portIndex, status, 0, XHCI_PORTSC_CHANGE_MASK);
        status = mmio_read32(port_base(state, portIndex), XHCI_PORTSC);

        if ((status & XHCI_PORTSC_CCS) == 0) {
            log_port_status(static_cast<uint8_t>(portIndex + 1), status);
            continue;
        }

        log_port_status(static_cast<uint8_t>(portIndex + 1), status);
        bring_up_connected_port(state, portIndex);
        status = mmio_read32(port_base(state, portIndex), XHCI_PORTSC);
        portsc_write(state, portIndex, status, 0, XHCI_PORTSC_CHANGE_MASK);
    }
}

void handle_controller_interrupt(XHCIControllerState& state) {
    const uint64_t interrupterBase = state.runtimeBase + XHCI_RT_IR0;
    const uint32_t status = mmio_read32(state.operationalBase, XHCI_OP_USBSTS);
    const uint32_t iman = mmio_read32(interrupterBase, XHCI_IR_IMAN);

    // Acknowledge first, then drain. Draining resubmits interrupt transfers,
    // and one the device can answer at once (a mouse with motion queued)
    // completes while we are still here: acknowledging afterwards wiped
    // that event's flags, so it sat in the ring unseen and the device was
    // never polled again (the mouse froze after a couple of reports).
    if (status & (XHCI_STS_EINT | XHCI_STS_PCD)) {
        mmio_write32(state.operationalBase, XHCI_OP_USBSTS, status & (XHCI_STS_EINT | XHCI_STS_PCD));
    }
    if (iman & XHCI_IMAN_IP) {
        mmio_write32(interrupterBase, XHCI_IR_IMAN, XHCI_IMAN_IP | XHCI_IMAN_IE);
    }

    // Always look at the ring (one cycle-bit read when it is empty), so the
    // timer's poll also catches an event whose interrupt went missing.
    drain_events(state);
}

bool read_xhci_bar(uint8_t bus, uint8_t slot, uint8_t func, uint64_t& outBase, bool& outIs64) {
    const uint32_t bar0 = PCI::get().readConfig32(0, bus, slot, func, PCI_BAR0);
    outBase = 0;
    outIs64 = false;

    if (bar0 == 0 || bar0 == 0xFFFFFFFFU) {
        log_str("[usb:xhci] BAR0 missing\n");
        return false;
    }
    if (bar0 & PCI_BAR_IO) {
        log_str("[usb:xhci] BAR0 is I/O, expected MMIO\n");
        return false;
    }

    outIs64 = (bar0 & PCI_BAR_MEM_TYPE_MASK) == PCI_BAR_MEM_TYPE_64;
    outBase = static_cast<uint64_t>(bar0 & 0xFFFFFFF0U);
    if (outIs64) {
        const uint32_t bar1 = PCI::get().readConfig32(0, bus, slot, func, PCI_BAR1);
        if (bar1 == 0xFFFFFFFFU) {
            log_str("[usb:xhci] BAR1 invalid for 64-bit BAR\n");
            return false;
        }
        outBase |= static_cast<uint64_t>(bar1) << 32;
    }
    outBase &= PCI_BAR_MEM_ADDR_MASK;

    if (outBase == 0) {
        log_str("[usb:xhci] MMIO base is zero\n");
        return false;
    }
    return true;
}

void enable_pci_device(uint8_t bus, uint8_t slot, uint8_t func) {
    uint16_t command = PCI::get().readConfig16(0, bus, slot, func, PCI_COMMAND);
    command |= PCI_COMMAND_MEMORY | PCI_COMMAND_BUS_MASTER;
    command &= static_cast<uint16_t>(~PCI_COMMAND_IO);
    PCI::get().writeConfig16(0, bus, slot, func, PCI_COMMAND, command);
}

void log_capabilities(
    uint8_t bus,
    uint8_t slot,
    uint8_t func,
    uint16_t vendor,
    uint16_t device,
    uint64_t mmioBase,
    bool is64BitBar,
    const XHCICapabilityRegisters& caps
) {
    log_boot_str("[usb:xhci] found controller on ");
    log_boot_dec(bus);
    log_boot_str(":");
    log_boot_dec(slot);
    log_boot_str(".");
    log_boot_dec(func);
    log_boot_str("\n");

    const uint8_t maxSlots = static_cast<uint8_t>(caps.hcsParams1 & 0xFF);
    const uint16_t maxInterrupters = static_cast<uint16_t>((caps.hcsParams1 >> 8) & 0x7FF);
    const uint8_t maxPorts = static_cast<uint8_t>((caps.hcsParams1 >> 24) & 0xFF);

    log_str("[usb:xhci] controller ");
    log_dec(bus);
    log_str(":");
    log_dec(slot);
    log_str(".");
    log_dec(func);
    log_str(" vendor=");
    log_hex(vendor);
    log_str(" device=");
    log_hex(device);
    log_str(" mmio=");
    log_hex(mmioBase);
    log_str(is64BitBar ? " bar=64" : " bar=32");
    log_str(" caplen=");
    log_dec(caps.capLength);
    log_str(" version=");
    log_hex(caps.hciVersion);
    log_str(" slots=");
    log_dec(maxSlots);
    log_str(" interrupters=");
    log_dec(maxInterrupters);
    log_str(" ports=");
    log_dec(maxPorts);
    log_str(" hcs2=");
    log_hex(caps.hcsParams2);
    log_str(" hcs3=");
    log_hex(caps.hcsParams3);
    log_str(" hcc1=");
    log_hex(caps.hccParams1);
    log_str(" dboff=");
    log_hex(caps.dbOff);
    log_str(" rtsoff=");
    log_hex(caps.rtsOff);
    log_str(" xecp=");
    log_hex((caps.hccParams1 & XHCI_HCCPARAMS1_XECP_MASK) >> XHCI_HCCPARAMS1_XECP_SHIFT);
    log_str("\n");
}

// Bind this controller's legacy INTx interrupt using the ACPI _PRT routing
// resolved by the shared PCI enumerator. On APIC systems the firmware-
// programmed interrupt line is unreliable, so we route the controller's INTx
// pin to its Global System Interrupt through the IOAPIC. Returns false when the
// device has no _PRT entry (the caller then falls back to the legacy line).
bool bind_prt_interrupt(uint8_t bus, uint8_t slot, uint8_t function, XHCIControllerState& state) {
    PciBus& pci = PciBus::get();
    const PciDeviceInfo* match = nullptr;
    const size_t deviceCount = pci.deviceCount();
    const PciDeviceInfo* devs = pci.devices();
    for (size_t i = 0; i < deviceCount; ++i) {
        if (devs[i].segment == 0 && devs[i].bus == bus &&
            devs[i].device == slot && devs[i].function == function) {
            match = &devs[i];
            break;
        }
    }
    if (!match) {
        return false;
    }

    uint32_t gsi = 0;
    uint16_t flags = 0;
    if (!pci.resolveInterruptGsi(*match, &gsi, &flags)) {
        return false;
    }

    static uint8_t nextPrtVector = VECTOR_PCI_BASE;
    if (nextPrtVector >= VECTOR_MSI_BASE) {
        return false;
    }
    const uint8_t vector = nextPrtVector++;
    const uint8_t targetCore = static_cast<uint8_t>(LAPIC::get().getId());

    get_xhci_interrupt_handler().claimVector(vector);
    ISR::registerIRQ(vector, &get_xhci_interrupt_handler());
    if (!APICManager::get().mapGSI(gsi, vector, targetCore, flags)) {
        return false;
    }

    state.irqRegistered = true;
    state.msiEnabled = false;
    state.irqVector = vector;
    state.irqLine = static_cast<uint8_t>(gsi);
    log_str("[usb:xhci] irq _PRT gsi=");
    log_dec(gsi);
    log_str(" vector=");
    log_dec(vector);
    log_str("\n");
    return true;
}

bool initialize_register_model(uint8_t bus, uint8_t slot, uint8_t function, uint64_t mmioBase, const XHCICapabilityRegisters& caps, XHCIControllerState& state) {
    const uint8_t maxSlots = static_cast<uint8_t>(caps.hcsParams1 & 0xFF);
    const uint8_t maxPorts = static_cast<uint8_t>((caps.hcsParams1 >> 24) & 0xFF);

    state = {};
    state.bus = bus;
    state.slot = slot;
    state.function = function;
    state.maxPorts = maxPorts;
    state.contextSize = (caps.hccParams1 & XHCI_HCCPARAMS1_CSZ) ? 64 : 32;
    state.hccParams1 = caps.hccParams1;
    state.mmioBase = mmioBase;
    state.operationalBase = mmioBase + caps.capLength;
    state.doorbellBase = mmioBase + caps.dbOff;
    state.runtimeBase = mmioBase + caps.rtsOff;
    state.commandCycle = true;
    state.eventCycle = true;
    state.irqLine = 0xFF;

    if (!claim_bios_ownership(mmioBase, caps)) {
        return false;
    }

    const uint64_t opBytes = caps.capLength + XHCI_OP_PORT_BASE + static_cast<uint64_t>(maxPorts) * XHCI_PORT_STRIDE;
    const uint64_t doorbellBytes = static_cast<uint64_t>(caps.dbOff) + static_cast<uint64_t>(maxSlots + 1) * 4;
    const uint64_t runtimeBytes = static_cast<uint64_t>(caps.rtsOff) + XHCI_RT_IR0 + 0x20;
    map_mmio_window(mmioBase, max_u64(opBytes, max_u64(doorbellBytes, runtimeBytes)));

    if (!wait_register_set(state.operationalBase, XHCI_OP_USBSTS, XHCI_STS_CNR, false, 2000000)) {
        log_str("[usb:xhci] controller not ready timeout\n");
        return false;
    }

    uint32_t command = mmio_read32(state.operationalBase, XHCI_OP_USBCMD);
    command &= ~XHCI_CMD_RUN;
    mmio_write32(state.operationalBase, XHCI_OP_USBCMD, command);
    if (!wait_register_set(state.operationalBase, XHCI_OP_USBSTS, XHCI_STS_HCH, true, 2000000)) {
        log_str("[usb:xhci] halt timeout\n");
        return false;
    }

    mmio_write32(state.operationalBase, XHCI_OP_USBCMD, command | XHCI_CMD_HCRST);
    if (!wait_register_set(state.operationalBase, XHCI_OP_USBCMD, XHCI_CMD_HCRST, false, 2000000) ||
        !wait_register_set(state.operationalBase, XHCI_OP_USBSTS, XHCI_STS_CNR, false, 2000000)) {
        log_str("[usb:xhci] reset timeout\n");
        return false;
    }

    const uint32_t pageSize = mmio_read32(state.operationalBase, XHCI_OP_PAGESIZE);
    if ((pageSize & 0x1) == 0) {
        log_str("[usb:xhci] 4K pages unsupported pagesize=");
        log_hex(pageSize);
        log_str("\n");
        return false;
    }

    const uint64_t dcbaaPages = ((static_cast<uint64_t>(maxSlots) + 1) * sizeof(uint64_t) + PMM::PAGE_SIZE - 1) / PMM::PAGE_SIZE;
    state.dcbaa = reinterpret_cast<uint64_t*>(alloc_dma_pages(dcbaaPages, state.dcbaaPhys));
    if (!state.dcbaa) {
        log_str("[usb:xhci] DCBAA allocation failed\n");
        return false;
    }

    state.scratchpadCount = max_scratchpad_buffers(caps.hcsParams2);
    if (state.scratchpadCount != 0) {
        const uint32_t scratchpadArrayPages =
            pages_for_bytes(static_cast<uint64_t>(state.scratchpadCount) * sizeof(uint64_t));
        state.scratchpadArray = reinterpret_cast<uint64_t*>(
            alloc_dma_pages(scratchpadArrayPages, state.scratchpadArrayPhys)
        );
        if (!state.scratchpadArray) {
            log_str("[usb:xhci] scratchpad array allocation failed count=");
            log_dec(state.scratchpadCount);
            log_str("\n");
            return false;
        }

        for (uint16_t i = 0; i < state.scratchpadCount; ++i) {
            uint64_t scratchpadPhys = 0;
            if (!alloc_dma_pages(1, scratchpadPhys)) {
                log_str("[usb:xhci] scratchpad buffer allocation failed index=");
                log_dec(i);
                log_str(" count=");
                log_dec(state.scratchpadCount);
                log_str("\n");
                return false;
            }
            state.scratchpadArray[i] = scratchpadPhys;
        }

        state.dcbaa[0] = state.scratchpadArrayPhys;
        log_str("[usb:xhci] scratchpads count=");
        log_dec(state.scratchpadCount);
        log_str(" array=");
        log_hex(state.scratchpadArrayPhys);
        log_str("\n");
    }

    const uint64_t commandRingBytes = XHCI_COMMAND_RING_TRBS * sizeof(XHCITransferRequestBlock);
    const uint64_t commandRingPages = (commandRingBytes + PMM::PAGE_SIZE - 1) / PMM::PAGE_SIZE;
    state.commandRing = reinterpret_cast<XHCITransferRequestBlock*>(alloc_dma_pages(commandRingPages, state.commandRingPhys));
    if (!state.commandRing) {
        log_str("[usb:xhci] command ring allocation failed\n");
        return false;
    }
    state.commandRing[XHCI_COMMAND_RING_TRBS - 1].parameter = state.commandRingPhys;
    state.commandRing[XHCI_COMMAND_RING_TRBS - 1].status = 0;
    state.commandRing[XHCI_COMMAND_RING_TRBS - 1].control =
        (XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT) | XHCI_LINK_TOGGLE_CYCLE | XHCI_TRB_CYCLE;

    const uint64_t eventRingBytes = XHCI_EVENT_RING_TRBS * sizeof(XHCITransferRequestBlock);
    const uint64_t eventRingPages = (eventRingBytes + PMM::PAGE_SIZE - 1) / PMM::PAGE_SIZE;
    state.eventRing = reinterpret_cast<XHCITransferRequestBlock*>(alloc_dma_pages(eventRingPages, state.eventRingPhys));
    if (!state.eventRing) {
        log_str("[usb:xhci] event ring allocation failed\n");
        return false;
    }

    state.erst = reinterpret_cast<XHCIEventRingSegmentTableEntry*>(alloc_dma_pages(1, state.erstPhys));
    if (!state.erst) {
        log_str("[usb:xhci] ERST allocation failed\n");
        return false;
    }
    state.erst[0].ringSegmentBase = state.eventRingPhys;
    state.erst[0].ringSegmentSize = XHCI_EVENT_RING_TRBS;
    state.erst[0].reserved = 0;

    mmio_write64(state.operationalBase, XHCI_OP_DCBAAP, state.dcbaaPhys);
    mmio_write64(state.operationalBase, XHCI_OP_CRCR, state.commandRingPhys | XHCI_CRCR_RCS);
    mmio_write32(state.operationalBase, XHCI_OP_CONFIG, maxSlots);

    const uint64_t interrupterBase = state.runtimeBase + XHCI_RT_IR0;
    mmio_write32(interrupterBase, XHCI_IR_IMAN, XHCI_IMAN_IP);
    mmio_write32(interrupterBase, XHCI_IR_IMOD, 0);
    mmio_write32(interrupterBase, XHCI_IR_ERSTSZ, 1);
    mmio_write64(interrupterBase, XHCI_IR_ERSTBA, state.erstPhys);
    mmio_write64(interrupterBase, XHCI_IR_ERDP, state.eventRingPhys | XHCI_ERDP_EHB);

    if (PCI::get().registerMSIInterrupt(0, bus, slot, function, &get_xhci_interrupt_handler(), &state.irqVector)) {
        get_xhci_interrupt_handler().claimVector(state.irqVector);
        state.irqRegistered = true;
        state.msiEnabled = true;
        log_str("[usb:xhci] irq msi vector=");
        log_dec(state.irqVector);
        log_str("\n");
    } else if (bind_prt_interrupt(bus, slot, function, state)) {
        // _PRT-routed legacy INTx via the IOAPIC GSI (correct on APIC systems).
    } else if (PCI::get().registerLegacyInterrupt(0, bus, slot, function, &get_xhci_interrupt_handler(),
                                                  &state.irqLine, &state.irqVector)) {
        state.irqRegistered = true;
        state.msiEnabled = false;
        log_str("[usb:xhci] irq legacy line=");
        log_dec(state.irqLine);
        log_str(" vector=");
        log_dec(state.irqVector);
        log_str("\n");
    } else {
        log_str("[usb:xhci] irq registration failed, polling only\n");
    }

    mmio_write32(interrupterBase, XHCI_IR_IMAN, XHCI_IMAN_IP | XHCI_IMAN_IE);

    mmio_write32(state.operationalBase, XHCI_OP_USBSTS, XHCI_STS_EINT | XHCI_STS_PCD);
    command = mmio_read32(state.operationalBase, XHCI_OP_USBCMD);
    mmio_write32(state.operationalBase, XHCI_OP_USBCMD, command | XHCI_CMD_INTE | XHCI_CMD_RUN);
    if (!wait_register_set(state.operationalBase, XHCI_OP_USBSTS, XHCI_STS_HCH, false, 2000000)) {
        log_str("[usb:xhci] run timeout\n");
        return false;
    }

    log_str("[usb:xhci] initialized op=");
    log_hex(state.operationalBase);
    log_str(" runtime=");
    log_hex(state.runtimeBase);
    log_str(" doorbells=");
    log_hex(state.doorbellBase);
    log_str(" dcbaa=");
    log_hex(state.dcbaaPhys);
    log_str(" cmd=");
    log_hex(state.commandRingPhys);
    log_str(" event=");
    log_hex(state.eventRingPhys);
    log_str(" erst=");
    log_hex(state.erstPhys);
    log_str("\n");

    initialize_root_ports(state);

    return true;
}

bool probe_controller(uint8_t bus, uint8_t slot, uint8_t func, XHCIControllerState* state) {
    const uint16_t vendor = PCI::get().readConfig16(0, bus, slot, func, PCI_VENDOR_ID);
    const uint16_t device = PCI::get().readConfig16(0, bus, slot, func, PCI_DEVICE_ID);

    log_boot_str("[usb:xhci] probe ");
    log_boot_dec(bus);
    log_boot_str(":");
    log_boot_dec(slot);
    log_boot_str(".");
    log_boot_dec(func);
    log_boot_str("\n");

    uint64_t mmioBase = 0;
    bool is64BitBar = false;
    if (!read_xhci_bar(bus, slot, func, mmioBase, is64BitBar)) {
        log_boot_str("[usb:xhci] probe failed before init\n");
        return false;
    }

    enable_pci_device(bus, slot, func);
    map_mmio_window(mmioBase, PAGE_SIZE);

    XHCICapabilityRegisters caps = {};
    const uint32_t capHeader = mmio_read32(mmioBase, XHCI_CAP_CAPLENGTH);
    caps.capLength = static_cast<uint8_t>(capHeader & 0xFF);
    caps.hciVersion = static_cast<uint16_t>((capHeader >> 16) & 0xFFFF);
    caps.hcsParams1 = mmio_read32(mmioBase, XHCI_CAP_HCSPARAMS1);
    caps.hcsParams2 = mmio_read32(mmioBase, XHCI_CAP_HCSPARAMS2);
    caps.hcsParams3 = mmio_read32(mmioBase, XHCI_CAP_HCSPARAMS3);
    caps.hccParams1 = mmio_read32(mmioBase, XHCI_CAP_HCCPARAMS1);
    caps.dbOff = mmio_read32(mmioBase, XHCI_CAP_DBOFF) & ~0x3U;
    caps.rtsOff = mmio_read32(mmioBase, XHCI_CAP_RTSOFF) & ~0x1FU;

    const uint8_t maxSlots = static_cast<uint8_t>(caps.hcsParams1 & 0xFF);
    const uint8_t maxPorts = static_cast<uint8_t>((caps.hcsParams1 >> 24) & 0xFF);

    if (caps.capLength < 0x20 || caps.hciVersion == 0 || maxSlots == 0 || maxPorts == 0 ||
        caps.dbOff == 0 || caps.rtsOff == 0) {
        log_str("[usb:xhci] invalid capability registers at ");
        log_hex(mmioBase);
        log_str(" caplen=");
        log_dec(caps.capLength);
        log_str(" version=");
        log_hex(caps.hciVersion);
        log_str(" slots=");
        log_dec(maxSlots);
        log_str(" ports=");
        log_dec(maxPorts);
        log_str("\n");
        return false;
    }

    log_capabilities(bus, slot, func, vendor, device, mmioBase, is64BitBar, caps);
    const bool ok = state && initialize_register_model(bus, slot, func, mmioBase, caps, *state);
    log_boot_str(ok ? "[usb:xhci] controller initialized\n" : "[usb:xhci] controller init failed\n");
    return ok;
}
}

XHCIController& XHCIController::get() {
    static XHCIController instance;
    return instance;
}

bool XHCIController::initialize() {
    controllersFound = 0;
    initializedControllers = 0;

    // Discover xHCI controllers through the shared PCI enumerator, which walks
    // every ECAM segment and follows PCI-to-PCI bridges, rather than re-running
    // a hardcoded segment-0 scan here. Scan on demand if the bus has not been
    // enumerated yet (e.g. when called before the boot-time scan).
    PciBus& pci = PciBus::get();
    if (pci.deviceCount() == 0) {
        pci.scan();
    }

    const size_t deviceCount = pci.deviceCount();
    const PciDeviceInfo* devs = pci.devices();
    for (size_t i = 0; i < deviceCount; ++i) {
        const PciDeviceInfo& dev = devs[i];
        if (dev.classCode != PCI_CLASS_SERIAL_BUS ||
            dev.subclass != PCI_SUBCLASS_USB ||
            dev.progIf != PCI_PROGIF_XHCI) {
            continue;
        }

        // The existing register model addresses controllers on segment 0 only;
        // skip controllers on other segments rather than mis-program them.
        if (dev.segment != 0) {
            log_boot_str("[usb:xhci] skipping controller on non-zero PCI segment\n");
            continue;
        }

        ++controllersFound;
        if (initializedControllers < XHCI_MAX_TRACKED_CONTROLLERS &&
            probe_controller(dev.bus, dev.device, dev.function,
                             &g_controllers[initializedControllers])) {
            ++initializedControllers;
        }
    }

    if (controllersFound == 0) {
        log_boot_str("[usb:xhci] no xHCI controller candidates found during PCI scan\n");
        log_str("[usb:xhci] no controllers found\n");
    } else if (initializedControllers == 0) {
        log_boot_str("[usb:xhci] xHCI candidates were found but none initialized\n");
        log_str("[usb:xhci] no controllers initialized\n");
    } else {
        log_boot_str("[usb:xhci] active controllers=");
        log_boot_dec(initializedControllers);
        log_boot_str("/");
        log_boot_dec(controllersFound);
        log_boot_str("\n");
    }
    return initializedControllers > 0;
}

void XHCIController::poll() {
    handleInterrupt();
    usb_audio_service();
    umod_service_guarded();   // devices for driver modules (and deferred CDC-ECM)
    umod_notify();
    for (uint8_t i = 0; i < initializedControllers; ++i) {
        for (uint16_t slot = 0; slot < XHCI_MAX_SLOTS; ++slot) {
            sync_keyboard_leds(g_controllers[i], g_controllers[i].slots[slot]);
        }
    }
    // This runs inside the boot CPU's timer interrupt, which reschedules
    // itself (Timer::Run) once the interrupt is acknowledged. Yielding here
    // switched away before the EOI, and that CPU never got another tick:
    // USB input (and everything else on the tick) stopped for good.
    g_inputActivity = false;
}

bool XHCIController::needsPoll() const {
    const uint8_t leds = Keyboard::get().lockLeds();
    for (uint8_t i = 0; i < initializedControllers; ++i) {
        const XHCIControllerState& state = g_controllers[i];
        if (!state.mmioBase || !state.eventRing) continue;
        if (usbnet_events_waiting(state)) return true;
        if (umod_service_wanted()) return true;
        for (uint16_t slot = 0; slot < XHCI_MAX_SLOTS; ++slot) {
            const XHCISlotState& s = state.slots[slot];
            if (s.keyboardReady && s.keyboardLedFailures < 3 &&
                !(s.keyboardLedsKnown && s.keyboardLeds == leds)) {
                return true;
            }
        }
    }
    for (const UsbAudioDevice& d : g_usbAudio) {
        if (d.present && d.running && d.epConfigured) return true;
    }
    return false;
}

bool XHCIController::claimPendingInterrupt() {
    for (uint8_t i = 0; i < initializedControllers; ++i) {
        if (controller_has_pending_interrupt(g_controllers[i])) {
            return true;
        }
    }
    return false;
}

bool XHCIController::hasBootKeyboard() const {
    for (uint8_t i = 0; i < initializedControllers; ++i) {
        for (uint16_t slot = 0; slot < XHCI_MAX_SLOTS; ++slot) {
            if (g_controllers[i].slots[slot].keyboardReady) {
                return true;
            }
        }
    }
    return false;
}

bool XHCIController::hasBootMouse() const {
    for (uint8_t i = 0; i < initializedControllers; ++i) {
        for (uint16_t slot = 0; slot < XHCI_MAX_SLOTS; ++slot) {
            if (g_controllers[i].slots[slot].mouseReady) {
                return true;
            }
        }
    }
    return false;
}

void XHCIController::handleInterrupt() {
    for (uint8_t i = 0; i < initializedControllers; ++i) {
        handle_controller_interrupt(g_controllers[i]);
    }
}

// USB Ethernet for src/drivers/net/usb_net.cpp (under the big kernel lock, as
// the rest of this driver; never called from inside drain_events).
namespace usbnet {

namespace {
void poll_events() {
    XHCIControllerState& state = *g_usbnet.controller;
    if (usbnet_events_waiting(state)) {
        handle_controller_interrupt(state);
    }
}
}

bool present() {
    return g_usbnet.ready;
}

bool linkUp() {
    return g_usbnet.ready && g_usbnet.linkUp;
}

void macAddress(uint8_t mac[6]) {
    memcpy(mac, g_usbnet.mac, 6);
}

uint16_t vendorId() {
    return g_usbnet.vendor;
}

uint16_t productId() {
    return g_usbnet.product;
}

bool send(const void* data, size_t length) {
    UsbNetState& net = g_usbnet;
    if (!net.ready || !data || length == 0 || length > USBNET_BUFFER_BYTES) {
        return false;
    }
    usbnet_service_recovery();
    if (net.txInFlight >= USBNET_TX_BUFFERS) {
        poll_events();
        if (net.txInFlight >= USBNET_TX_BUFFERS) {
            return false;
        }
    }
    // Transfers complete in order, so the oldest buffer is free again.
    const uint32_t buffer = net.txNext;
    const uint64_t phys = net.txBuffersPhys + static_cast<uint64_t>(buffer) * USBNET_BUFFER_BYTES;
    memcpy(net.txBuffers + static_cast<size_t>(buffer) * USBNET_BUFFER_BYTES, data, length);

    XHCITransferRequestBlock trb = {};
    trb.parameter = phys;
    trb.status = static_cast<uint32_t>(length);
    trb.control = (XHCI_TRB_TYPE_NORMAL << XHCI_TRB_TYPE_SHIFT) | XHCI_TRB_IOC;
    net.txTrbIsFrame[ring_enqueue(net.txRing, trb)] = true;
    if (length % net.outMaxPacket == 0) {
        // A frame that fills its last packet ends with a zero-length one.
        trb.status = 0;
        trb.control = XHCI_TRB_TYPE_NORMAL << XHCI_TRB_TYPE_SHIFT;
        net.txTrbIsFrame[ring_enqueue(net.txRing, trb)] = false;
    }
    ++net.txInFlight;
    net.txNext = (buffer + 1) % USBNET_TX_BUFFERS;
    asm volatile("" ::: "memory");
    mmio_write32(net.controller->doorbellBase, net.slotId * 4, net.outDci);
    return true;
}

int receive(void* buffer, size_t maxLength) {
    UsbNetState& net = g_usbnet;
    if (!net.ready || !buffer || maxLength == 0) {
        return -1;
    }
    usbnet_service_recovery();
    if (net.readyCount == 0) {
        poll_events();
        if (net.readyCount == 0) {
            return -1;
        }
    }
    const uint32_t rxBuffer = net.readyBuffer[net.readyHead];
    const size_t length = net.readyLength[net.readyHead];
    net.readyHead = (net.readyHead + 1) % USBNET_RX_BUFFERS;
    --net.readyCount;
    const size_t copied = length < maxLength ? length : maxLength;
    memcpy(buffer, net.rxBuffers + static_cast<size_t>(rxBuffer) * USBNET_BUFFER_BYTES, copied);
    usbnet_post_rx(*net.controller, rxBuffer);
    return static_cast<int>(copied);
}

}  // namespace usbnet

// USB devices for driver modules (IdrvKernelApi usb*; umod_* above).
namespace usbmod {

int registerDriver(const IdrvUsbDriverOps* ops, void* context) {
    if (!ops || ops->size < sizeof(IdrvUsbDriverOps) || !ops->probe) return IDRV_EINVAL;
    if (g_umodDriverCount >= UMOD_MAX_DRIVERS) return IDRV_ENOMEM;
    g_umodDrivers[g_umodDriverCount++] = {ops, context};
    for (UmodDevice& d : g_umod) {
        if (d.present && !d.gone && d.owner < 0 && !d.builtin) d.offerPending = true;
    }
    umod_service_guarded();   // the devices already there, now
    return IDRV_OK;
}

int control(void* device, uint8_t requestType, uint8_t request, uint16_t value, uint16_t index, void* data,
            uint16_t length, uint32_t timeoutMs) {
    UmodDevice* d = umod_of(device);
    return d ? umod_control(*d, requestType, request, value, index, data, length, timeoutMs) : UMOD_EINVAL;
}

int setConfiguration(void* device, uint8_t value) {
    UmodDevice* d = umod_of(device);
    return d ? umod_set_configuration(*d, value) : UMOD_EINVAL;
}

int setInterface(void* device, uint8_t interface, uint8_t alternate) {
    UmodDevice* d = umod_of(device);
    return d ? umod_set_interface(*d, interface, alternate) : UMOD_EINVAL;
}

int submit(void* device, uint8_t endpoint, void* buffer, uint32_t length, uint32_t flags, void* cookie) {
    UmodDevice* d = umod_of(device);
    return d ? umod_submit(*d, endpoint, buffer, length, flags, cookie) : UMOD_EINVAL;
}

int cancel(void* device, uint8_t endpoint, void* cookie) {
    UmodDevice* d = umod_of(device);
    return d ? umod_cancel(*d, endpoint, cookie) : UMOD_EINVAL;
}

int clearHalt(void* device, uint8_t endpoint) {
    UmodDevice* d = umod_of(device);
    return d ? umod_clear_halt(*d, endpoint) : UMOD_EINVAL;
}

int reap(void* device, IdrvUsbCompletion* out, uint32_t max) {
    UmodDevice* d = umod_of(device);
    if (!d || (!out && max)) return UMOD_EINVAL;
    if (!d->gone) {
        handle_controller_interrupt(*d->controller);   // interrupts are off: read the events here
    }
    uint32_t n = 0;
    while (n < max && d->doneCount > 0) {
        out[n++] = d->done[d->doneHead];
        d->doneHead = (d->doneHead + 1) % UMOD_DONE;
        --d->doneCount;
    }
    if (d->doneLost) {
        log_str("[usb] a module lost ");
        log_dec(d->doneLost);
        log_str(" completions (it did not reap)\n");
        d->doneLost = 0;
    }
    return n == 0 && d->gone ? UMOD_ESHUTDOWN : static_cast<int>(n);
}

void release(void* device) {
    UmodDevice* d = umod_of(device);
    if (!d) return;
    if (!d->gone) {
        umod_set_configuration(*d, 0);   // given back: unconfigured, for whoever comes next
        d->owner = -1;
        return;
    }
    command_disable_slot(*d->controller, d->slotId);
    umod_release_resources(*d);
}

void settle() {
    g_umodSettled = true;
    umod_service_guarded();
}

}  // namespace usbmod

