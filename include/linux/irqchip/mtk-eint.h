/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_IRQCHIP_MTK_EINT_H
#define _LINUX_IRQCHIP_MTK_EINT_H

#include <linux/types.h>

bool mtk_eint_wake_pending(unsigned int eint);

#endif
