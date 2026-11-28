// SPDX-License-Identifier: GPL-2.0-only
/* AK7371 VCM for the sagit IMX386. Register protocol follows the board's
 * actuator configuration: address 0x0c, 10-bit position at 0x00 << 6;
 * initial 0x3c00 position and active mode 0x02=0x00. */
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <media/v4l2-async.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>

struct ak7371 {
    struct v4l2_subdev sd;
    struct v4l2_ctrl_handler controls;
    struct v4l2_ctrl *focus;
    struct regulator_bulk_data supplies[2];
    unsigned int position;
};
static struct ak7371 *to_ak(struct device *dev)
{
    return container_of(dev_get_drvdata(dev), struct ak7371, sd);
}
static int ak_write(struct ak7371 *ak, u8 reg, u16 val, unsigned int bytes)
{
    struct i2c_client *client = v4l2_get_subdevdata(&ak->sd);
    u8 buf[3] = {reg, bytes == 2 ? val >> 8 : val, val};
    int ret = i2c_master_send(client, buf, bytes + 1);
    return ret < 0 ? ret : (ret == bytes + 1 ? 0 : -EIO);
}
static int ak_move(struct ak7371 *ak, unsigned int target)
{
    int ret;
    while (ak->position != target) {
        unsigned int next = ak->position < target ?
            min(ak->position + 16, target) : max_t(int, (int)ak->position - 16, target);
        ret = ak_write(ak, 0x00, next << 6, 2);
        if (ret)
            return ret;
        ak->position = next;
        usleep_range(1000, 1200);
    }
    return 0;
}
static int ak_set_ctrl(struct v4l2_ctrl *ctrl)
{
    struct ak7371 *ak = container_of(ctrl->handler, struct ak7371, controls);
    struct device *dev = ak->sd.dev;
    int ret;
    if (ctrl->id != V4L2_CID_FOCUS_ABSOLUTE)
        return -EINVAL;
    if (!pm_runtime_get_if_in_use(dev))
        return 0;
    ret = ak_move(ak, ctrl->val);
    pm_runtime_mark_last_busy(dev);
    pm_runtime_put_autosuspend(dev);
    return ret;
}
static const struct v4l2_ctrl_ops ak_ctrl_ops = {.s_ctrl = ak_set_ctrl};
static int ak_resume(struct device *dev)
{
    struct ak7371 *ak = to_ak(dev);
    struct device *controller = to_i2c_client(dev)->adapter->dev.parent;
    int ret = pm_runtime_resume_and_get(controller);
    if (ret < 0)
        return ret;
    ret = regulator_bulk_enable(ARRAY_SIZE(ak->supplies), ak->supplies);
    if (ret)
        goto put_controller;
    usleep_range(10000, 12000);
    ret = ak_write(ak, 0x00, 0x3c00, 2);
    /* CCI resets its queue on -ETIMEDOUT. A first transaction can coincide
     * with CAMSS domain initialization; retry this idempotent position
     * initialization once, after the controller has recovered the queue.
     */
    if (ret == -ETIMEDOUT) {
        usleep_range(1000, 2000);
        ret = ak_write(ak, 0x00, 0x3c00, 2);
    }
    if (!ret)
        ret = ak_write(ak, 0x02, 0x00, 1);
    if (ret)
        goto disable;
    ak->position = 240;
    usleep_range(10000, 12000);
    ret = ak_move(ak, ak->focus->val);
    if (!ret)
        return 0;
disable:
    ak_write(ak, 0x02, 0x40, 1);
    regulator_bulk_disable(ARRAY_SIZE(ak->supplies), ak->supplies);
put_controller:
    pm_runtime_mark_last_busy(controller);
    pm_runtime_put_autosuspend(controller);
    return ret;
}
static int ak_suspend(struct device *dev)
{
    struct ak7371 *ak = to_ak(dev);
    struct device *controller = to_i2c_client(dev)->adapter->dev.parent;
    int ret = ak_move(ak, 0);
    int standby = ak_write(ak, 0x02, 0x40, 1);
    usleep_range(10000, 12000);
    regulator_bulk_disable(ARRAY_SIZE(ak->supplies), ak->supplies);
    pm_runtime_mark_last_busy(controller);
    pm_runtime_put_autosuspend(controller);
    if (ret || standby)
        dev_warn(dev, "Lens park/standby failed: %d/%d\n", ret, standby);
    return 0;
}
static int ak_open(struct v4l2_subdev *sd, struct v4l2_subdev_fh *fh)
{
    return pm_runtime_resume_and_get(sd->dev);
}
static int ak_close(struct v4l2_subdev *sd, struct v4l2_subdev_fh *fh)
{
    pm_runtime_mark_last_busy(sd->dev);
    pm_runtime_put_autosuspend(sd->dev);
    return 0;
}
static const struct v4l2_subdev_internal_ops ak_internal_ops = {
    .open = ak_open, .close = ak_close,
};
static const struct v4l2_subdev_ops ak_ops = {};
static int ak_probe(struct i2c_client *client)
{
    struct device *dev = &client->dev;
    struct ak7371 *ak = devm_kzalloc(dev, sizeof(*ak), GFP_KERNEL);
    int ret;
    if (!ak)
        return -ENOMEM;
    ak->supplies[0].supply = "vio";
    ak->supplies[1].supply = "vdd";
    ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(ak->supplies), ak->supplies);
    if (ret)
        return dev_err_probe(dev, ret, "Lens supplies unavailable\n");
    v4l2_i2c_subdev_init(&ak->sd, client, &ak_ops);
    ak->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
    ak->sd.entity.function = MEDIA_ENT_F_LENS;
    ak->sd.internal_ops = &ak_internal_ops;
    v4l2_ctrl_handler_init(&ak->controls, 1);
    ak->focus = v4l2_ctrl_new_std(&ak->controls, &ak_ctrl_ops,
                                V4L2_CID_FOCUS_ABSOLUTE, 0, 1023, 1, 240);
    if (ak->controls.error) {
        ret = ak->controls.error;
        goto controls;
    }
    ak->sd.ctrl_handler = &ak->controls;
    pm_runtime_set_suspended(dev);
    pm_runtime_set_autosuspend_delay(dev, 1000);
    pm_runtime_use_autosuspend(dev);
    pm_runtime_enable(dev);
    ret = v4l2_async_register_subdev(&ak->sd);
    if (ret) {
        pm_runtime_disable(dev);
        goto controls;
    }
    return 0;
