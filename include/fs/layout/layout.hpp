#pragma once

#include <stddef.h>

// The file system's top level (plans/layout.md): beside the Unix directories
// POSIX software expects (/bin, /lib, /etc, ...), which stay where they are,
//
//   /Apps/<Name>/      app bundles: app.json, NAME.app, its icon (stuff/)
//   /System/Assets/    icons, cursors, backgrounds, images, fonts
//   /System/Drivers/   the .idrv driver modules
//   /Users/            the users' homes (empty until step 4)
//   /XTDrives/<label>  the other partitions, read-only (fs/partition/other_mounts.hpp)
//
// A live boot (or a test disk) takes /System and the bundles from the initrd,
// as it does /bin; an installed system has its own, copied by instant-install,
// and the initrd fills only what it lacks (a system not updated yet).
namespace Layout {

// /System, the initrd's bundles at /Apps/<Name> (one mount each, so a root
// disk's own /Apps shows beside them), and /Apps and /Users as empty
// read-only directories when the root has none.
void mountSystemTrees(void* initrd, size_t initrdSize, bool installedRoot);

// The old names of what moved (/mnt, /lib/drivers, /bin/icons, /bin/*.ttf,
// /bin/<app>, /opt/ladybird), as VFS aliases; each only when nothing is
// there under that name (an installed system not updated yet keeps its own).
// Remove once nothing uses them (plans/layout.md).
void addCompatibilityAliases();

}  // namespace Layout
