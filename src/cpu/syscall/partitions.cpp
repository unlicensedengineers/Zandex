// PartitionList / PartitionSetType / PartitionMount / PartitionInfo: the disks'
// GPT partitions (DiskRegistry), for the installer. Any partition can be
// claimed (PartitionClaim: the user chose to erase it), except the EFI system
// partition, Microsoft reserved and the root; the EFI system partition can be
// mounted read-write for the boot files. EfiVariable: the firmware's
// variables, for the boot menu entry.
#include <cpu/syscall/syscall.hpp>

#include <boot/efi_runtime.hpp>
#include <common/string.hpp>
#include <cpu/cereal/cereal.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <fs/ext4/ext4.hpp>
#include <fs/fat32/fat32.hpp>
#include <fs/partition/disk_registry.hpp>
#include <fs/partition/partition.hpp>
#include <fs/storage/storage_lock.hpp>
#include <fs/vfs/vfs.hpp>
#include <memory/heap.hpp>

namespace {
bool privileged() {
    Process* current = Scheduler::get().getCurrentProcess();
    return current && current->isPrivileged();
}

bool isRoot() {
    Process* current = Scheduler::get().getCurrentProcess();
    return current && current->getUID() == 0;
}

uint64_t errnoResult(int negative) {
    return static_cast<uint64_t>(static_cast<int64_t>(negative));
}

void copyText(char* out, size_t size, const char* text) {
    size_t n = 0;
    for (; text && text[n] && n + 1 < size; ++n) out[n] = text[n];
    out[n] = 0;
}
}  // namespace

uint64_t Syscall::sys_partition_list(uint64_t buffer, uint64_t capacity) {
    const size_t count = DiskRegistry::count();
    for (size_t i = 0; buffer != 0 && i < count && i < capacity; ++i) {
        const DiskRegistry::Partition* p = DiskRegistry::at(i);
        PartitionRecord record = {};
        record.disk = p->disk;
        record.index = p->index;
        record.startByte = p->startByte;
        record.lengthByte = p->lengthByte;
        memcpy(record.typeGuid, p->typeGuid, 16);
        memcpy(record.uniqueGuid, p->uniqueGuid, 16);
        memcpy(record.name, p->name, sizeof(record.name));
        record.flags = (p->instantOS ? PartitionInstantOS : 0u) | (p->esp ? PartitionEsp : 0u) |
                       (p->mounted ? PartitionMounted : 0u) | (p->readOnlyMount ? PartitionReadOnlyMount : 0u);
        if (!copyToUser(buffer + i * sizeof(PartitionRecord), &record, sizeof(record))) {
            return syscall_error(SysErrInvalid);
        }
    }
    return count;
}

uint64_t Syscall::sys_partition_info(uint64_t disk, uint64_t index, uint64_t details) {
    DiskRegistry::Partition* p = DiskRegistry::find(static_cast<uint32_t>(disk), static_cast<uint32_t>(index));
    if (!p) {
        return syscall_error(SysErrNoEntry);
    }
    DiskRegistry::probeType(*p);
    PartitionDetails out = {};
    copyText(out.fsType, sizeof(out.fsType), p->fsType);
    copyText(out.label, sizeof(out.label), p->label);
    copyText(out.mountPath, sizeof(out.mountPath), p->mountPath);
    out.flags = p->readOnlyMount ? PartitionDetailReadOnly : 0u;
    if (details == 0 || !copyToUser(details, &out, sizeof(out))) {
        return syscall_error(SysErrInvalid);
    }
    return 0;
}

uint64_t Syscall::sys_partition_set_type(uint64_t disk, uint64_t index, uint64_t flags) {
    if (!privileged()) {
        return syscall_error(SysErrPermission);
    }
    DiskRegistry::Partition* p = DiskRegistry::find(static_cast<uint32_t>(disk), static_cast<uint32_t>(index));
    if (!p) {
        return syscall_error(SysErrNoEntry);
    }
    const int result = DiskRegistry::setInstantOSType(*p, (flags & PartitionClaim) != 0);
    return result == 0 ? 0 : errnoResult(result);
}

