// SPDX-License-Identifier: GPL-2.0-only
/*
 * wakeguard - keep CPU and GPU awake across screen-off / lock screen
 *
 * Copyright (C) 2026 samfor12
 *
 * Problem (DroidVM): turning the host screen off lets the system suspend and
 * the Adreno GPU power-collapse. A guest VM using virtio-gpu then hangs
 * (guest TDR / 0x116) because the host GPU channel disappears underneath it.
 * Holding a userspace PARTIAL_WAKE_LOCK fixes it but depends on the app
 * staying alive; this module does the same job kernel-side, and does it in a
 * way that cannot crash the system.
 *
 * Layers (each optional; each degrades independently on error):
 *   1. device wakeup  -> blocks system suspend (kernel equivalent of a
 *                        userspace PARTIAL_WAKE_LOCK); device_init_wakeup +
 *                        pm_stay_awake()/pm_relax().
 *   2. CPU PM QoS     -> cpu_latency_qos(0) keeps the CPUs out of deep idle so
 *                        the host keeps servicing the guest promptly.
 *   3. kgsl active    -> kgsl_active_count_get() keeps the Adreno GPU from
 *                        nap/slumber (Qualcomm kernels; built with
 *                        WAKEGUARD_KGSL=1). Also covers the idle-time collapse
 *                        path, not just the suspend path.
 *
 * Fault protection (so the module cannot panic/hang the machine):
 *   - Only PM-subsystem refcount APIs are used: no MMIO, no IRQ handler, no
 *     DMA, no kernel threads, no blocking calls in atomic context.
 *   - Every failure degrades the affected layer and logs, never BUG()/panic.
 *   - A delayed-work watchdog re-checks the device wakeup state every
 *     `watchdog_sec`. On drift it repairs once; after `max_anomalies`
 *     anomalies it disarms everything and stops (fail-safe) instead of
 *     looping. Manual re-enable clears the fail-safe state.
 *   - Init runs a self-test and unrolls cleanly on any error; exit unrolls.
 */

#define pr_fmt(fmt) KBUILD_MODNAME ": " fmt

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/slab.h>
#include <linux/err.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include <linux/jiffies.h>
#include <linux/version.h>
#include <linux/kdev_t.h>
#include <linux/device.h>
#include <linux/sysfs.h>
#include <linux/pm.h>
#include <linux/pm_wakeup.h>
#include <linux/pm_qos.h>

#if defined(WAKEGUARD_KGSL)
/* Qualcomm kgsl symbols, resolved at load on Qualcomm kernels only. The
 * struct is kept opaque so no kgsl header is required to build. */
struct kgsl_device;
extern struct kgsl_device *kgsl_get_device(int dev_idx);
extern int kgsl_active_count_get(struct kgsl_device *device);
extern void kgsl_active_count_put(struct kgsl_device *device);
#endif

#define WAKEGUARD_CLASS_NAME           "wakeguard"
#define WAKEGUARD_DEV_NAME             "wakeguard"
#define WAKEGUARD_DEFAULT_WATCHDOG_SEC 30
#define WAKEGUARD_DEFAULT_MAX_ANOMALIES 3

static bool enable = true;
module_param(enable, bool, 0644);
MODULE_PARM_DESC(enable, "arm wakeguard at load (1/0)");

static bool cpu_qos = true;
module_param(cpu_qos, bool, 0644);
MODULE_PARM_DESC(cpu_qos, "keep CPUs out of deep idle via cpu_latency_qos");

#ifdef WAKEGUARD_KGSL
static bool kgsl = true;
module_param(kgsl, bool, 0644);
MODULE_PARM_DESC(kgsl, "hold the Adreno GPU active via kgsl_active_count");

static int kgsl_idx = 0;
module_param(kgsl_idx, int, 0644);
MODULE_PARM_DESC(kgsl_idx, "kgsl device index to hold (0 = kgsl-3d0)");
#endif

static bool watchdog = true;
module_param(watchdog, bool, 0644);
MODULE_PARM_DESC(watchdog, "enable the state watchdog");

static unsigned int watchdog_sec = WAKEGUARD_DEFAULT_WATCHDOG_SEC;
module_param(watchdog_sec, uint, 0644);
MODULE_PARM_DESC(watchdog_sec, "watchdog interval in seconds (min 5)");

