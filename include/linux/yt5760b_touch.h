/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_YT5760B_TOUCH_H
#define _LINUX_YT5760B_TOUCH_H

#include <linux/types.h>

void yt5760b_touch_set_acc(bool on);

#ifdef CONFIG_YT5760B_BEZEL_WAKE
bool yt5760b_touch_acc_on(void);
void yt5760b_touch_set_blank_wake(bool enable);
void yt5760b_panel_acc_off(void);
#endif

#endif