controls:
    v4l2_ctrl_handler_free(&ak->controls);
    media_entity_cleanup(&ak->sd.entity);
    return ret;
}
static int ak_remove(struct i2c_client *client)
{
    struct ak7371 *ak = to_ak(&client->dev);
    v4l2_async_unregister_subdev(&ak->sd);
    pm_runtime_disable(&client->dev);
    if (!pm_runtime_status_suspended(&client->dev))
        ak_suspend(&client->dev);
    v4l2_ctrl_handler_free(&ak->controls);
    media_entity_cleanup(&ak->sd.entity);
    return 0;
}
static const struct dev_pm_ops ak_pm = {
    SET_RUNTIME_PM_OPS(ak_suspend, ak_resume, NULL)
    SET_SYSTEM_SLEEP_PM_OPS(pm_runtime_force_suspend, pm_runtime_force_resume)
};
static const struct of_device_id ak_of[] = {
    {.compatible = "asahi-kasei,ak7371"}, {},
};
MODULE_DEVICE_TABLE(of, ak_of);
static struct i2c_driver ak_driver = {
    .driver = {.name="ak7371", .of_match_table=ak_of, .pm=&ak_pm},
    .probe_new=ak_probe, .remove=ak_remove,
};
module_i2c_driver(ak_driver);
MODULE_DESCRIPTION("Sagit IMX386 AK7371 focus actuator");
MODULE_LICENSE("GPL");
