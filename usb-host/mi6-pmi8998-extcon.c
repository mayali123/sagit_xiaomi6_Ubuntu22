// SPDX-License-Identifier: GPL-2.0-only
/* Mi6 PMI8998 CC detection -> existing DWC3/QCOM extcon consumers.
 * Register definitions and boost sequencing checked against Xiaomi sagit-p-oss
 * drivers/power/supply/qcom/{smb-reg.h,smb-lib.c}. No PD/QC voltage requests.
 */
#include <linux/delay.h>
#include <linux/extcon-provider.h>
#include <linux/iio/consumer.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/workqueue.h>

#define CC_STATUS2 0x130c
#define CC_STATUS4 0x130e
#define CC_ATTACHED BIT(0)
#define CC_DEBOUNCED BIT(4)
#define CC_SOURCE BIT(7)
#define CC_RD (BIT(3) | BIT(2))
#define INPUT_CMD 0x1340
#define INPUT_SUSPEND BIT(0)
#define BOOST_STATUS 0x1109
#define BOOST_READY BIT(3)
#define BOOST_CMD 0x1140
#define BOOST_ENABLE BIT(0)
#define BOOST_CURRENT 0x1152
#define BOOST_CONFIG 0x1153
#define BOOST_HW_ENABLE BIT(1)
#define BOOST_ENGINEERING 0x11c0

static bool vbus;
module_param(vbus, bool, 0644);
MODULE_PARM_DESC(vbus, "Enable 5V/500mA boost only for hardware-detected source attachment");

struct mi6_usb {
	struct device *dev;
	struct regmap *map;
	struct extcon_dev *extcon;
	struct iio_channel *voltage;
	struct delayed_work work;
	bool powered, saved, fault, host;
	unsigned int saved_input, saved_config, saved_current, saved_engineering;
	unsigned int cc4, cc2;
};

static const unsigned int cables[] = { EXTCON_USB, EXTCON_USB_HOST, EXTCON_NONE };

static void mi6_publish(struct mi6_usb *usb, unsigned int cable, bool state)
{
	/* extcon_set_state_sync() notifies even if its value did not change. */
	if (extcon_get_state(usb->extcon, cable) != state)
		extcon_set_state_sync(usb->extcon, cable, state);
}

static int mi6_power_off(struct mi6_usb *usb)
{
	int rc;
	if (!usb->saved)
		return 0;
	rc = regmap_update_bits(usb->map, BOOST_CMD, BOOST_ENABLE, 0);
	if (rc)
		return rc; /* Never restore the input path while boost may still be on. */
	usb->powered = false;
	rc = regmap_update_bits(usb->map, BOOST_ENGINEERING, BIT(0), usb->saved_engineering);
	if (rc)
		return rc;
	rc = regmap_update_bits(usb->map, BOOST_CURRENT, GENMASK(2, 0), usb->saved_current);
	if (rc)
		return rc;
	rc = regmap_update_bits(usb->map, BOOST_CONFIG, BOOST_HW_ENABLE, usb->saved_config);
	if (rc)
		return rc;
	rc = regmap_update_bits(usb->map, INPUT_CMD, INPUT_SUSPEND, usb->saved_input);
	if (!rc)
		usb->saved = false;
	return rc;
}

static int mi6_power_on(struct mi6_usb *usb)
{
	unsigned int stat, cc, command;
	int rc, uv, tries;
	if (usb->powered)
		return 0;
	/* Recheck hardware CC immediately before touching the boost path. */
	rc = regmap_read(usb->map, CC_STATUS4, &cc);
	if (rc || (cc & (CC_SOURCE | CC_ATTACHED | CC_DEBOUNCED)) !=
		  (CC_SOURCE | CC_ATTACHED | CC_DEBOUNCED))
		return rc ?: -ENOTCONN;
	rc = iio_read_channel_processed(usb->voltage, &uv);
	if (rc)
		return rc;
	/* This kernel's RRADC scale is uV. Do not drive into an external supply. */
	if (uv > 1000000)
		return 0;
	rc = regmap_read(usb->map, BOOST_CMD, &command);
	if (rc || (command & BOOST_ENABLE))
		return rc ?: -EBUSY;
	if (regmap_read(usb->map, INPUT_CMD, &usb->saved_input) ||
	    regmap_read(usb->map, BOOST_CONFIG, &usb->saved_config) ||
	    regmap_read(usb->map, BOOST_CURRENT, &usb->saved_current) ||
	    regmap_read(usb->map, BOOST_ENGINEERING, &usb->saved_engineering))
		return -EIO;
	usb->saved = true;
	rc = regmap_update_bits(usb->map, INPUT_CMD, INPUT_SUSPEND, INPUT_SUSPEND);
	if (rc)
		goto fail;
	rc = regmap_update_bits(usb->map, BOOST_CONFIG, BOOST_HW_ENABLE, 0);
	if (rc)
		goto fail;
	rc = regmap_update_bits(usb->map, BOOST_ENGINEERING, BIT(0), BIT(0));
	if (rc)
		goto fail;
	/* 250mA + code*250mA; code1 caps output at500mA. */
	rc = regmap_update_bits(usb->map, BOOST_CURRENT, GENMASK(2, 0), 1);
	if (rc)
		goto fail;
	rc = regmap_update_bits(usb->map, BOOST_CMD, BOOST_ENABLE, BOOST_ENABLE);
	if (rc)
		goto fail;
	for (tries = 0; tries < 20; tries++) {
		usleep_range(5000, 6000);
		rc = regmap_read(usb->map, BOOST_STATUS, &stat);
		if (rc)
			goto fail;
		if (stat & BOOST_READY) {
			usb->powered = true;
			dev_info(usb->dev, "OTG 5V boost ready, current cap500mA\n");
			return 0;
		}
	}
	rc = -ETIMEDOUT;
fail:
	mi6_power_off(usb);
	return rc;
}

