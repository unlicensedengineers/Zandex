/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_WRAP_OF_H
#define _LKPI_WRAP_OF_H
#include <lkpi/lkpi.h>
/* No device tree: every lookup finds nothing. */
struct device_node;
struct property;
#define of_property_read_bool(np, name) false
#define of_property_present(np, name) false
#define of_property_read_u32(np, name, v) (-EINVAL)
#define of_property_read_u32_array(np, name, v, n) (-EINVAL)
#define of_property_read_string(np, name, s) (-EINVAL)
#define of_node_put(np) do { (void)(np); } while (0)
#define of_node_get(np) (np)
#define of_node_name_eq(np, name) false
#define of_fwnode_handle(np) ((struct fwnode_handle*)NULL)
#define of_get_parent(np) ((struct device_node*)NULL)
#define of_get_child_by_name(np, name) ((struct device_node*)NULL)
#define of_driver_match_device(dev, drv) 0
#define of_device_uevent_modalias(dev, env) (-ENODEV)
#define of_device_is_available(np) false
#define of_match_node(m, np) NULL
#define for_each_available_child_of_node(parent, child) for ((child) = NULL; (child); )
#define for_each_child_of_node(parent, child) for ((child) = NULL; (child); )
#endif
