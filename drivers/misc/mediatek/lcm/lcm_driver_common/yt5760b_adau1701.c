/* SPDX-License-Identifier: GPL-2.0 */
/* Stock XYAuto userspace ABI for the board's externally programmed DSP. */
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/gpio.h>
#include <linux/i2c.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of_gpio.h>
#include <linux/of_platform.h>
#include <linux/pinctrl/consumer.h>
#include <linux/uaccess.h>
#include <asm/unaligned.h>

#define PROFILE "yt5760b-adau1701.bin"
#define UNITY 0x00800000
static DEFINE_MUTEX(dsp_lock);
static struct i2c_client *dsp;
static struct pinctrl *pins;
static int amp;
static u32 gain;
static bool have_gain, muted, ready;
static unsigned int route;
static const struct firmware *profile;

static int send_packet(const u8 *data, size_t size)
{
	int ret = i2c_master_send(dsp, data, size);
	return ret == size ? 0 : (ret < 0 ? ret : -EIO);
}

static int select_pin(const char *name)
{
	struct pinctrl_state *s = pinctrl_lookup_state(pins, name);
	return IS_ERR(s) ? PTR_ERR(s) : pinctrl_select_state(pins, s);
}

static int load_gain(u8 addr, u32 value, bool volume)
{
	u8 data[] = {8, 0x10, 0, 0, 0, 0, 0};
	u8 target[] = {8, 0x15, 0, addr};
	const u8 slew[] = {8, 0x11, 0, 0, 0, 8, 0};
	const u8 slew_addr[] = {8, 0x16, 0, 11};
	const u8 commit[] = {8, 0x1c, 0, 0xbc};
	int ret;

	put_unaligned_be32(value, data + 3);
	ret = send_packet(data, sizeof(data));
	if (!ret)
		ret = send_packet(target, sizeof(target));
	if (!ret && volume)
		ret = send_packet(slew, sizeof(slew));
	if (!ret && volume)
		ret = send_packet(slew_addr, sizeof(slew_addr));
	if (!ret)
		ret = send_packet(commit, sizeof(commit));
	usleep_range(100, 200);
	return ret;
}

static int input_gain(u8 addr, bool on)
{
	int ret = load_gain(addr, on ? UNITY : 0, false);
	return ret ? ret : load_gain(addr + 2, on ? UNITY : 0, false);
}

static int set_route(unsigned int n)
{
	bool analog = n != 0x6b;
	int ret = 0;

	if (analog) {
		ret = select_pin(n == 0x6d || n == 0x65 ? "adau1701_a1" : "adau1701_a0");
		if (!ret)
			ret = select_pin(n == 0x6e || n == 0x65 ? "adau1701_b0" : "adau1701_b1");
	}
	if (!ret)
		ret = input_gain(0, analog);
	if (!ret)
		ret = input_gain(4, n != 0x65);
	return ret;
}

static int enable_dsp(void)
{
	const u8 *p = profile->data;
	size_t pos = 0;
	unsigned int i;
	int ret;

	gpio_set_value_cansleep(amp, 0);
	ret = select_pin("adau1701_3v3en1");
	if (ret)
		return ret;
	msleep(300);
	ret = select_pin("adau1701_rst0");
	if (ret)
		return ret;
	msleep(50);
	ret = select_pin("adau1701_rst1");
	if (ret)
		return ret;
	msleep(50);
	ret = select_pin("adau1701_rst0");
	if (ret)
		return ret;
	msleep(200);
	for (i = 0; i < 515; ++i) {
		unsigned int len = i == 0 || i == 514 ? 4 : i <= 256 ? 22 : i <= 512 ? 18 : 26;
		unsigned int addr = i == 0 || i >= 513 ? 0x81c :
			i <= 256 ? 0x400 + 4 * (i - 1) : 4 * (i - 257);
		if (pos + len > profile->size || get_unaligned_be16(p + pos) != addr)
			return -EINVAL;
		ret = send_packet(p + pos, len);
		if (ret)
			return ret;
		pos += len;
	}
	if (pos != profile->size)
		return -EINVAL;
	ret = set_route(route);
	if (!ret)
		ret = load_gain(10, muted ? 0 : gain, true);
	if (!ret)
		gpio_set_value_cansleep(amp, have_gain && !muted);
	return ret;
}

