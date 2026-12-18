/* Source-bounded XDJ-XZ TSC2007 touchscreen converter. */
#ifndef HW_MISC_IMX6_TSC2007_H
#define HW_MISC_IMX6_TSC2007_H

#include "hw/i2c/i2c.h"

#define TYPE_IMX6_XDJ_TSC2007 "imx6-xdj-tsc2007"
OBJECT_DECLARE_SIMPLE_TYPE(IMX6XDJTSC2007State, IMX6_XDJ_TSC2007)

/* Re-drive the active-low PENIRQ level after its board GPIO is connected. */
void imx6_xdj_tsc2007_drive_penirq(IMX6XDJTSC2007State *s);

#endif /* HW_MISC_IMX6_TSC2007_H */
