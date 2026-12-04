#include <boot/efi_runtime.hpp>

#include <common/string.hpp>
#include <cpu/cereal/cereal.hpp>
#include <iboot/memory.hpp>
#include <memory/vmm.hpp>

namespace {

EFI_RUNTIME_SERVICES* gRuntime = nullptr;

int errnoOf(EFI_STATUS status) {
    switch (status) {
        case EFI_SUCCESS: return 0;
        case EFI_NOT_FOUND: return -2;              // ENOENT
        case EFI_BUFFER_TOO_SMALL: return -34;      // ERANGE
        case EFI_INVALID_PARAMETER: return -22;     // EINVAL
        case EFI_OUT_OF_RESOURCES: return -28;      // ENOSPC
        case EFI_WRITE_PROTECTED: return -30;       // EROFS
        case EFI_SECURITY_VIOLATION: return -1;     // EPERM
        case EFI_UNSUPPORTED: return -38;           // ENOSYS
        default: return -5;                         // EIO
    }
}

// Runs `call` in the kernel's address space (the firmware's identity map
// without any program's pages over it), then goes back.
template <typename Call>
EFI_STATUS inKernelSpace(Call call) {
    uint64_t saved = 0;
    asm volatile("mov %%cr3, %0" : "=r"(saved));
    const uint64_t kernel = reinterpret_cast<uint64_t>(VMM::GetKernelAddressSpace());
    if (kernel && kernel != (saved & ~0xFFFULL)) {
        asm volatile("mov %0, %%cr3" : : "r"(kernel) : "memory");
    }
    const EFI_STATUS status = call();
    if (kernel && kernel != (saved & ~0xFFFULL)) {
        asm volatile("mov %0, %%cr3" : : "r"(saved) : "memory");
    }
    return status;
}

}  // namespace

namespace EfiRuntime {

void initialize(const BootInfo* bootInfo) {
    gRuntime = nullptr;
    if (!bootInfo || bootInfo->efiMagic != kBootEfiMagic || bootInfo->efiSystemTable == 0) {
        Cereal::get().write("[efi] no system table from the boot loader: no UEFI variables\n");
        return;
    }
    auto* table = reinterpret_cast<EFI_SYSTEM_TABLE*>(bootInfo->efiSystemTable);
    if (table->Hdr.Signature != EFI_SYSTEM_TABLE_SIGNATURE || !table->RuntimeServices ||
        table->RuntimeServices->Hdr.Signature != EFI_RUNTIME_SERVICES_SIGNATURE) {
        Cereal::get().write("[efi] the system table is not valid: no UEFI variables\n");
        return;
    }
    gRuntime = table->RuntimeServices;
    Cereal::get().write("[efi] runtime services found: UEFI variables available\n");
}

bool available() {
    return gRuntime != nullptr;
}

int getVariable(const uint16_t* name, const uint8_t guid[16], uint32_t* attributes, void* data, uint64_t* size) {
    if (!gRuntime) return -38;
    EFI_GUID vendor;
    memcpy(&vendor, guid, sizeof(vendor));
    UINT32 attrs = 0;
    UINTN length = static_cast<UINTN>(*size);
    const EFI_STATUS status = inKernelSpace([&] {
        return gRuntime->GetVariable(const_cast<CHAR16*>(reinterpret_cast<const CHAR16*>(name)), &vendor, &attrs,
                                     &length, data);
    });
    *size = length;
    if (attributes) *attributes = attrs;
    return errnoOf(status);
}

int setVariable(const uint16_t* name, const uint8_t guid[16], uint32_t attributes, const void* data, uint64_t size) {
    if (!gRuntime) return -38;
    EFI_GUID vendor;
    memcpy(&vendor, guid, sizeof(vendor));
    const EFI_STATUS status = inKernelSpace([&] {
        return gRuntime->SetVariable(const_cast<CHAR16*>(reinterpret_cast<const CHAR16*>(name)), &vendor, attributes,
                                     static_cast<UINTN>(size), const_cast<void*>(data));
    });
    return errnoOf(status);
}

int nextVariableName(uint16_t* name, uint64_t* nameBytes, uint8_t guid[16]) {
    if (!gRuntime) return -38;
    EFI_GUID vendor;
    memcpy(&vendor, guid, sizeof(vendor));
    UINTN length = static_cast<UINTN>(*nameBytes);
    const EFI_STATUS status = inKernelSpace([&] {
        return gRuntime->GetNextVariableName(&length, reinterpret_cast<CHAR16*>(name), &vendor);
    });
    *nameBytes = length;
    memcpy(guid, &vendor, sizeof(vendor));
    return errnoOf(status);
}

}  // namespace EfiRuntime