static ssize_t dsp_write(struct file *file, const char __user *buf, size_t size, loff_t *offset)
{
	u8 packet[10];
	u32 value;
	int ret;
	if (size != sizeof(packet))
		return -EOPNOTSUPP;
	if (copy_from_user(packet, buf, size))
		return -EFAULT;
	if (packet[0] != 0x56 || packet[1])
		return -EOPNOTSUPP;
	value = get_unaligned_be32(packet + 2);
	if (value > UNITY)
		return -ERANGE;
	mutex_lock(&dsp_lock);
	ret = ready ? load_gain(10, muted ? 0 : value, true) : -ENODEV;
	if (!ret) {
		gain = value;
		have_gain = true;
		gpio_set_value_cansleep(amp, !muted);
	}
	mutex_unlock(&dsp_lock);
	return ret ? ret : (ssize_t)size;
}

static long dsp_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	unsigned int n = _IOC_NR(cmd);
	int ret = 0;
	if (cmd != _IOWR('V', n, int))
		return -ENOTTY;
	mutex_lock(&dsp_lock);
	if (!ready) {
		ret = -ENODEV;
		goto out;
	}
	switch (n) {
	case 0x58: /* Bank four is already loaded. */
		break;
	case 0x65: case 0x6b: case 0x6c: case 0x6d: case 0x6e:
		ret = set_route(n);
		if (!ret)
			route = n;
		break;
	case 0x66:
		ret = input_gain(4, true);
		break;
	case 0x67: case 0x68:
		gpio_set_value_cansleep(amp, 0);
		muted = n == 0x67;
		ret = load_gain(10, muted ? 0 : gain, true);
		if (!ret)
			gpio_set_value_cansleep(amp, have_gain && !muted);
		break;
	default:
		ret = -ENOTTY;
	}
out:
	mutex_unlock(&dsp_lock);
	return ret;
}

static const struct file_operations dsp_ops = {
	.owner = THIS_MODULE, .write = dsp_write, .unlocked_ioctl = dsp_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = dsp_ioctl,
#endif
	.llseek = no_llseek,
};
static struct miscdevice node = {
	.minor = MISC_DYNAMIC_MINOR, .name = "adau1701", .fops = &dsp_ops,
};

static int dsp_probe(struct i2c_client *client, const struct i2c_device_id *id)
{
	struct device_node *np;
	struct platform_device *pdev;
	int ret;

	if (client->addr != 0x34 || client->adapter->nr != 3)
		return -ENODEV;
	np = of_find_compatible_node(NULL, NULL, "mediatek,adau1701");
	pdev = np ? of_find_device_by_node(np) : NULL;
	of_node_put(np);
	if (!pdev)
		return -EPROBE_DEFER;
	pins = pinctrl_get(&pdev->dev);
	put_device(&pdev->dev);
	if (IS_ERR(pins))
		return PTR_ERR(pins);
	np = of_find_compatible_node(NULL, NULL, "mediatek,ac8257-mygpio");
	amp = np ? of_get_named_gpio(np, "amp_mute", 0) : -ENODEV;
	of_node_put(np);
	ret = amp < 0 ? amp : devm_gpio_request_one(&client->dev, amp, GPIOF_OUT_INIT_LOW, "adau-amp");
	if (ret)
		goto put_pins;
	ret = request_firmware_direct(&profile, PROFILE, &client->dev);
	if (ret)
		goto put_pins;
	dsp = client;
	route = 0x6b;
	have_gain = muted = false;
	gain = 0;
	ret = enable_dsp();
	if (!ret) {
		ready = true;
		ret = misc_register(&node);
	}
	if (!ret)
		return 0;
	ready = false;
	release_firmware(profile);
put_pins:
	pinctrl_put(pins);
	return ret;
}

static int dsp_remove(struct i2c_client *client)
{
	misc_deregister(&node);
	mutex_lock(&dsp_lock);
	ready = false;
	gpio_set_value_cansleep(amp, 0);
	release_firmware(profile);
	pinctrl_put(pins);
	mutex_unlock(&dsp_lock);
	return 0;
}

static int dsp_suspend(struct device *dev)
{
	mutex_lock(&dsp_lock);
	ready = false;
	gpio_set_value_cansleep(amp, 0);
	mutex_unlock(&dsp_lock);
	return 0;
}

static int dsp_resume(struct device *dev)
{
	int ret;
	mutex_lock(&dsp_lock);
	ret = enable_dsp();
	ready = !ret;
	mutex_unlock(&dsp_lock);
	return ret;
}
static SIMPLE_DEV_PM_OPS(dsp_pm, dsp_suspend, dsp_resume);
static const struct of_device_id dsp_of[] = { { .compatible = "adi,adau1701" }, {} };
static struct i2c_driver dsp_driver = {
	.driver = { .name = "xyauto-adau1701", .of_match_table = dsp_of, .pm = &dsp_pm },
	.probe = dsp_probe, .remove = dsp_remove,
};
module_i2c_driver(dsp_driver);
MODULE_LICENSE("GPL");
MODULE_FIRMWARE(PROFILE);
