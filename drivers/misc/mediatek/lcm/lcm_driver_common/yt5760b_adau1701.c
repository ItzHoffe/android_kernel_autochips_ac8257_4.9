/* SPDX-License-Identifier: GPL-2.0 */
/* Stock XYAuto userspace ABI for the board's externally programmed DSP. */
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/gpio.h>
#include <linux/i2c.h>
#include <linux/jiffies.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of_gpio.h>
#include <linux/of_platform.h>
#include <linux/pinctrl/consumer.h>
#include <linux/sched.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <linux/yt5760b_i2s.h>
#include <asm/unaligned.h>

#include "yt5760b_adau1701.h"

#define PROFILE "yt5760b-adau1701.bin"
#define UNITY 0x00800000
/* Stock waits 5400 ticks at 300 Hz before loading the profile. */
#define COLD_SETTLE_MS 18000
#define ANDROID_MUTE_PAIR_MS 100
static DEFINE_MUTEX(dsp_lock);
static struct i2c_client *dsp;
static struct pinctrl *pins;
static int amp;
static u32 gain;
static bool have_gain, muted, android_muted, ready, reload_failed;
static pid_t mute_pair_pid;
static u64 mute_pair_start;
static unsigned long mute_pair_deadline;
static bool init_pending, power_prepared, suspended, digital_override;
/* Shared by cold programming and resume, serialized by dsp_lock. */
static const unsigned int retry_ms[] = { 250, 1000, 3000, COLD_SETTLE_MS };
static unsigned int retries, profile_packet, i2s_waits;
static bool resuming, transfer_nack;
static void dsp_cold_work(struct work_struct *work);
static DECLARE_DELAYED_WORK(cold_work, dsp_cold_work);
static unsigned int route;
static const struct firmware *profile;

static const char *probe_step;
static unsigned int last_reg;
static char probe_report[96] = "probe not entered";
module_param_string(probe_result, probe_report, sizeof(probe_report), 0444);

static int send_packet(const u8 *data, size_t size)
{
	int ret;
	last_reg = get_unaligned_be16(data);
	ret = i2c_master_send(dsp, data, size);
	transfer_nack = ret == -EREMOTEIO;
	return ret == size ? 0 : (ret < 0 ? ret : -EIO);
}

