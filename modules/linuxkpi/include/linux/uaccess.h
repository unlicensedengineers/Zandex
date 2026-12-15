/* SPDX-License-Identifier: GPL-2.0 */
/* "User" buffers reach the layer as kernel copies (the ioctl paths copy them
 * in and out), so these are plain copies that never fault. */
#ifndef _LKPI_WRAP_UACCESS_H
#define _LKPI_WRAP_UACCESS_H
#include <lkpi/lkpi.h>
/* copy_from_user/copy_to_user: lkpi/kernel.h (Linux has them everywhere) */
#endif
