/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_WRAP_GPIO_CONSUMER_H
#define _LKPI_WRAP_GPIO_CONSUMER_H
#include <lkpi/lkpi.h>
/* No GPIO controllers: optional lines are absent, required ones missing. */
struct gpio_desc;
enum gpiod_flags { GPIOD_ASIS = 0, GPIOD_IN = 1, GPIOD_OUT_LOW = 3, GPIOD_OUT_HIGH = 7, GPIOD_OUT_LOW_OPEN_DRAIN = 11,
                   GPIOD_OUT_HIGH_OPEN_DRAIN = 15 };
#define devm_gpiod_get(dev, con, flags) ((struct gpio_desc*)ERR_PTR(-ENOENT))
#define devm_gpiod_get_optional(dev, con, flags) ((struct gpio_desc*)NULL)
#define gpiod_get_optional(dev, con, flags) ((struct gpio_desc*)NULL)
#define gpiod_to_irq(d) (-ENXIO)
#define fwnode_gpiod_get_index(fw, con, i, flags, label) ((struct gpio_desc*)ERR_PTR(-ENOENT))
#define gpiod_get_value_cansleep(d) 0
#define gpiod_set_value(d, v) do { (void)(d); } while (0)
#define gpiod_set_value_cansleep(d, v) do { (void)(d); } while (0)
#define gpiod_put(d) do { (void)(d); } while (0)
#define gpiod_set_consumer_name(d, name) 0
#endif
