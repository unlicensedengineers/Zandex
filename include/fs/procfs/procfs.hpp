#pragma once

#include <fs/vfs/vfs.hpp>

// /proc, read-only, made up when read (src/fs/procfs/procfs.cpp): what Linux
// programs read there and Zandex can answer. cpuinfo, meminfo, stat, uptime,
// loadavg, version, filesystems, mounts (the VFS's mount table, what Java's
// FileStore and getmntent look for), self (a link to the reader's own
// process) and a directory per process: exe, cwd, cmdline, comm, status,
// stat, mounts. Files report size 0, as Linux's do; a node is made per
// lookup and freed when the VFS lets go of it.
class ProcFS : public FileSystem {
public:
    ProcFS();
    int mount(const char* path) override;
    int unmount() override { return -1; }
    VNode* getRoot() override { return &root_; }
    void releaseNode(VNode* node) override;

private:
    VNode root_;
};

// /sys/devices/system/cpu (online, possible, present, cpuN/topology), written
// once into the RamFS at /sys.
void publishCpuSysfs();
