// SPDX-License-Identifier: GPL-2.0
#include <linux/compat.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/uaccess.h>

#define XY_GET_MIPI_IC_NAME _IOWR('U', 0x89, char[64])

static long xyauto_gpio_ioctl(struct file *file, unsigned int cmd,
			      unsigned long arg)
{
	/* This LVDS board has no MIPI panel-name record. Stock copies strlen
	 * bytes; libSerial_key clears its 64-byte buffer before the ioctl.
	 */
	static const char panel_name[] = "unknown";

	BUILD_BUG_ON(XY_GET_MIPI_IC_NAME != 0xc0405589U);
	if (cmd != XY_GET_MIPI_IC_NAME)
		return -ENOTTY;

	return copy_to_user((void __user *)arg, panel_name,
			    sizeof(panel_name) - 1) ? -EFAULT : 0;
}

#ifdef CONFIG_COMPAT
static long xyauto_gpio_compat_ioctl(struct file *file, unsigned int cmd,
				     unsigned long arg)
{
	return xyauto_gpio_ioctl(file, cmd, (unsigned long)compat_ptr(arg));
}
#endif

static const struct file_operations xyauto_gpio_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = xyauto_gpio_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = xyauto_gpio_compat_ioctl,
#endif
	.llseek = no_llseek,
};

static struct miscdevice xyauto_gpio = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "mygpio",
	.fops = &xyauto_gpio_fops,
};

module_misc_device(xyauto_gpio);
MODULE_LICENSE("GPL");