uint64_t Syscall::sys_partition_mount(uint64_t disk, uint64_t index, uint64_t path) {
    if (!privileged()) {
        return syscall_error(SysErrPermission);
    }
    DiskRegistry::Partition* p = DiskRegistry::find(static_cast<uint32_t>(disk), static_cast<uint32_t>(index));
    if (!p) {
        return syscall_error(SysErrNoEntry);
    }
    if (!p->esp && (!p->instantOS || !p->device)) {
        return syscall_error(SysErrAccess);   // another system's: never mounted writable
    }
    if (p->mounted) {
        return syscall_error(SysErrBusy);
    }
    char where[256];
    if (path == 0 || !copyStringFromUser(path, where, sizeof(where)) || where[0] != '/') {
        return syscall_error(SysErrInvalid);
    }
    FileSystem* fs = nullptr;
    if (p->esp) {
        // The boot files: FAT32, read-write. Its read-only view under
        // /XTDrives goes first, so the two never disagree.
        BlockDevice* whole = DiskRegistry::diskDevice(p->disk);
        if (!whole) {
            return syscall_error(SysErrNoEntry);
        }
        auto* device = new PartitionBlockDevice(whole, p->startByte, p->lengthByte);
        bool fat = false;
        {
            StorageLock::Section storage;
            fat = FAT32FS::probe(device);
        }
        if (!fat) {
            delete device;
            return syscall_error(SysErrInvalid);
        }
        if (p->readOnlyMount) {
            VFS::get().detach(p->mountPath);
            p->readOnlyMount = false;
            p->mountPath[0] = 0;
        }
        fs = new FAT32FS(device);
    } else {
        if (!Ext4FS::probe(p->device)) {
            return syscall_error(SysErrInvalid);   // only ext4 (the installer's)
        }
        fs = new Ext4FS(p->device);
    }
    if (!fs) {
        return syscall_error(SysErrNoMemory);
    }
    const int result = VFS::get().mount(fs, where);
    if (result != 0) {
        delete fs;
        return syscall_error(SysErrIO);
    }
    p->mounted = true;
    copyText(p->mountPath, sizeof(p->mountPath), where);
    Cereal::get().write(p->esp ? "[storage] EFI system partition mounted read-write for the boot files\n"
                               : "[storage] InstantOS partition mounted\n");
    return 0;
}

uint64_t Syscall::sys_efi_variable(uint64_t op, uint64_t request) {
    if (op == EfiVarStatus) {
        return EfiRuntime::available() ? 1 : 0;
    }
    if (!privileged()) {
        return syscall_error(SysErrPermission);
    }
    if (op == EfiVarSet && !isRoot()) {
        return syscall_error(SysErrPermission);
    }
    EfiVariableRequest req;
    if (request == 0 || !copyFromUser(&req, request, sizeof(req))) {
        return syscall_error(SysErrInvalid);
    }
    req.name[127] = 0;
    constexpr uint64_t kMaxData = 64 * 1024;
    int result = -22;
    if (op == EfiVarNextName) {
        uint64_t bytes = sizeof(req.name);
        result = EfiRuntime::nextVariableName(req.name, &bytes, req.guid);
        req.size = bytes;
    } else if (op == EfiVarGet) {
        const uint64_t capacity = req.size < kMaxData ? req.size : kMaxData;
        void* data = capacity ? kmalloc(capacity) : nullptr;
        if (capacity && !data) {
            return syscall_error(SysErrNoMemory);
        }
        uint64_t size = capacity;
        result = EfiRuntime::getVariable(req.name, req.guid, &req.attributes, data, &size);
        req.size = size;
        if (result == 0 && size && !copyToUser(req.data, data, size)) {
            result = -14;
        }
        if (data) kfree(data);
    } else if (op == EfiVarSet) {
        if (req.size > kMaxData) {
            return syscall_error(SysErrInvalid);
        }
        void* data = req.size ? kmalloc(req.size) : nullptr;
        if (req.size && (!data || !copyFromUser(data, req.data, req.size))) {
            if (data) kfree(data);
            return syscall_error(SysErrInvalid);
        }
        result = EfiRuntime::setVariable(req.name, req.guid, req.attributes, data, req.size);
        if (data) kfree(data);
        Cereal::get().write(result == 0 ? "[efi] a variable was set\n" : "[efi] setting a variable failed\n");
    }
    if (!copyToUser(request, &req, sizeof(req))) {
        return syscall_error(SysErrInvalid);
    }
    return result == 0 ? 0 : errnoResult(result);
}