static unsigned int max_anomalies = WAKEGUARD_DEFAULT_MAX_ANOMALIES;
module_param(max_anomalies, uint, 0644);
MODULE_PARM_DESC(max_anomalies, "anomalies before fail-safe disarm");

struct wakeguard_state {
	struct mutex lock;
	struct pm_qos_request cpu_qos;
	bool cpu_qos_enabled;
#ifdef WAKEGUARD_KGSL
	struct kgsl_device *kgsl_dev;
	bool kgsl_enabled;
	bool kgsl_held;
#endif
	bool armed;
	bool failed_safe;
	unsigned int anomalies;
	struct delayed_work wd_work;
};

static struct wakeguard_state wakeguard = {
	.lock = __MUTEX_INITIALIZER(wakeguard.lock),
};

static struct class *wakeguard_class;
static struct device *wakeguard_dev;

static void wakeguard_arm_locked(struct wakeguard_state *s)
{
	/* Layer 1: block system suspend via the device wakeup source. */
	if (wakeguard_dev)
		pm_stay_awake(wakeguard_dev);

	/* Layer 2: keep CPUs out of deep idle. */
	if (s->cpu_qos_enabled)
		cpu_latency_qos_update_request(&s->cpu_qos, 0);

	/* Layer 3: keep the Adreno GPU from nap/slumber. */
#ifdef WAKEGUARD_KGSL
	if (s->kgsl_enabled && !s->kgsl_dev) {
		s->kgsl_dev = kgsl_get_device(kgsl_idx);
		if (!s->kgsl_dev) {
			pr_warn("kgsl device %d not found; GPU layer disabled\n",
				kgsl_idx);
			s->kgsl_enabled = false;
		}
	}
	if (s->kgsl_enabled && s->kgsl_dev && !s->kgsl_held) {
		if (kgsl_active_count_get(s->kgsl_dev)) {
			pr_warn("kgsl_active_count_get failed; GPU layer disabled\n");
			s->kgsl_dev = NULL;
			s->kgsl_enabled = false;
		} else {
			s->kgsl_held = true;
		}
	}
#endif

	s->armed = true;
}

static void wakeguard_disarm_locked(struct wakeguard_state *s)
{
#ifdef WAKEGUARD_KGSL
	if (s->kgsl_held && s->kgsl_dev) {
		kgsl_active_count_put(s->kgsl_dev);
		s->kgsl_held = false;
	}
#endif

	if (s->cpu_qos_enabled)
		cpu_latency_qos_update_request(&s->cpu_qos,
					       PM_QOS_DEFAULT_VALUE);

	if (wakeguard_dev)
		pm_relax(wakeguard_dev);

	s->armed = false;
}

/*
 * Arm or disarm. Idempotent w.r.t. the current state. An explicit re-enable
 * clears the fail-safe state so the module can recover after a fault. Never
 * calls out on a failure that would destabilise the system - the layers
 * already degraded themselves in arm_locked().
 */
static int wakeguard_set_active(struct wakeguard_state *s, bool on)
{
	/* Cancel before taking the lock: the watchdog work takes the same lock,
	 * and cancel_delayed_work_sync() would otherwise wait for a work item
	 * that is itself blocked on this mutex (self-deadlock). */
	if (!on)
		cancel_delayed_work_sync(&s->wd_work);

	mutex_lock(&s->lock);

	if (on) {
		s->failed_safe = false;
		s->anomalies = 0;
		if (!s->armed)
			wakeguard_arm_locked(s);
		if (watchdog)
			schedule_delayed_work(&s->wd_work,
					      msecs_to_jiffies(watchdog_sec * 1000));
	} else {
		if (s->armed)
			wakeguard_disarm_locked(s);
	}

	mutex_unlock(&s->lock);

	pr_info("%s\n", on ? "armed" : "disarmed");
	return 0;
}

/*
 * Watchdog (runs as a delayed work, i.e. process context, so it may take the
 * mutex and call the PM APIs). It only *observes* the device wakeup source,
 * which is the one piece of state that can drift if a future edit
 * mis-balances the refcounts. The CPU-QoS and kgsl requests are private and
 * cannot drift.
 */