static void mi6_poll(struct work_struct *work)
{
	struct mi6_usb *usb = container_of(work, struct mi6_usb, work.work);
	bool attached, host;
	unsigned int stat;
	int rc;
	rc = regmap_read(usb->map, CC_STATUS4, &usb->cc4);
	if (rc)
		goto fail;
	rc = regmap_read(usb->map, CC_STATUS2, &usb->cc2);
	if (rc)
		goto fail;
	attached = (usb->cc4 & (CC_ATTACHED | CC_DEBOUNCED)) == (CC_ATTACHED | CC_DEBOUNCED);
	host = attached && (usb->cc4 & CC_SOURCE) && (usb->cc2 & CC_RD);
	if (!host) {
		rc = mi6_power_off(usb);
		if (rc)
			goto fail;
		usb->fault = false;
	} else if (READ_ONCE(vbus) && !usb->fault) {
		rc = mi6_power_on(usb);
		if (rc)
			goto fail;
	} else if (!READ_ONCE(vbus)) {
		rc = mi6_power_off(usb);
		if (rc)
			goto fail;
	}
	if (usb->powered) {
		rc = regmap_read(usb->map, BOOST_STATUS, &stat);
		if (rc || !(stat & BOOST_READY)) {
			if (!rc)
				rc = -EIO;
			goto fail;
		}
	}
	/* Both core and glue listen to this provider, keeping QSCRATCH in sync. */
	mi6_publish(usb, EXTCON_USB, attached && !host);
	mi6_publish(usb, EXTCON_USB_HOST, host);
	if (host != usb->host)
		dev_info(usb->dev, "CC role=%s status4=%02x status2=%02x\n",
			 host ? "host" : "device", usb->cc4, usb->cc2);
	usb->host = host;
	goto again;
fail:
	if (!usb->fault)
		dev_warn(usb->dev, "CC/boost failure; disabling OTG until detach (rc=%d)\n", rc);
	usb->fault = true;
	mi6_power_off(usb);
	mi6_publish(usb, EXTCON_USB_HOST, false);
	usb->host = false;
again:
	queue_delayed_work(system_freezable_wq, &usb->work, msecs_to_jiffies(250));
}

static ssize_t status_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct mi6_usb *usb = dev_get_drvdata(dev);
	return sysfs_emit(buf, "cc4=0x%02x cc2=0x%02x host=%u boost=%u fault=%u vbus_allowed=%u\n",
		usb->cc4, usb->cc2, usb->host, usb->powered, usb->fault, READ_ONCE(vbus));
}
static DEVICE_ATTR_RO(status);

static int mi6_probe(struct platform_device *pdev)
{
	struct mi6_usb *usb;
	int rc;
	if (!of_machine_is_compatible("xiaomi,sagit"))
		return -ENODEV;
	usb = devm_kzalloc(&pdev->dev, sizeof(*usb), GFP_KERNEL);
	if (!usb)
		return -ENOMEM;
	usb->dev = &pdev->dev;
	usb->map = dev_get_regmap(pdev->dev.parent, NULL);
	if (!usb->map)
		return -EPROBE_DEFER;
	usb->voltage = devm_iio_channel_get(usb->dev, "usbin_v");
	if (IS_ERR(usb->voltage))
		return PTR_ERR(usb->voltage);
	usb->extcon = devm_extcon_dev_allocate(usb->dev, cables);
	if (IS_ERR(usb->extcon))
		return PTR_ERR(usb->extcon);
	rc = devm_extcon_dev_register(usb->dev, usb->extcon);
	if (rc)
		return rc;
	platform_set_drvdata(pdev, usb);
	rc = device_create_file(usb->dev, &dev_attr_status);
	if (rc)
		return rc;
	INIT_DELAYED_WORK(&usb->work, mi6_poll);
	queue_delayed_work(system_freezable_wq, &usb->work, 0);
	return 0;
}

static void mi6_stop(struct platform_device *pdev)
{
	struct mi6_usb *usb = platform_get_drvdata(pdev);
	cancel_delayed_work_sync(&usb->work);
	mi6_power_off(usb);
	mi6_publish(usb, EXTCON_USB_HOST, false);
}

static int mi6_remove(struct platform_device *pdev)
{
	mi6_stop(pdev);
	device_remove_file(&pdev->dev, &dev_attr_status);
	return 0;
}

static const struct of_device_id mi6_ids[] = {
	{ .compatible = "xiaomi,sagit-pmi8998-usb-extcon" }, { }
};
MODULE_DEVICE_TABLE(of, mi6_ids);
static struct platform_driver mi6_driver = {
	.probe = mi6_probe, .remove = mi6_remove, .shutdown = mi6_stop,
	.driver = { .name = "mi6-pmi8998-extcon", .of_match_table = mi6_ids },
};
module_platform_driver(mi6_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Xiaomi Mi6 CC-based USB dual role and bounded5V OTG supply");
