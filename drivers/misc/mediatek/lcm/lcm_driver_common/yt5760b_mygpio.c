// SPDX-License-Identifier: GPL-2.0
#include <linux/compat.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/uaccess.h>

#include <linux/delay.h>
#include <linux/gpio.h>
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/of_gpio.h>

#include "yt5760b_adau1701.h"

#define XY_AMP_ON  _IOW('U', 0x55, int)
#define XY_AMP_OFF _IOW('U', 0x56, int)
#define XY_MUTE_ON _IOW('U', 0x69, int)
#define XY_MUTE_OFF _IOW('U', 0x6a, int)
#define XY_GET_MIPI_IC_NAME _IOWR('U', 0x89, char[64])

/* Keep the factory amp_ctrl line separate from the DSP mute GPIO. */
static DEFINE_MUTEX(amp_lock);
static int amp_gpio = -1;

static int xyauto_amp_request(struct file *file, unsigned int cmd)
{
	struct miscdevice *misc = file->private_data;
	struct device_node *np;
	char caller[TASK_COMM_LEN];
	int gpio, level, ret = 0;

	mutex_lock(&amp_lock);
	if (!gpio_is_valid(amp_gpio)) {
		np = of_find_compatible_node(NULL, NULL, "mediatek,ac8257-mygpio");
		if (!np) {
			ret = -ENODEV;
			goto out;
		}
		gpio = of_get_named_gpio(np, "amp_ctrl", 0);
		of_node_put(np);
		if (gpio < 0) {
			ret = gpio;
			goto out;
		}
		ret = devm_gpio_request(misc->this_device, gpio, "xyauto-amp-ctrl");
		if (ret)
			goto out;
		amp_gpio = gpio;
	}
	ret = gpio_direction_output(amp_gpio, 1);
	if (!ret) {
		msleep(100);
		gpio_set_value_cansleep(amp_gpio, cmd == XY_AMP_ON);
	}
out:
	/* Sample before allowing another request to change the line. */
	level = gpio_is_valid(amp_gpio) ? gpio_get_value_cansleep(amp_gpio) : -ENODEV;
	get_task_comm(caller, current);
	dev_info(misc->this_device,
		 "amp_ioctl cmd=%#x pid=%d tid=%d comm=%s ret=%d gpio=%d level=%d\n",
		 cmd, task_tgid_nr(current), task_pid_nr(current), caller,
		 ret, amp_gpio, level);
	mutex_unlock(&amp_lock);
	return ret;
}

static long xyauto_gpio_ioctl(struct file *file, unsigned int cmd,
			      unsigned long arg)
{
	/* This LVDS board has no MIPI panel-name record. Stock copies strlen
	 * bytes; libSerial_key clears its 64-byte buffer before the ioctl.
	 */
	static const char panel_name[] = "unknown";

	BUILD_BUG_ON(XY_GET_MIPI_IC_NAME != 0xc0405589U);
	if (IS_ENABLED(CONFIG_YT5760B_ADAU1701_AUDIO)) {
		if (cmd == XY_AMP_ON || cmd == XY_AMP_OFF)
			return xyauto_amp_request(file, cmd);
		/* libSerial_key selects mute state with the command number. */
		if (cmd == XY_MUTE_ON || cmd == XY_MUTE_OFF)
			return yt5760b_adau1701_set_android_mute(cmd == XY_MUTE_ON);
	}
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