static void wakeguard_watchdog(struct work_struct *work)
{
	struct wakeguard_state *s =
		container_of(to_delayed_work(work), struct wakeguard_state,
			     wd_work);
	bool reschedule = false;
	bool active = false;

	mutex_lock(&s->lock);

	if (!watchdog || !s->armed || s->failed_safe)
		goto out;

	if (wakeguard_dev && wakeguard_dev->power.wakeup)
		active = wakeguard_dev->power.wakeup->active;

	if (!active) {
		/* Refcount was lost: re-acquire once. */
		pm_stay_awake(wakeguard_dev);
		s->anomalies++;
		pr_warn("device wakeup drifted inactive; re-acquired "
			"(anomaly %u/%u)\n", s->anomalies, max_anomalies);
	}

	if (s->anomalies >= max_anomalies) {
		pr_err("too many anomalies; fail-safe disarm\n");
		wakeguard_disarm_locked(s);
		s->failed_safe = true;
		goto out;
	}

	reschedule = true;

out:
	mutex_unlock(&s->lock);

	if (reschedule)
		schedule_delayed_work(&s->wd_work,
				      msecs_to_jiffies(watchdog_sec * 1000));
}

/*
 * Init self-test: arm and disarm once and verify the device wakeup actually
 * flips. If it does not, the module refuses to load instead of running with a
 * broken core layer.
 */
static int wakeguard_selftest(struct device *dev)
{
	if (!dev || !dev->power.wakeup) {
		pr_err("selftest: no device wakeup source\n");
		return -EIO;
	}

	pm_stay_awake(dev);
	if (!dev->power.wakeup->active) {
		pr_err("selftest: device wakeup did not activate\n");
		pm_relax(dev);
		return -EIO;
	}
	pm_relax(dev);
	if (dev->power.wakeup->active) {
		pr_err("selftest: device wakeup did not relax\n");
		return -EIO;
	}
	return 0;
}

/* ---------------- sysfs ---------------- */

static ssize_t enable_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	struct wakeguard_state *s = &wakeguard;
	int on;

	mutex_lock(&s->lock);
	on = s->armed ? 1 : 0;
	mutex_unlock(&s->lock);

	return scnprintf(buf, PAGE_SIZE, "%d\n", on);
}

static ssize_t enable_store(struct device *dev, struct device_attribute *attr,
			    const char *buf, size_t count)
{
	bool on;
	int ret;

	ret = kstrtobool(buf, &on);
	if (ret)
		return ret;

	ret = wakeguard_set_active(&wakeguard, on);
	if (ret)
		return ret;

	return count;
}
static DEVICE_ATTR_RW(enable);

static ssize_t state_show(struct device *dev, struct device_attribute *attr,
			  char *buf)
{
	struct wakeguard_state *s = &wakeguard;
	int armed, failed_safe, cpu_qos_on;
	unsigned int anomalies;
#ifdef WAKEGUARD_KGSL
	int kgsl_state;
#endif

	mutex_lock(&s->lock);
	armed = s->armed ? 1 : 0;
	failed_safe = s->failed_safe ? 1 : 0;
	anomalies = s->anomalies;
	cpu_qos_on = s->cpu_qos_enabled ? 1 : 0;
#ifdef WAKEGUARD_KGSL
	kgsl_state = (s->kgsl_enabled && s->kgsl_held) ? 2 :
		     s->kgsl_enabled ? 1 : 0;
#endif
	mutex_unlock(&s->lock);

#ifdef WAKEGUARD_KGSL
	return scnprintf(buf, PAGE_SIZE,
			 "armed=%d failed_safe=%d anomalies=%u "
			 "cpu_qos=%s kgsl=%s\n",
			 armed, failed_safe, anomalies,
			 cpu_qos_on ? "on" : "off",
			 kgsl_state == 2 ? "held" :
			 kgsl_state == 1 ? "pending" : "off");
#else
	return scnprintf(buf, PAGE_SIZE,
			 "armed=%d failed_safe=%d anomalies=%u cpu_qos=%s\n",
			 armed, failed_safe, anomalies,
			 cpu_qos_on ? "on" : "off");
#endif
}
static DEVICE_ATTR_RO(state);

