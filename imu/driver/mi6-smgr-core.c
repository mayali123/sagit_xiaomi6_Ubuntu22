// SPDX-License-Identifier: GPL-2.0-only
/* Mi6 SMGR raw IIO bridge for the existing Linux 6.0 ABI.
 * QMI protocol definitions: Yassine Oudjana's qcom_smgr implementation.
 * No synthetic samples; channels register only after real sensor enumeration.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/iio/iio.h>
#include <linux/soc/qcom/qmi.h>
#include <linux/workqueue.h>
#include <linux/wait.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/jiffies.h>
#include "sns_smgr.h"

#define NIMU 2
struct mi6_smgr;
struct mi6_sensor {
 struct mi6_smgr *core;
 struct iio_dev *indio;
 struct mutex lock;
 spinlock_t cache_lock;
 wait_queue_head_t wait;
 struct delayed_work idle_work;
 u8 id;
 u16 rate;
 bool streaming, valid;
 s32 xyz[3];
 unsigned long received, last_read;
 u32 sequence;
};
struct mi6_smgr {
 struct device *dev;
 struct qmi_handle qmi;
 struct sockaddr_qrtr dest;
 spinlock_t dest_lock;
 struct mutex rpc_lock;
 struct work_struct discover;
 bool present, asleep, removing;
 struct mi6_sensor sensor[NIMU];
};
struct mi6_private { struct mi6_sensor *sensor; };

static int rpc(struct mi6_smgr *c, unsigned int msg, unsigned int maxlen,
 struct qmi_elem_info *req_ei, const void *req,
 struct qmi_elem_info *resp_ei, void *resp)
{
 struct sockaddr_qrtr dest;
 struct qmi_txn txn;
 unsigned long flags;
 int ret;
 if (!READ_ONCE(c->present)) return -ENODEV;
 if (READ_ONCE(c->removing) && !(msg == SNS_SMGR_BUFFERING_MSG_ID && req &&
     ((const struct sns_smgr_buffering_req *)req)->action == SNS_SMGR_BUFFERING_ACTION_DELETE)) return -ENODEV;
 mutex_lock(&c->rpc_lock);
 spin_lock_irqsave(&c->dest_lock, flags); dest = c->dest; spin_unlock_irqrestore(&c->dest_lock, flags);
 ret = qmi_txn_init(&c->qmi, &txn, resp_ei, resp);
 if (ret < 0) goto out;
 ret = qmi_send_request(&c->qmi, &dest, &txn, msg, maxlen, req_ei, req);
 if (ret) { qmi_txn_cancel(&txn); goto out; }
 ret = qmi_txn_wait(&txn, 2 * HZ);
 if (ret > 0) ret = 0; /* Linux 6.0 returns decoded byte count on success. */
 out: mutex_unlock(&c->rpc_lock); return ret;
}
static int report(struct mi6_sensor *s, bool enable)
{
 struct sns_smgr_buffering_req req = { .report_id = s->id,
  .action = enable ? SNS_SMGR_BUFFERING_ACTION_ADD : SNS_SMGR_BUFFERING_ACTION_DELETE };
 struct sns_smgr_buffering_resp resp = {};
 int ret;
 if (enable) {
  req.report_rate = (u32)s->rate * 65536;
  req.item_len = 1;
  req.items[0].sensor_id = s->id;
  req.items[0].data_type = SNS_SMGR_DATA_TYPE_PRIMARY;
  req.items[0].decimation = 3;
  req.items[0].sampling_rate = s->rate;
  req.items[0].calibration = 0;
  req.items[0].sample_quality = 0;
  req.notify_suspend_valid = true;
  req.notify_suspend.proc_type = 0;
  req.notify_suspend.send_indications_during_suspend = 0;
 }
 ret = rpc(s->core, SNS_SMGR_BUFFERING_MSG_ID, 128,
  sns_smgr_buffering_req_ei, &req, sns_smgr_buffering_resp_ei, &resp);
 if (ret) return ret;
 if (resp.result || resp.ack_nak) return -EREMOTEIO;
 WRITE_ONCE(s->streaming, enable);
 return 0;
}
static void idle_work(struct work_struct *work)
{
 struct mi6_sensor *s = container_of(to_delayed_work(work), struct mi6_sensor, idle_work);
 mutex_lock(&s->lock);
 if (READ_ONCE(s->streaming)) {
  if (time_after_eq(jiffies, s->last_read + HZ)) {
   report(s, false);
   WRITE_ONCE(s->streaming, false);
  } else mod_delayed_work(system_wq, &s->idle_work, HZ);
 }
 mutex_unlock(&s->lock);
}
static int read_raw(struct iio_dev *indio, const struct iio_chan_spec *chan,
 int *val, int *val2, long mask)
{
 struct mi6_sensor *s = ((struct mi6_private *)iio_priv(indio))->sensor;
 struct mi6_smgr *c = s->core;
 unsigned long flags;
 bool fresh;
 int ret;
 if (mask == IIO_CHAN_INFO_SCALE) { *val = 1; *val2 = 16; return IIO_VAL_FRACTIONAL_LOG2; }
 if (mask == IIO_CHAN_INFO_SAMP_FREQ) { *val = s->rate; return IIO_VAL_INT; }
 if (mask != IIO_CHAN_INFO_RAW) return -EINVAL;
 mutex_lock(&s->lock);
 if (!READ_ONCE(c->present) || READ_ONCE(c->removing)) { ret = -ENODEV; goto out; }
 if (READ_ONCE(c->asleep)) { ret = -EBUSY; goto out; }
 s->last_read = jiffies;
 if (!READ_ONCE(s->streaming)) {
  spin_lock_irqsave(&s->cache_lock, flags); s->valid = false; spin_unlock_irqrestore(&s->cache_lock, flags);
  ret = report(s, true);
  if (ret) goto out;
 }
 spin_lock_irqsave(&s->cache_lock, flags);
 fresh = s->valid && time_before(jiffies, s->received + max_t(unsigned long, 1, HZ / 10));
 spin_unlock_irqrestore(&s->cache_lock, flags);
 if (!fresh) {
  ret = wait_event_interruptible_timeout(s->wait,
   (READ_ONCE(s->valid) && time_before(jiffies, READ_ONCE(s->received) + max_t(unsigned long, 1, HZ / 10))) ||
   !READ_ONCE(c->present) || READ_ONCE(c->removing) || READ_ONCE(c->asleep), HZ);
  if (ret < 0) goto schedule_stop;
  if (!ret) { ret = -ETIMEDOUT; goto schedule_stop; }
 }
 if (!READ_ONCE(c->present) || READ_ONCE(c->removing)) { ret = -ENODEV; goto schedule_stop; }
 if (READ_ONCE(c->asleep)) { ret = -EBUSY; goto schedule_stop; }
 spin_lock_irqsave(&s->cache_lock, flags); *val = s->xyz[chan->address]; spin_unlock_irqrestore(&s->cache_lock, flags);
 ret = IIO_VAL_INT;
 schedule_stop: mod_delayed_work(system_wq, &s->idle_work, HZ);
 out: mutex_unlock(&s->lock); return ret;
}
static const struct iio_info info = { .read_raw = read_raw };
#define AXIS(_type, _mod, _index) { .type = _type, .modified = 1, .channel2 = _mod, \
 .address = _index, .info_mask_separate = BIT(IIO_CHAN_INFO_RAW), \
 .info_mask_shared_by_type = BIT(IIO_CHAN_INFO_SCALE) | BIT(IIO_CHAN_INFO_SAMP_FREQ) }
