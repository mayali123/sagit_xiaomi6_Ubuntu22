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

#include "mi6-vbus.h"

static bool vbus;
module_param(vbus, bool, 0644);
MODULE_PARM_DESC(vbus, "Enable 5V/500mA boost only for hardware-detected source attachment");

struct mi6_usb {
	struct device *dev;
	struct regmap *map;
	struct extcon_dev *extcon;
	struct mi6_vbus supply;
	struct delayed_work work;
	bool fault, host;
	unsigned int cc4, cc2;
};

static const unsigned int cables[] = { EXTCON_USB, EXTCON_USB_HOST, EXTCON_NONE };

static void mi6_publish(struct mi6_usb *usb, unsigned int cable, bool state)
{
	/* extcon_set_state_sync() notifies even if its value did not change. */
	if (extcon_get_state(usb->extcon, cable) != state)
		extcon_set_state_sync(usb->extcon, cable, state);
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
		rc = mi6_power_off(&usb->supply);
		if (rc)
			goto fail;
		usb->fault = false;
	} else if (READ_ONCE(vbus) && !usb->fault) {
		rc = mi6_power_on(&usb->supply, true);
		if (rc)
			goto fail;
	} else if (!READ_ONCE(vbus)) {
		rc = mi6_power_off(&usb->supply);
		if (rc)
			goto fail;
	}
	if (usb->supply.powered) {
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
	mi6_power_off(&usb->supply);
	mi6_publish(usb, EXTCON_USB_HOST, false);
	usb->host = false;
again:
	queue_delayed_work(system_freezable_wq, &usb->work, msecs_to_jiffies(250));
}

static ssize_t status_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct mi6_usb *usb = dev_get_drvdata(dev);
	return sysfs_emit(buf, "cc4=0x%02x cc2=0x%02x host=%u boost=%u fault=%u vbus_allowed=%u\n",
		usb->cc4, usb->cc2, usb->host, usb->supply.powered, usb->fault, READ_ONCE(vbus));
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
	usb->supply.dev = usb->dev;
	usb->supply.map = usb->map;
	usb->supply.voltage = devm_iio_channel_get(usb->dev, "usbin_v");
	if (IS_ERR(usb->supply.voltage))
		return PTR_ERR(usb->supply.voltage);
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
	mi6_power_off(&usb->supply);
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
