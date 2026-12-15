#pragma once

#include <stdint.h>
#include <stddef.h>

class XHCIController {
public:
    static XHCIController& get();

    bool initialize();
    void poll();
    // Whether poll() has anything to do, from memory alone (no register
    // reads, no lock): an event in a ring, a keyboard's lights to set, a USB
    // audio stream to watch. Racy reads: a miss is caught at the next tick.
    bool needsPoll() const;
    bool claimPendingInterrupt();
    void handleInterrupt();

    uint8_t controllerCount() const { return controllersFound; }
    uint8_t initializedControllerCount() const { return initializedControllers; }
    bool hasInitializedController() const { return initializedControllers > 0; }
    bool hasBootKeyboard() const;
    bool hasBootMouse() const;

private:
    XHCIController() = default;

    uint8_t controllersFound = 0;
    uint8_t initializedControllers = 0;
};

// The USB Ethernet adapter (CDC-ECM) xHCI enumeration found, if any; the
// NetDevice over it is src/drivers/net/usb_net.cpp.
namespace usbnet {
bool present();
bool linkUp();
void macAddress(uint8_t mac[6]);
uint16_t vendorId();
uint16_t productId();
bool send(const void* data, size_t length);
int receive(void* buffer, size_t maxLength);   // -1 when no frame is waiting
}

// USB devices for driver modules: IdrvKernelApi's usb* (include/idrv/idrv.h).
struct IdrvUsbDriverOps;
struct IdrvUsbCompletion;
namespace usbmod {
int registerDriver(const IdrvUsbDriverOps* ops, void* context);
int control(void* device, uint8_t requestType, uint8_t request, uint16_t value, uint16_t index, void* data,
            uint16_t length, uint32_t timeoutMs);
int setConfiguration(void* device, uint8_t value);
int setInterface(void* device, uint8_t interface, uint8_t alternate);
int submit(void* device, uint8_t endpoint, void* buffer, uint32_t length, uint32_t flags, void* cookie);
int cancel(void* device, uint8_t endpoint, void* cookie);
int clearHalt(void* device, uint8_t endpoint);
int reap(void* device, IdrvUsbCompletion* out, uint32_t max);
void release(void* device);
// The boot modules are loaded: a USB Ethernet adapter none of them took goes
// to the built-in CDC-ECM driver from now on.
void settle();
}