static const struct iio_chan_spec accel_channels[] = {
 AXIS(IIO_ACCEL, IIO_MOD_X, 0), AXIS(IIO_ACCEL, IIO_MOD_Y, 1), AXIS(IIO_ACCEL, IIO_MOD_Z, 2),
};
static const struct iio_chan_spec gyro_channels[] = {
 AXIS(IIO_ANGL_VEL, IIO_MOD_X, 0), AXIS(IIO_ANGL_VEL, IIO_MOD_Y, 1), AXIS(IIO_ANGL_VEL, IIO_MOD_Z, 2),
};
static void data_handler(struct qmi_handle *hdl, struct sockaddr_qrtr *sq,
 struct qmi_txn *txn, const void *data)
{
 struct mi6_smgr *c = container_of(hdl, struct mi6_smgr, qmi);
 const struct sns_smgr_buffering_report_ind *ind = data;
 const struct sns_smgr_buffering_report_sample *sample;
 struct mi6_sensor *s;
 unsigned long flags;
 int i;
 if (!ind->samples_len || !READ_ONCE(c->present) || READ_ONCE(c->asleep) || READ_ONCE(c->removing)) return;
 if (sq->sq_node != READ_ONCE(c->dest.sq_node) || sq->sq_port != READ_ONCE(c->dest.sq_port)) return;
 /* Exactly one primary sensor was requested per report. */
 if ((ind->metadata.val1 & 0xff) != 1 ||
     ((ind->metadata.val1 >> 8) & 0xff) != ind->report_id ||
     ((ind->metadata.val1 >> 16) & 0xff) != SNS_SMGR_DATA_TYPE_PRIMARY ||
     !ind->metadata.sample_count ||
     (ind->metadata.val1 >> 24) + ind->metadata.sample_count > ind->samples_len) return;
 sample = &ind->samples[(ind->metadata.val1 >> 24) + ind->metadata.sample_count - 1];
 /* Reject firmware-declared invalid / unavailable samples. */
 if ((sample->flags & BIT(3)) || sample->quality >= 10) return;
 for (i = 0; i < NIMU; i++) {
  s = &c->sensor[i]; if (s->id != ind->report_id) continue;
  spin_lock_irqsave(&s->cache_lock, flags);
  s->xyz[0] = (s32)sample->values[0]; s->xyz[1] = (s32)sample->values[1]; s->xyz[2] = (s32)sample->values[2];
  s->received = jiffies; s->sequence++; s->valid = true;
  spin_unlock_irqrestore(&s->cache_lock, flags); wake_up_all(&s->wait); break;
 }
}
static const struct qmi_msg_handler handlers[] = {
 { .type = QMI_INDICATION, .msg_id = SNS_SMGR_BUFFERING_REPORT_MSG_ID,
  .ei = sns_smgr_buffering_report_ind_ei, .decoded_size = sizeof(struct sns_smgr_buffering_report_ind), .fn = data_handler }, {},
};
static void discover(struct work_struct *work)
{
 struct mi6_smgr *c = container_of(work, struct mi6_smgr, discover);
 struct sns_smgr_all_sensor_info_resp *all;
 struct sns_smgr_single_sensor_info_resp *single;
 struct sns_smgr_single_sensor_info_req req;
 struct iio_dev *indio;
 struct mi6_sensor *s;
 int ret, i, k;
 all = kzalloc(sizeof(*all), GFP_KERNEL); single = kzalloc(sizeof(*single), GFP_KERNEL);
 if (!all || !single) goto out;
 ret = rpc(c, SNS_SMGR_ALL_SENSOR_INFO_MSG_ID, 0, NULL, NULL, sns_smgr_all_sensor_info_resp_ei, all);
 if (ret || all->result) { dev_warn(c->dev, "sensor enumeration failed: %d result=%u\n", ret, all->result); goto out; }
 dev_info(c->dev, "enumerated %u sensor types\n", all->item_len);
 for (i = 0; i < all->item_len; i++) {
  if (all->items[i].id == 0) k = 0;
  else if (all->items[i].id == 10) k = 1;
  else continue;
  s = &c->sensor[k];
  mutex_lock(&s->lock); s->streaming = false; s->valid = false; mutex_unlock(&s->lock);
  if (s->indio) continue;
  memset(single, 0, sizeof(*single)); req.sensor_id = s->id;
  ret = rpc(c, SNS_SMGR_SINGLE_SENSOR_INFO_MSG_ID, 16, sns_smgr_single_sensor_info_req_ei, &req,
   sns_smgr_single_sensor_info_resp_ei, single);
  if (ret || single->result || !single->data_type_len || !single->data_types[0].max_sample_rate) { dev_warn(c->dev, "single info id=%u ret=%d result=%u types=%u rate=%u\n", s->id, ret, single->result, single->data_type_len, single->data_types[0].max_sample_rate); continue; }
  s->rate = min_t(u16, 20, single->data_types[0].max_sample_rate);
  indio = iio_device_alloc(c->dev, sizeof(struct mi6_private));
  if (!indio) continue;
  ((struct mi6_private *)iio_priv(indio))->sensor = s;
  indio->name = k ? "mi6-smgr-gyro" : "mi6-smgr-accel";
  indio->info = &info; indio->modes = INDIO_DIRECT_MODE;
  indio->channels = k ? gyro_channels : accel_channels; indio->num_channels = 3;
  ret = iio_device_register(indio);
  if (ret) { iio_device_free(indio); continue; }
  s->indio = indio;
  dev_info(c->dev, "registered %s: %.*s (%.*s), sampling=%u Hz\n", indio->name,
   single->data_types[0].name_len, single->data_types[0].name,
   single->data_types[0].vendor_len, single->data_types[0].vendor, s->rate);
 }
 out: kfree(single); kfree(all);
}
static int new_server(struct qmi_handle *hdl, struct qmi_service *svc)
{
 struct mi6_smgr *c = container_of(hdl, struct mi6_smgr, qmi);
 unsigned long flags;
 if (READ_ONCE(c->removing)) return -ENODEV;
 if (svc->service != SNS_SMGR_QMI_SVC_ID || svc->version != SNS_SMGR_QMI_SVC_V1) return -ENODEV;
 spin_lock_irqsave(&c->dest_lock, flags);
 c->dest.sq_family = AF_QIPCRTR; c->dest.sq_node = svc->node; c->dest.sq_port = svc->port;
 WRITE_ONCE(c->present, true); spin_unlock_irqrestore(&c->dest_lock, flags);
 schedule_work(&c->discover); return 0;
}
static void del_server(struct qmi_handle *hdl, struct qmi_service *svc)
{
 struct mi6_smgr *c = container_of(hdl, struct mi6_smgr, qmi);
 int i;
 if (svc->node != READ_ONCE(c->dest.sq_node) || svc->port != READ_ONCE(c->dest.sq_port)) return;
 WRITE_ONCE(c->present, false);
 for (i = 0; i < NIMU; i++) wake_up_all(&c->sensor[i].wait);
}
static const struct qmi_ops qmi_ops = { .new_server = new_server, .del_server = del_server };
static int probe(struct platform_device *pdev)
{
 struct mi6_smgr *c;
 int i, ret;
 c = devm_kzalloc(&pdev->dev, sizeof(*c), GFP_KERNEL); if (!c) return -ENOMEM;
 c->dev = &pdev->dev; spin_lock_init(&c->dest_lock); mutex_init(&c->rpc_lock); INIT_WORK(&c->discover, discover);
 for (i = 0; i < NIMU; i++) {
  struct mi6_sensor *s = &c->sensor[i]; s->core = c; s->id = i ? 10 : 0;
  mutex_init(&s->lock); spin_lock_init(&s->cache_lock); init_waitqueue_head(&s->wait); INIT_DELAYED_WORK(&s->idle_work, idle_work);
 }
 platform_set_drvdata(pdev, c);
 ret = qmi_handle_init(&c->qmi, 8192, &qmi_ops, handlers); if (ret) return ret;
 ret = qmi_add_lookup(&c->qmi, SNS_SMGR_QMI_SVC_ID, 0, 0);
 if (ret) { qmi_handle_release(&c->qmi); return ret; }
 dev_info(c->dev, "waiting for real SLPI Sensor Manager service\n"); return 0;
}
static int remove_driver(struct platform_device *pdev)
{
 struct mi6_smgr *c = platform_get_drvdata(pdev);
 int i;
 WRITE_ONCE(c->removing, true);
 for (i = 0; i < NIMU; i++) wake_up_all(&c->sensor[i].wait);
 cancel_work_sync(&c->discover);
 for (i = 0; i < NIMU; i++) {
  struct mi6_sensor *s = &c->sensor[i]; cancel_delayed_work_sync(&s->idle_work);
  mutex_lock(&s->lock);
  if (s->streaming) report(s, false);
  s->streaming = false; s->valid = false;
  mutex_unlock(&s->lock);
  if (s->indio) { iio_device_unregister(s->indio); iio_device_free(s->indio); }
 }
 qmi_handle_release(&c->qmi); return 0;
}
static int suspend_driver(struct device *dev)
{
 struct mi6_smgr *c = dev_get_drvdata(dev);
 int i;
 WRITE_ONCE(c->asleep, true);
 for (i = 0; i < NIMU; i++) wake_up_all(&c->sensor[i].wait);
 for (i = 0; i < NIMU; i++) {
  struct mi6_sensor *s = &c->sensor[i]; cancel_delayed_work_sync(&s->idle_work);
  mutex_lock(&s->lock); if (s->streaming) report(s, false); s->streaming = false; s->valid = false; mutex_unlock(&s->lock);
 }
 return 0;
}
static int resume_driver(struct device *dev)
{
 struct mi6_smgr *c = dev_get_drvdata(dev); WRITE_ONCE(c->asleep, false); return 0;
}
static DEFINE_SIMPLE_DEV_PM_OPS(pm_ops, suspend_driver, resume_driver);
static struct platform_driver driver = {
 .probe = probe, .remove = remove_driver, .driver = { .name = "mi6-smgr", .pm = pm_sleep_ptr(&pm_ops) },
};
static struct platform_device *pdev;
static int __init init_driver(void)
{
 int ret = platform_driver_register(&driver); if (ret) return ret;
 pdev = platform_device_register_simple("mi6-smgr", -1, NULL, 0);
 if (IS_ERR(pdev)) { ret = PTR_ERR(pdev); platform_driver_unregister(&driver); return ret; }
 return 0;
}
static void __exit exit_driver(void) { platform_device_unregister(pdev); platform_driver_unregister(&driver); }
module_init(init_driver); module_exit(exit_driver);
MODULE_DESCRIPTION("Xiaomi Mi6 SLPI SMGR raw accelerometer and gyroscope IIO bridge");
MODULE_LICENSE("GPL");
