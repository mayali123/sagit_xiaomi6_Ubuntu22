/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef MI6_VBUS_H
#define MI6_VBUS_H

#include <linux/delay.h>
#include <linux/iio/consumer.h>
#include <linux/regmap.h>

/* PMI8998 boost and input interlock, derived from the Xiaomi sagit driver. */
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

struct mi6_vbus {
	struct device *dev;
	struct regmap *map;
	struct iio_channel *voltage;
	bool powered, saved;
	unsigned int saved_input, saved_config, saved_current, saved_engineering;
};

static int mi6_power_off(struct mi6_vbus *usb)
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

static int mi6_power_on(struct mi6_vbus *usb, bool allow_live_vbus)
{
	unsigned int stat, cc, command;
	int rc, uv, tries;
	if (usb->powered)
		return 0;
	if (usb->saved && !allow_live_vbus)
		return -EBUSY;
	/* Recheck hardware CC immediately before touching the boost path. */
	rc = regmap_read(usb->map, CC_STATUS4, &cc);
	if (rc || (cc & (CC_SOURCE | CC_ATTACHED | CC_DEBOUNCED)) !=
		  (CC_SOURCE | CC_ATTACHED | CC_DEBOUNCED))
		return rc ?: -ENOTCONN;
	if (!allow_live_vbus) {
		rc = regmap_read(usb->map, CC_STATUS2, &cc);
		if (rc || !(cc & CC_RD))
			return rc ?: -ENOTCONN;
	}
	rc = iio_read_channel_processed(usb->voltage, &uv);
	if (rc)
		return rc;
	/* This kernel's RRADC scale is uV. Do not drive into an external supply. */
	if (uv > (allow_live_vbus ? 1000000 : 800000))
		return allow_live_vbus ? 0 : -EBUSY;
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

#endif
