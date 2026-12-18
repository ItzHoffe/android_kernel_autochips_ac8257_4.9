/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_YT5760B_I2S_H
#define _LINUX_YT5760B_I2S_H

#ifdef CONFIG_YT5760B_ADAU1701_AUDIO
int yt5760b_dsp_select_i2s1(void);
#else
static inline int yt5760b_dsp_select_i2s1(void) { return 0; }
#endif

#endif
