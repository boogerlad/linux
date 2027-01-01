/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __LINUX_USB_TIPD_H
#define __LINUX_USB_TIPD_H

#include <linux/types.h>

struct fwnode_handle;
struct usb_role_switch;

int tipd_port_replug(struct usb_role_switch *sw, u8 seconds);
bool tipd_port_recheck_display(struct fwnode_handle *connector, void (*gone)(void *data),
			       void *data);

#endif /* __LINUX_USB_TIPD_H */