static int select_pin(const char *name)
{
	struct pinctrl_state *s = pinctrl_lookup_state(pins, name);
	probe_step = name;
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

/*
 * XYAuto sends DSP mute immediately after Android mute in the same
 * system_server thread, but sends only Android unmute after ACC wake.
 * Consume that one duplicate without changing a pre-existing DSP mute.
 */
static void set_dsp_mute(bool mute)
{
	if (!mute || !android_muted || mute_pair_pid != current->pid ||
	    mute_pair_start != current->start_time ||
	    !time_before(jiffies, mute_pair_deadline))
		muted = mute;
	mute_pair_pid = 0;
}

static bool output_muted(void)
{
	return muted || android_muted;
}

static void update_amp(void)
{
	gpio_set_value_cansleep(amp, ready && !suspended && !reload_failed &&
				     have_gain && !output_muted());
}

/* Call with dsp_lock held. Keep the amp off if the DSP write fails. */
static int apply_mute(void)
{
	int ret;

	gpio_set_value_cansleep(amp, 0);
	ret = load_gain(10, output_muted() ? 0 : gain, true);
	if (!ret)
		update_amp();
	return ret;
}

int yt5760b_adau1701_set_android_mute(bool mute)
{
	bool starting_mute;
	int ret = 0;

	mutex_lock(&dsp_lock);
	starting_mute = mute && !android_muted;
	android_muted = mute;
	mute_pair_pid = 0;
	/* Cold initialization and resume apply the latest mute state. */
	if (ready && !suspended && !reload_failed)
		ret = apply_mute();
	if (starting_mute && !ret) {
		mute_pair_pid = current->pid;
		mute_pair_start = current->start_time;
		mute_pair_deadline = jiffies + msecs_to_jiffies(ANDROID_MUTE_PAIR_MS);
	}
	mutex_unlock(&dsp_lock);
	return ret;
}

static int program_profile(void)
{
	const u8 *p = profile->data;
	size_t pos = 0;
	unsigned int i;
	int ret;

	probe_step = "DSP program transfer";
	for (i = 0; i < 515; ++i) {
		unsigned int len = i == 0 || i == 514 ? 4 : i <= 256 ? 22 : i <= 512 ? 18 : 26;
		unsigned int addr = i == 0 || i >= 513 ? 0x81c :
			i <= 256 ? 0x400 + 4 * (i - 1) : 4 * (i - 257);
		if (pos + len > profile->size || get_unaligned_be16(p + pos) != addr)
			return -EINVAL;
		profile_packet = i;
		ret = send_packet(p + pos, len);
		if (ret)
			return ret;
		pos += len;
	}
	if (pos != profile->size)
		return -EINVAL;
	profile_packet = 515;
	probe_step = "initial input route";
	ret = set_route(route);
	if (!ret) {
		probe_step = "initial gain";
		ret = load_gain(10, output_muted() ? 0 : gain, true);
	}
	return ret;
}

/* XYAuto selects audi2s1-mode1 from its mixer. Without that caller,
 * GPIO25-28 can stay on JTAG even with the correct APLL divider.
 * Select MCK/BCK/LRCK/DO before reset and again after cold settling.
 */
static int prepare_dsp_clock(void)
{
	int ret;

	probe_step = "I2S1 pinctrl";
	ret = yt5760b_dsp_select_i2s1();
	if (!ret)
		dev_info(&dsp->dev, "R21 DSP selected audi2s1-mode1 %s\n",
			 resuming ? "resume" : "cold");
	return ret;
}

static int power_up_dsp(void)
{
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
	return 0;
}

static void init_failure(int ret)
{
	init_pending = ready = false;
	reload_failed = true;
	update_amp();
	scnprintf(probe_report, sizeof(probe_report),
		  "%s %s errno=%d reg=%#x packet=%u retries=%u",
		  resuming ? "resume" : "cold", probe_step, ret, last_reg,
		  profile_packet, retries);
	dev_err(&dsp->dev, "R18 DSP failed: %s\n", probe_report);
}

/* Never continue halfway through a failed profile or enable the amp on
 * partial configuration. Let Android finish waking between attempts.
 * Only retry a remote NACK. Pin, format and short-write errors are final.
 */
static int restore_profile(void)
{
	int ret;

	transfer_nack = false;
	ret = program_profile();

	if (!ret && digital_override) {
		probe_step = "initial digital input override";
		ret = input_gain(4, true);
	}
	if (ret == -EREMOTEIO && transfer_nack && retries < ARRAY_SIZE(retry_ms)) {
		unsigned int delay = retry_ms[retries++];

		init_pending = true;
		ready = false;
		update_amp();
		scnprintf(probe_report, sizeof(probe_report),
			  "%s NACK %s reg=%#x packet=%u retry=%u in %ums",
			  resuming ? "resume" : "cold", probe_step, last_reg,
			  profile_packet, retries, delay);
		dev_warn(&dsp->dev, "R18 DSP %s\n", probe_report);
		schedule_delayed_work(&cold_work, msecs_to_jiffies(delay));
		return 0;
	}
	if (ret) {
		init_failure(ret);
		return ret;
	}

	init_pending = reload_failed = digital_override = false;
	ready = true;
	update_amp();
	strscpy(probe_report, "attached", sizeof(probe_report));
	dev_info(&dsp->dev, "R18 DSP %s complete retries=%u gain_set=%d muted=%d\n",
		 resuming ? "resume" : "cold", retries, have_gain, output_muted());
	return 0;
}

static void dsp_cold_work(struct work_struct *work)
{
	int ret;

	mutex_lock(&dsp_lock);
	if (!init_pending || suspended)
		goto out;
	ret = prepare_dsp_clock();
	if (ret == -EAGAIN && !resuming && i2s_waits < 50) {
		i2s_waits++;
		strscpy(probe_report, "waiting for DL1 I2S1", sizeof(probe_report));
		schedule_delayed_work(&cold_work, msecs_to_jiffies(100));
		goto out;
	}
	if (ret) {
		init_failure(ret);
		goto out;
	}
	/* Repeated address NACKs at packet zero survived a warm reset on
	 * R19. On this board only, cycle the DSP enable once before the
	 * last two attempts. Keep the amp muted until full profile replay.
	 */
	if (retries == 3 && transfer_nack && !profile_packet && last_reg == 0x081c) {
		gpio_set_value_cansleep(amp, 0);
		dev_warn(&dsp->dev, "R20 DSP recovering first-packet NACK\n");
		ret = select_pin("adau1701_rst1");
		if (!ret) {
			msleep(50);
			ret = select_pin("adau1701_3v3en0");
		}
		if (ret) {
			init_failure(ret);
			goto out;
		}
		msleep(300);
		power_prepared = false;
	}
	if (!power_prepared || retries == 2) {
		ret = power_up_dsp();
		if (ret) {
			init_failure(ret);
			goto out;
		}
		power_prepared = true;
		if (!retries) {
			strscpy(probe_report, "waiting for DSP settle", sizeof(probe_report));
			schedule_delayed_work(&cold_work, msecs_to_jiffies(COLD_SETTLE_MS));
			goto out;
		}
	}
	restore_profile();
out:
	mutex_unlock(&dsp_lock);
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
	if (suspended || (!init_pending && (!ready || reload_failed)))
		ret = -ENODEV;
	else if (init_pending)
		ret = 0;
	else
		ret = load_gain(10, output_muted() ? 0 : value, true);
	if (!ret) {
		gain = value;
		have_gain = true;
		update_amp();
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
	if (suspended || (!init_pending && (!ready || (reload_failed && n != 0x58)))) {
		ret = -ENODEV;
		goto out;
	}
	/* The initial profile will apply the latest settings received during boot. */
	if (init_pending) {
		switch (n) {
		case 0x58:
			digital_override = false;
			break;
		case 0x65: case 0x6b: case 0x6c: case 0x6d: case 0x6e:
			route = n;
			digital_override = false;
			break;
		case 0x66:
			digital_override = true;
			break;
		case 0x67: case 0x68:
			set_dsp_mute(n == 0x67);
			break;
		default:
			ret = -ENOTTY;
		}
		goto out;
	}
	switch (n) {
	case 0x58:
		/* Stock reloads bank four even when this profile is already active. */
		gpio_set_value_cansleep(amp, 0);
		ret = load_gain(10, 0, true);
		if (!ret)
			ret = program_profile();
		reload_failed = !!ret;
		update_amp();
		if (ret)
			dev_err(&dsp->dev, "profile 4 failed at %s reg=%#x err=%d\n",
				probe_step, last_reg, ret);
		else
			dev_info_ratelimited(&dsp->dev, "profile 4 reloaded route=%#x gain=%#x muted=%d\n",
					     route, gain, output_muted());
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
		set_dsp_mute(n == 0x67);
		ret = apply_mute();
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

static int attach_dsp(struct i2c_client *client, const struct i2c_device_id *id)
{
	struct device_node *np;
	struct platform_device *pdev;
	int ret;

	probe_step = "client address";
	if (client->addr != 0x34 || client->adapter->nr != 3)
		return -ENODEV;
	probe_step = "pinctrl provider";
	np = of_find_compatible_node(NULL, NULL, "mediatek,adau1701");
	pdev = np ? of_find_device_by_node(np) : NULL;
	of_node_put(np);
	if (!pdev)
		return -EPROBE_DEFER;
	probe_step = "pinctrl get";
	pins = pinctrl_get(&pdev->dev);
	put_device(&pdev->dev);
	if (IS_ERR(pins))
		return PTR_ERR(pins);
	np = of_find_compatible_node(NULL, NULL, "mediatek,ac8257-mygpio");
	probe_step = "amp GPIO lookup";
	amp = np ? of_get_named_gpio(np, "amp_mute", 0) : -ENODEV;
	of_node_put(np);
	probe_step = "amp GPIO request";
	if (amp < 0) {
		probe_step = "amp GPIO lookup";
		ret = amp;
		goto put_pins;
	}
	ret = devm_gpio_request_one(&client->dev, amp, GPIOF_OUT_INIT_LOW, "adau-amp");
	if (ret)
		goto put_pins;
	probe_step = "profile request";
	ret = request_firmware_direct(&profile, PROFILE, &client->dev);
	if (ret)
		goto put_pins;
	mutex_lock(&dsp_lock);
	dsp = client;
	retries = profile_packet = i2s_waits = 0;
	resuming = false;
	route = 0x6b;
	have_gain = muted = reload_failed = false;
	ready = power_prepared = suspended = digital_override = false;
	init_pending = true;
	gain = 0;
	probe_step = "device registration";
	ret = misc_register(&node);
	if (!ret) {
		strscpy(probe_report, "cold initialization queued", sizeof(probe_report));
		schedule_delayed_work(&cold_work, 0);
		mutex_unlock(&dsp_lock);
		return 0;
	}
	init_pending = false;
	dsp = NULL;
	mutex_unlock(&dsp_lock);
	release_firmware(profile);
put_pins:
	pinctrl_put(pins);
	return ret;
}

static int dsp_probe(struct i2c_client *client, const struct i2c_device_id *id)
{
	int ret = attach_dsp(client, id);

	if (ret) {
		scnprintf(probe_report, sizeof(probe_report), "%s errno=%d reg=%#x",
			  probe_step, ret, last_reg);
		dev_err(&client->dev, "probe failed: %s\n", probe_report);
	}
	return ret;
}

static int dsp_remove(struct i2c_client *client)
{
	misc_deregister(&node);
	mutex_lock(&dsp_lock);
	init_pending = ready = false;
	suspended = true;
	update_amp();
	mutex_unlock(&dsp_lock);
	cancel_delayed_work_sync(&cold_work);
	mutex_lock(&dsp_lock);
	dsp = NULL;
	release_firmware(profile);
	pinctrl_put(pins);
	mutex_unlock(&dsp_lock);
	return 0;
}

static int dsp_suspend(struct device *dev)
{
	mutex_lock(&dsp_lock);
	suspended = true;
	ready = power_prepared = false;
	mute_pair_pid = 0;
	update_amp();
	mutex_unlock(&dsp_lock);
	cancel_delayed_work_sync(&cold_work);
	return 0;
}

static int dsp_resume(struct device *dev)
{
	int ret = 0;

	mutex_lock(&dsp_lock);
	suspended = false;
	/* Only an interrupted cold settle needs the original 18 s delay.
	 * A cancelled resume retry starts a fresh, bounded resume instead. */
	if (init_pending && !resuming && !retries) {
		schedule_delayed_work(&cold_work, 0);
	} else {
		resuming = true;
		retries = profile_packet = 0;
		ret = prepare_dsp_clock();
		if (!ret)
			ret = power_up_dsp();
		if (ret) {
			init_failure(ret);
		} else {
			power_prepared = true;
			ret = restore_profile();
		}
	}
	mutex_unlock(&dsp_lock);
	return ret;
}
static SIMPLE_DEV_PM_OPS(dsp_pm, dsp_suspend, dsp_resume);
static const struct of_device_id dsp_of[] = { { .compatible = "adi,adau1701" }, {} };
static struct i2c_driver dsp_driver = {
	.driver = { .name = "xyauto-adau1701", .of_match_table = dsp_of, .probe_type = PROBE_PREFER_ASYNCHRONOUS, .pm = &dsp_pm },
	.probe = dsp_probe, .remove = dsp_remove,
};
module_i2c_driver(dsp_driver);
MODULE_LICENSE("GPL");
MODULE_FIRMWARE(PROFILE);
