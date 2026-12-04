#pragma once

#include <stddef.h>
#include <stdint.h>

struct BootInfo;

// The firmware's runtime services, after ExitBootServices: UEFI variables
// (the boot menu's Boot#### entries and BootOrder, which the installer
// writes). iboot passes the system table (BootInfo::efiSystemTable); nothing
// calls SetVirtualAddressMap, so the services run in the firmware's own
// identity mapping, which the kernel's page tables keep (VMM::Initialize
// copies the firmware's). Each call switches to the kernel's address space
// and holds the big kernel lock, so calls never overlap.
namespace EfiRuntime {

void initialize(const BootInfo* bootInfo);
bool available();

// Results are 0 or -errno: ENOENT not found, ERANGE the buffer is too
// small (*size then holds what is needed), EINVAL, ENOSPC no room in the
// variable store, EROFS write-protected, EPERM refused (secure boot), EIO,
// ENOSYS without runtime services.
int getVariable(const uint16_t* name, const uint8_t guid[16], uint32_t* attributes, void* data, uint64_t* size);
int setVariable(const uint16_t* name, const uint8_t guid[16], uint32_t attributes, const void* data, uint64_t size);
// The variable after `name` (an empty name starts); nameBytes is the buffer's
// size in bytes in, the name's out.
int nextVariableName(uint16_t* name, uint64_t* nameBytes, uint8_t guid[16]);

}  // namespace EfiRuntime