static struct attribute *wakeguard_attrs[] = {
	&dev_attr_enable.attr,
	&dev_attr_state.attr,
	NULL,
};
ATTRIBUTE_GROUPS(wakeguard);

/* ---------------- init/exit ---------------- */

static int __init wakeguard_init(void)
{
	struct wakeguard_state *s = &wakeguard;
	int ret;

	if (watchdog_sec < 5) {
		pr_warn("watchdog_sec %u < 5; clamping to 5\n", watchdog_sec);
		watchdog_sec = 5;
	}

	INIT_DELAYED_WORK(&s->wd_work, wakeguard_watchdog);

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
	wakeguard_class = class_create(WAKEGUARD_CLASS_NAME);
#else
	wakeguard_class = class_create(THIS_MODULE, WAKEGUARD_CLASS_NAME);
#endif
	if (IS_ERR(wakeguard_class)) {
		ret = PTR_ERR(wakeguard_class);
		pr_err("class_create failed (%d)\n", ret);
		return ret;
	}
	wakeguard_class->dev_groups = wakeguard_groups;

	wakeguard_dev = device_create(wakeguard_class, NULL, MKDEV(0, 0), NULL,
				      WAKEGUARD_DEV_NAME);
	if (IS_ERR(wakeguard_dev)) {
		ret = PTR_ERR(wakeguard_dev);
		pr_err("device_create failed (%d)\n", ret);
		goto err_device;
	}

	/* Layer 1: give the device a wakeup source. */
	if (device_init_wakeup(wakeguard_dev, true))
		pr_warn("device_init_wakeup failed; suspend-block layer "
			"will be a no-op\n");

	s->cpu_qos_enabled = cpu_qos;
#ifdef WAKEGUARD_KGSL
	s->kgsl_enabled = kgsl;
#endif

	if (s->cpu_qos_enabled) {
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
		cpu_latency_qos_add_request(&s->cpu_qos, PM_QOS_DEFAULT_VALUE);
#else
		pm_qos_add_request(&s->cpu_qos, PM_QOS_CPU_DMA_LATENCY,
				   PM_QOS_DEFAULT_VALUE);
#endif
	}

	ret = wakeguard_selftest(wakeguard_dev);
	if (ret) {
		pr_err("selftest failed (%d); refusing to load\n", ret);
		goto err_selftest;
	}

	if (enable)
		wakeguard_set_active(s, true);

	pr_info("loaded (enable=%d cpu_qos=%d watchdog=%d watchdog_sec=%u)\n",
		enable, cpu_qos, watchdog, watchdog_sec);
	return 0;

err_selftest:
	if (s->cpu_qos_enabled) {
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
		cpu_latency_qos_remove_request(&s->cpu_qos);
#else
		pm_qos_remove_request(&s->cpu_qos);
#endif
		s->cpu_qos_enabled = false;
	}
	device_init_wakeup(wakeguard_dev, false);
	device_destroy(wakeguard_class, MKDEV(0, 0));
	wakeguard_dev = NULL;
	class_destroy(wakeguard_class);
	wakeguard_class = NULL;
	return ret;

err_device:
	class_destroy(wakeguard_class);
	wakeguard_class = NULL;
	return ret;
}

static void __exit wakeguard_exit(void)
{
	struct wakeguard_state *s = &wakeguard;

	/* Disarm before tearing anything down; this also cancels the watchdog. */
	if (s->armed)
		wakeguard_set_active(s, false);
	else
		cancel_delayed_work_sync(&s->wd_work);

	if (s->cpu_qos_enabled) {
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
		cpu_latency_qos_remove_request(&s->cpu_qos);
#else
		pm_qos_remove_request(&s->cpu_qos);
#endif
		s->cpu_qos_enabled = false;
	}

	if (wakeguard_dev) {
		device_init_wakeup(wakeguard_dev, false);
		device_destroy(wakeguard_class, MKDEV(0, 0));
		wakeguard_dev = NULL;
	}
	if (wakeguard_class) {
		class_destroy(wakeguard_class);
		wakeguard_class = NULL;
	}

	pr_info("unloaded\n");
}

module_init(wakeguard_init);
module_exit(wakeguard_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("samfor12");
MODULE_DESCRIPTION("Keep CPU and GPU awake across screen-off for DroidVM guests");
MODULE_VERSION("0.4.0");
