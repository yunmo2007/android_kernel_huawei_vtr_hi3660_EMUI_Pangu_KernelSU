// SPDX-License-Identifier: GPL-2.0
/*
 *  Copyright (C) 2019 Linaro Limited.
 *
 *  Author: Daniel Lezcano <daniel.lezcano@linaro.org>
 *
 *  Modified for hi3660: add automatic registration, multi-cluster support,
 *  kernel thread based temperature control with sysfs tunables.
 *  Further enhanced: dynamic idle duration calculation, per-cluster sysfs,
 *  battery/load awareness.
 */
#define pr_fmt(fmt) "cpuidle cooling: " fmt

#include <linux/cpu_cooling.h>
#include <linux/cpuidle.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/idle_inject.h>
#include <linux/of_device.h>
#include <linux/slab.h>
#include <linux/thermal.h>
#include <linux/kthread.h>
#include <linux/delay.h>
#include <linux/kobject.h>
#include <linux/cpufreq.h>
#include <linux/sysfs.h>
#include <linux/sched.h>
#include <linux/power_supply.h>
#include <linux/kernel_stat.h>
#include <linux/fb.h>
#include <linux/notifier.h>

static LIST_HEAD(registered_drivers_list);

static bool auto_control_enabled = true;

/* Dynamically calculated threshold for core frequency (kHz)*/
static unsigned int big_core_threshold;

/* Screen Status */
static bool screen_is_on = true;
static bool screen_aware_enabled = true;

/* Progressive Control Switch */
static bool progressive_control_enabled = true;

/* Load Threshold (Percentage) */
static int load_threshold = 50;

/**
 * struct cpuidle_cooling_device - data for the idle cooling device
 * @ii_dev: idle inject device
 * @state: cooling state (0~100)
 * @user_duration_us: user-set idle duration (0 = not set)
 * @dynamic_duration_us: last calculated dynamic duration
 * @use_dynamic: flag to use dynamic calculation
 * @is_big: true if this is a big cluster
 * @kobj: sysfs kobject for this cluster
 * @list: list head for global list
 */
struct cpuidle_cooling_device {
	struct idle_inject_device *ii_dev;
	struct cpuidle_driver *drv;
	unsigned long state;
	unsigned int user_duration_us;
	unsigned int dynamic_duration_us;
	bool use_dynamic;
	bool is_big;
	struct kobject kobj;
	struct list_head list;
};

/* Record the registered drivers (for duplicate avoidance) */
struct drv_node {
	struct list_head node;
	struct cpuidle_driver *drv;
};
static LIST_HEAD(registered_drivers);

/* Global temperature control parameters (can be adjusted dynamically using sysfs) */
static int idle_temp_high = 55000;   /* Trigger injection (mC) */
static int idle_temp_low = 45000;    /* Stop injection (mC) */
static int idle_check_ms = 5000;     /* Inspection interval (ms) */
static int idle_inject_little = 20;  /* Injection percentage for little cluster */
static int idle_inject_big = 15;     /* Injection percentage for big cluster */

/* Global device pointers */
static struct thermal_zone_device *soc_zone;
static struct thermal_cooling_device *idle_cdev_little;
static struct thermal_cooling_device *idle_cdev_big;
static struct task_struct *idle_control_task;
static struct kobject *idle_cooling_kobj;

/* Global cpuidle cooling devices for sysfs */
static struct cpuidle_cooling_device *little_cdev_obj;
static struct cpuidle_cooling_device *big_cdev_obj;

/**
 * cpuidle_cooling_runtime - Running time computation
 * @idle_duration_us: CPU idle time to inject in microseconds
 * @state: a percentile based number
 *
 * The running duration is computed from the idle injection duration
 * which is fixed. If we reach 100% of idle injection ratio, that
 * means the running duration is zero. If we have a 50% ratio
 * injection, that means we have equal duration for idle and for
 * running duration.
 *
 * The formula is deduced as follows:
 *
 *  running = idle x ((100 / ratio) - 1)
 *
 * For precision purpose for integer math, we use the following:
 *
 *  running = (idle x 100) / ratio - idle
 *
 * For example, if we have an injected duration of 50%, then we end up
 * with 10ms of idle injection and 10ms of running duration.
 *
 * Return: An unsigned int for a usec based runtime duration.
 */
static unsigned int cpuidle_cooling_runtime(unsigned int idle_duration_us,
					    unsigned long state)
{
	if (!state)
		return 0;

	return ((idle_duration_us * 100) / state) - idle_duration_us;
}

/**
 * cpuidle_cooling_get_max_state - Get the maximum state
 * @cdev  : the thermal cooling device
 * @state : a pointer to the state variable to be filled
 *
 * The function always returns 100 as the injection ratio. It is
 * percentile based for consistency accross different platforms.
 *
 * Return: The function can not fail, it is always zero
 */
static int cpuidle_cooling_get_max_state(struct thermal_cooling_device *cdev,
					 unsigned long *state)
{
	*state = 100;
	return 0;
}

/**
 * cpuidle_cooling_get_cur_state - Get the current cooling state
 * @cdev: the thermal cooling device
 * @state: a pointer to the state
 *
 * The function just copies  the state value from the private thermal
 * cooling device structure, the mapping is 1 <-> 1.
 *
 * Return: The function can not fail, it is always zero
 */
static int cpuidle_cooling_get_cur_state(struct thermal_cooling_device *cdev,
					 unsigned long *state)
{
	struct cpuidle_cooling_device *idle_cdev = cdev->devdata;
	*state = idle_cdev->state;
	return 0;
}

/**
 * cpuidle_cooling_set_cur_state - Set the current cooling state
 * @cdev: the thermal cooling device
 * @state: the target state
 *
 * The function checks first if we are initiating the mitigation which
 * in turn wakes up all the idle injection tasks belonging to the idle
 * cooling device. In any case, it updates the internal state for the
 * cooling device.
 *
 * Return: The function can not fail, it is always zero
 */
static int cpuidle_cooling_set_cur_state(struct thermal_cooling_device *cdev,
					 unsigned long state)
{
	struct cpuidle_cooling_device *idle_cdev = cdev->devdata;
	struct idle_inject_device *ii_dev = idle_cdev->ii_dev;
	unsigned long current_state = idle_cdev->state;
	unsigned int runtime_us, idle_duration_us;

	idle_cdev->state = state;

	idle_inject_get_duration(ii_dev, &runtime_us, &idle_duration_us);

	runtime_us = cpuidle_cooling_runtime(idle_duration_us, state);

	idle_inject_set_duration(ii_dev, runtime_us, idle_duration_us);

	if (current_state == 0 && state > 0) {
		idle_inject_start(ii_dev);
	} else if (current_state > 0 && !state)  {
		idle_inject_stop(ii_dev);
	}

	return 0;
}

/**
 * cpuidle_cooling_ops - thermal cooling device ops
 */
static struct thermal_cooling_device_ops cpuidle_cooling_ops = {
	.get_max_state = cpuidle_cooling_get_max_state,
	.get_cur_state = cpuidle_cooling_get_cur_state,
	.set_cur_state = cpuidle_cooling_set_cur_state,
};

static int fb_notifier_callback(struct notifier_block *nb,
                                unsigned long event, void *data)
{
    struct fb_event *ev = data;
    if (event == FB_EVENT_BLANK) {
        int *blank = ev->data;
        screen_is_on = (*blank == FB_BLANK_UNBLANK);
    }
    return NOTIFY_OK;
}

static struct notifier_block fb_notifier = {
    .notifier_call = fb_notifier_callback,
};

/* ========== Per-cluster idle_duration sysfs ========== */

static ssize_t idle_duration_show(struct kobject *kobj,
                                  struct kobj_attribute *attr, char *buf)
{
    struct cpuidle_cooling_device *idle_cdev =
        container_of(kobj, struct cpuidle_cooling_device, kobj);
    if (!idle_cdev || !idle_cdev->ii_dev) {
        pr_err("idle_duration_show: invalid device\n");
        return -ENODEV;
    }
    unsigned int val = idle_cdev->user_duration_us ?
                       idle_cdev->user_duration_us :
                       idle_cdev->dynamic_duration_us;
    return sprintf(buf, "%u\n", val);
}

static ssize_t idle_duration_store(struct kobject *kobj,
				   struct kobj_attribute *attr,
				   const char *buf, size_t count)
{
	struct cpuidle_cooling_device *idle_cdev =
		container_of(kobj, struct cpuidle_cooling_device, kobj);
	unsigned int val;
	int ret = kstrtouint(buf, 10, &val);

    if (!idle_cdev || !idle_cdev->ii_dev) {
        pr_err("idle_duration_store: invalid device\n");
        return -ENODEV;
    }

	if (ret)
		return ret;

	if (val == 0) {
		/* Restore dynamic calculation */
		idle_cdev->user_duration_us = 0;
		idle_cdev->use_dynamic = true;
		/* Need drv to recalc, but we don't have it here; we can use existing dynamic value */
		/* We'll compute on next update, but for now keep old dynamic */
	} else {
		idle_cdev->user_duration_us = val;
		idle_cdev->use_dynamic = false;
	}

	/* Update idle_inject duration */
	unsigned int runtime_us, old_duration;
	idle_inject_get_duration(idle_cdev->ii_dev, &runtime_us, &old_duration);
	idle_inject_set_duration(idle_cdev->ii_dev, runtime_us, val);
	return count;
}

static struct kobj_attribute idle_duration_attr =
    __ATTR(idle_duration_us, 0644, idle_duration_show, idle_duration_store);

static void cpuidle_cooling_kobj_release(struct kobject *kobj)
{
    /* No additional release required, idle_cdev managed by other logic */
}

static struct kobj_type cpuidle_cooling_ktype = {
    .release = cpuidle_cooling_kobj_release,
    .sysfs_ops = &kobj_sysfs_ops,
};

static ssize_t auto_control_show(struct kobject *kobj,
                                 struct kobj_attribute *attr, char *buf)
{
    return sprintf(buf, "%d\n", auto_control_enabled);
}

static ssize_t auto_control_store(struct kobject *kobj,
                                  struct kobj_attribute *attr,
                                  const char *buf, size_t count)
{
    int val;
    if (kstrtoint(buf, 10, &val))
        return -EINVAL;
    auto_control_enabled = !!val;
    return count;
}
static struct kobj_attribute auto_control_attr =
    __ATTR(auto_control, 0644, auto_control_show, auto_control_store);

static unsigned int cpuidle_cooling_calc_duration(struct cpuidle_driver *drv,
						  bool is_big);
						  
static ssize_t reset_defaults_show(struct kobject *kobj,
                                   struct kobj_attribute *attr, char *buf)
{
    return sprintf(buf, "write '1' to reset all settings to defaults\n");
}

static ssize_t reset_defaults_store(struct kobject *kobj,
                                    struct kobj_attribute *attr,
                                    const char *buf, size_t count)
{
    /* Reset temperature parameters */
	progressive_control_enabled = true;
	screen_aware_enabled = true;
	load_threshold = 50;
    idle_temp_high = 55000;
    idle_temp_low = 45000;
    idle_check_ms = 5000;
	idle_inject_little = 20;
	idle_inject_big = 15;

    /* Reset automatic control */
    auto_control_enabled = true;

    /* Reset the idle_duration_us of each cluster to a dynamically calculated value */
    if (little_cdev_obj && little_cdev_obj->ii_dev) {
        little_cdev_obj->user_duration_us = 0;
        little_cdev_obj->use_dynamic = true;
        unsigned int new_duration = cpuidle_cooling_calc_duration(
            little_cdev_obj->drv, false);
        little_cdev_obj->dynamic_duration_us = new_duration;
        unsigned int runtime_us, old;
        idle_inject_get_duration(little_cdev_obj->ii_dev, &runtime_us, &old);
        idle_inject_set_duration(little_cdev_obj->ii_dev, runtime_us, new_duration);
    }
    if (big_cdev_obj && big_cdev_obj->ii_dev) {
        big_cdev_obj->user_duration_us = 0;
        big_cdev_obj->use_dynamic = true;
        unsigned int new_duration = cpuidle_cooling_calc_duration(
            big_cdev_obj->drv, true);
        big_cdev_obj->dynamic_duration_us = new_duration;
        unsigned int runtime_us, old;
        idle_inject_get_duration(big_cdev_obj->ii_dev, &runtime_us, &old);
        idle_inject_set_duration(big_cdev_obj->ii_dev, runtime_us, new_duration);
    }

    pr_info("All idle_cooling settings reset to defaults\n");
    return count;
}
static struct kobj_attribute reset_defaults_attr =
    __ATTR(reset_defaults, 0644, reset_defaults_show, reset_defaults_store);

/* ========== Dynamic Calculation ========== */

static int get_battery_capacity(void)
{
	struct power_supply *psy;
	union power_supply_propval val;
	int ret;

	psy = power_supply_get_by_name("battery");
	if (!psy)
		return -ENODEV;

	ret = power_supply_get_property(psy, POWER_SUPPLY_PROP_CAPACITY, &val);
	power_supply_put(psy);
	if (ret)
		return -EIO;
	return val.intval;
}

/*
 * cpuidle_cooling_calc_duration - Dynamically calculate idle duration
 * @drv: cpuidle driver for the cluster
 * @is_big: true if this is a big cluster
 *
 * Uses system load (CPU utilization), battery level, and cluster type
 * to decide a suitable idle injection duration.
 * Returns duration in microseconds.
 */
static unsigned int cpuidle_cooling_calc_duration(struct cpuidle_driver *drv,
						  bool is_big)
{
    unsigned int base = TICK_USEC;          /* 10ms */
    int load_factor = 1;
    int battery_factor = 1;
    unsigned int duration;
    u64 total_idle = 0, total_active = 0;
    int cpu;
    unsigned int usage_percent = 0;
    static int prev_load_factor = 1;
    int batt;  

    /* ---------- 1. Load factor based on CPU usage ---------- */
    for_each_cpu(cpu, drv->cpumask) {
        struct kernel_cpustat *kcs = &kcpustat_cpu(cpu);
        u64 idle = kcs->cpustat[CPUTIME_IDLE] + kcs->cpustat[CPUTIME_IOWAIT];
        u64 active = kcs->cpustat[CPUTIME_USER] + kcs->cpustat[CPUTIME_NICE] +
                     kcs->cpustat[CPUTIME_SYSTEM] + kcs->cpustat[CPUTIME_IRQ] +
                     kcs->cpustat[CPUTIME_SOFTIRQ] + kcs->cpustat[CPUTIME_STEAL];
        total_idle += idle;
        total_active += active;
    }

    if (total_idle + total_active > 0) {
        usage_percent = (total_active * 100) / (total_idle + total_active);
    } else {
        usage_percent = 0;   /* Avoid division by zero */
    }

    /* Mapping load_factor based on usage: the lower the usage, the larger the factor (i.e., allowing longer idle) */
    if (usage_percent < 20)
        load_factor = 5;
    else if (usage_percent < 40)
        load_factor = 3;
    else if (usage_percent < 70)
        load_factor = 2;
    else
        load_factor = 1;

    /* Smoothing (averaged with historical values) */
    load_factor = (load_factor + prev_load_factor) / 2;
    prev_load_factor = load_factor;

	/* ---------- 2. Battery level factor ---------- */
	batt = get_battery_capacity();
	if (batt >= 0) {
		if (batt < 15)
			battery_factor = 3;      /* critical */
		else if (batt < 30)
			battery_factor = 2;
		else
			battery_factor = 1;      /* normal or high */
	}

	/* ---------- 3. Cluster type adjustment ---------- */
	duration = base * load_factor * battery_factor;
	if (is_big)
		duration = duration * 2 / 3;   /* big cluster shorter */

	/* Clamp to reasonable range: 10ms ~ 500ms */
	if (duration < TICK_USEC)
		duration = TICK_USEC;
	if (duration > 500000)
		duration = 500000;

    pr_debug("calc_duration: cluster=%s, usage=%u%%, load_factor=%d, batt_factor=%d, result=%u\n",
             is_big ? "big" : "little", usage_percent, load_factor, battery_factor, duration);
    return duration;
}

/* ========== Registration ========== */

/**
 * __cpuidle_cooling_register: register the cooling device
 * @drv: a cpuidle driver structure pointer
 * @np: a device node structure pointer used for the thermal binding
 *
 * This function is in charge of allocating the cpuidle cooling device
 * structure, the idle injection, initialize them and register the
 * cooling device to the thermal framework.
 *
 * Return: zero on success, a negative value returned by one of the
 * underlying subsystem in case of error
 */
static int __cpuidle_cooling_register(struct device_node *np,
				      struct cpuidle_driver *drv)
{
	struct idle_inject_device *ii_dev;
	struct cpuidle_cooling_device *idle_cdev;
	struct thermal_cooling_device *cdev;
	struct device *dev;
	unsigned int idle_duration_us;
	unsigned int latency_us = UINT_MAX;
	char *name;
	int ret;
	bool is_big = false;
	int first_cpu = cpumask_first(drv->cpumask);
	unsigned int max_freq = cpufreq_quick_get_max(first_cpu);

	/* Determine if this is big cluster using global threshold */
	if (max_freq && big_core_threshold && max_freq > big_core_threshold)
		is_big = true;

	idle_cdev = kzalloc(sizeof(*idle_cdev), GFP_KERNEL);
	if (!idle_cdev) {
		ret = -ENOMEM;
		goto out;
	}

    /* Initialize and add kobject to idle_cooling_kobj */
    if (idle_cooling_kobj) {
        ret = kobject_init_and_add(&idle_cdev->kobj, &cpuidle_cooling_ktype,
                                   idle_cooling_kobj, "%s", is_big ? "big" : "little");
        if (ret) {
            pr_err("Failed to create kobject for %s cluster\n", is_big ? "big" : "little");
            goto out_unregister;
        }
        /* Create idle_duration_us attribute file under this kobject */
        ret = sysfs_create_file(&idle_cdev->kobj, &idle_duration_attr.attr);
        if (ret) {
            pr_warn("Failed to create idle_duration_us for %s cluster\n",
                    is_big ? "big" : "little");
        }
    }

	ii_dev = idle_inject_register(drv->cpumask);
	if (!ii_dev) {
		ret = -EINVAL;
		goto out_kfree;
	}

	idle_cdev->ii_dev = ii_dev;
	idle_cdev->drv = drv;
	idle_cdev->is_big = is_big;
	idle_cdev->user_duration_us = 0;

	/* Read device tree or use dynamic calculation */
	if (np && !of_property_read_u32(np, "duration-us", &idle_duration_us)) {
		idle_cdev->use_dynamic = false;
	} else {
		idle_duration_us = cpuidle_cooling_calc_duration(drv, is_big);
		idle_cdev->dynamic_duration_us = idle_duration_us;
		idle_cdev->use_dynamic = true;
	}

	of_property_read_u32(np, "exit-latency-us", &latency_us);
	idle_inject_set_duration(ii_dev, TICK_USEC, idle_duration_us);
	idle_inject_set_latency(ii_dev, latency_us);

	dev = get_cpu_device(first_cpu);
	name = kasprintf(GFP_KERNEL, "idle-%s", dev_name(dev));
	if (!name) {
		ret = -ENOMEM;
		goto out_unregister;
	}

	if (np) {
		cdev = thermal_of_cooling_device_register(np, name, idle_cdev,
							  &cpuidle_cooling_ops);
	} else {
		cdev = thermal_cooling_device_register(name, idle_cdev,
						       &cpuidle_cooling_ops);
	}

	if (IS_ERR(cdev)) {
		ret = PTR_ERR(cdev);
		goto out_kfree_name;
	}

	pr_info("%s: %s cluster idle duration=%u, latency=%u\n",
		name, is_big ? "big" : "little", idle_duration_us, latency_us);

	/* Save for temperature control thread and sysfs */
	if (is_big) {
		idle_cdev_big = cdev;
		big_cdev_obj = idle_cdev;
		pr_info("big_cdev_obj set, ii_dev=%p\n", idle_cdev->ii_dev);
	} else {
		idle_cdev_little = cdev;
		little_cdev_obj = idle_cdev;
		pr_info("little_cdev_obj set, ii_dev=%p\n", idle_cdev->ii_dev);
	}

	kfree(name);
	return 0;

out_kfree_name:
	kfree(name);
out_unregister:
	idle_inject_unregister(ii_dev);
out_kfree:
	kfree(idle_cdev);
out:
	return ret;
}

/**
 * cpuidle_cooling_register - Idle cooling device initialization function
 * @drv: a cpuidle driver structure pointer
 *
 * This function is in charge of creating a cooling device per cpuidle
 * driver and register it to the thermal framework.
 *
 * Return: zero on success, or negative value corresponding to the
 * error detected in the underlying subsystems.
 */
void cpuidle_cooling_register(struct cpuidle_driver *drv)
{
	struct device_node *cooling_node;
	struct device_node *cpu_node;
	int cpu, ret;
	bool any_node_found = false;

	/* Check each CPU for thermal-idle node */
	for_each_cpu(cpu, drv->cpumask) {
		cpu_node = of_cpu_device_node_get(cpu);
		cooling_node = of_get_child_by_name(cpu_node, "thermal-idle");
		of_node_put(cpu_node);
		if (cooling_node) {
			any_node_found = true;
			ret = __cpuidle_cooling_register(cooling_node, drv);
			of_node_put(cooling_node);
			if (ret) {
				pr_err("Failed to register cpuidle cooling for cpu%d: %d\n", cpu, ret);
			}
			break;  /* Register only once per driver */
		}
	}

	/* If no DT node, use default params (dynamic calculation will be used) */
	if (!any_node_found) {
		pr_info("No thermal-idle nodes found, registering with dynamic duration for cpumask %*pbl\n",
			cpumask_pr_args(drv->cpumask));
		ret = __cpuidle_cooling_register(NULL, drv);
		if (ret)
			pr_err("Failed to register default cpuidle cooling device: %d\n", ret);
	}
}
EXPORT_SYMBOL_GPL(cpuidle_cooling_register);

/* ========== Kernel Temperature Control Thread and SysFS ========== */

static ssize_t progressive_show(struct kobject *kobj,
                                struct kobj_attribute *attr, char *buf)
{
    return sprintf(buf, "%d\n", progressive_control_enabled);
}

static ssize_t progressive_store(struct kobject *kobj,
                                 struct kobj_attribute *attr,
                                 const char *buf, size_t count)
{
    int val;
    if (kstrtoint(buf, 10, &val))
        return -EINVAL;
    progressive_control_enabled = !!val;
    return count;
}
static struct kobj_attribute progressive_attr =
    __ATTR(progressive_control, 0644, progressive_show, progressive_store);

static ssize_t screen_aware_show(struct kobject *kobj,
                                 struct kobj_attribute *attr, char *buf)
{
    return sprintf(buf, "%d\n", screen_aware_enabled);
}

static ssize_t screen_aware_store(struct kobject *kobj,
                                  struct kobj_attribute *attr,
                                  const char *buf, size_t count)
{
    int val;
    if (kstrtoint(buf, 10, &val))
        return -EINVAL;
    screen_aware_enabled = !!val;
    return count;
}
static struct kobj_attribute screen_aware_attr =
    __ATTR(screen_aware, 0644, screen_aware_show, screen_aware_store);

static ssize_t load_threshold_show(struct kobject *kobj,
                                   struct kobj_attribute *attr, char *buf)
{
    return sprintf(buf, "%d\n", load_threshold);
}

static ssize_t load_threshold_store(struct kobject *kobj,
                                    struct kobj_attribute *attr,
                                    const char *buf, size_t count)
{
    int val;
    if (kstrtoint(buf, 10, &val) || val < 0 || val > 100)
        return -EINVAL;
    load_threshold = val;
    return count;
}
static struct kobj_attribute load_threshold_attr =
    __ATTR(load_threshold, 0644, load_threshold_show, load_threshold_store);

static ssize_t temp_high_show(struct kobject *kobj, struct kobj_attribute *attr,
			      char *buf)
{
	return sprintf(buf, "%d\n", idle_temp_high);
}

static ssize_t temp_high_store(struct kobject *kobj, struct kobj_attribute *attr,
			       const char *buf, size_t count)
{
	int ret = kstrtoint(buf, 10, &idle_temp_high);
	return ret ? ret : count;
}

static ssize_t temp_low_show(struct kobject *kobj, struct kobj_attribute *attr,
			     char *buf)
{
	return sprintf(buf, "%d\n", idle_temp_low);
}

static ssize_t temp_low_store(struct kobject *kobj, struct kobj_attribute *attr,
			      const char *buf, size_t count)
{
	int ret = kstrtoint(buf, 10, &idle_temp_low);
	return ret ? ret : count;
}

static ssize_t check_ms_show(struct kobject *kobj, struct kobj_attribute *attr,
			     char *buf)
{
	return sprintf(buf, "%d\n", idle_check_ms);
}

static ssize_t check_ms_store(struct kobject *kobj, struct kobj_attribute *attr,
			      const char *buf, size_t count)
{
	int ret = kstrtoint(buf, 10, &idle_check_ms);
	if (ret)
		return ret;
	if (idle_check_ms < 100)
		idle_check_ms = 100;
	return count;
}

static ssize_t inject_little_show(struct kobject *kobj, struct kobj_attribute *attr,
				  char *buf)
{
	return sprintf(buf, "%d\n", idle_inject_little);
}

static ssize_t inject_little_store(struct kobject *kobj, struct kobj_attribute *attr,
				   const char *buf, size_t count)
{
	int ret = kstrtoint(buf, 10, &idle_inject_little);
	if (ret)
		return ret;
	if (idle_inject_little > 100)
		idle_inject_little = 100;
	if (idle_inject_little < 0)
		idle_inject_little = 0;
	return count;
}

static ssize_t inject_big_show(struct kobject *kobj, struct kobj_attribute *attr,
			       char *buf)
{
	return sprintf(buf, "%d\n", idle_inject_big);
}

static ssize_t inject_big_store(struct kobject *kobj, struct kobj_attribute *attr,
				const char *buf, size_t count)
{
	int ret = kstrtoint(buf, 10, &idle_inject_big);
	if (ret)
		return ret;
	if (idle_inject_big > 100)
		idle_inject_big = 100;
	if (idle_inject_big < 0)
		idle_inject_big = 0;
	return count;
}

static struct kobj_attribute temp_high_attr =
	__ATTR(temp_high, 0644, temp_high_show, temp_high_store);
static struct kobj_attribute temp_low_attr =
	__ATTR(temp_low, 0644, temp_low_show, temp_low_store);
static struct kobj_attribute check_ms_attr =
	__ATTR(check_ms, 0644, check_ms_show, check_ms_store);
static struct kobj_attribute inject_little_attr =
	__ATTR(inject_little, 0644, inject_little_show, inject_little_store);
static struct kobj_attribute inject_big_attr =
	__ATTR(inject_big, 0644, inject_big_show, inject_big_store);

static struct attribute *idle_cooling_attrs[] = {
	&temp_high_attr.attr,
	&temp_low_attr.attr,
	&check_ms_attr.attr,
	&inject_little_attr.attr,
	&inject_big_attr.attr,
	&auto_control_attr.attr,
	&reset_defaults_attr.attr,
	&progressive_attr.attr,
	&screen_aware_attr.attr,
	&load_threshold_attr.attr,
	NULL,
};

static struct attribute_group idle_cooling_attr_group = {
	.attrs = idle_cooling_attrs,
};

static int idle_control_thread(void *data)
{
    int temp, ret;
    int check_ms;

    while (!kthread_should_stop()) {
        check_ms = idle_check_ms;
        if (auto_control_enabled && soc_zone) {
            ret = thermal_zone_get_temp(soc_zone, &temp);
            if (!ret) {
                int temp_factor = 0;      /* 0~1000 represents the ratio per mille, avoiding floating point */
                int load_factor = 1000;   /* Per mille */
                int screen_factor = 1000; /* Per mille */
                int little_percent, big_percent;

                /* ----- Temperature factor (asymmetic, per mille) ----- */
                if (progressive_control_enabled) {
                    if (temp >= idle_temp_high)
                        temp_factor = 1000;
                    else if (temp <= idle_temp_low)
                        temp_factor = 0;
                    else
                        temp_factor = (temp - idle_temp_low) * 1000 /
                                      (idle_temp_high - idle_temp_low);
                } else {
                    /* Non-asymmetrical: binary value */
                    temp_factor = (temp > idle_temp_high) ? 1000 : 0;
                    if (temp < idle_temp_low)
                        temp_factor = 0;
                }

                /* ----- Load factor (per mille) ----- */
                if (load_threshold < 100) {
                    int load = nr_running() * 100 / num_online_cpus();
                    if (load > load_threshold) {
                        load_factor = 1000 - (load - load_threshold) * 1000 /
                                      (100 - load_threshold);
                        if (load_factor < 0)
                            load_factor = 0;
                    } else {
                        load_factor = 1000;
                    }
                }

                /* ----- Screen factor (per mille) ----- */
                if (screen_aware_enabled && screen_is_on) {
                    screen_factor = 0;   /* Screen on -> No injection */
                } else {
                    screen_factor = 1000; /* Screen off or not enabled -> Injection allowed */
                }

                /* Calculate the final percentage (to the maximum) */
                little_percent = (idle_inject_little * temp_factor / 1000) *
                                 load_factor / 1000 *
                                 screen_factor / 1000;
                big_percent = (idle_inject_big * temp_factor / 1000) *
                              load_factor / 1000 *
                              screen_factor / 1000;

                /* Crop to 0~100 */
                little_percent = clamp(little_percent, 0, 100);
                big_percent = clamp(big_percent, 0, 100);

                /* Application */
                if (idle_cdev_little)
                    idle_cdev_little->ops->set_cur_state(idle_cdev_little,
                                                         little_percent);
                if (idle_cdev_big)
                    idle_cdev_big->ops->set_cur_state(idle_cdev_big,
                                                      big_percent);
            } else {
                pr_warn_once("Failed to read temperature: %d\n", ret);
            }
        }
        msleep_interruptible(check_ms);
    }
    return 0;
}

/**
 * calculate_big_core_threshold - Dynamically determine the frequency threshold
 *                                between big and little cores.
 *
 * Scans all possible CPUs, obtains their maximum frequencies, and sets
 * big_core_threshold to the average of the maximum and minimum frequencies.
 * This works for typical dual-cluster SoCs where big and little frequencies
 * are well separated. If only one frequency exists, falls back to 2.0 GHz.
 */
static void __init calculate_big_core_threshold(void)
{
    unsigned int freq, min_freq = UINT_MAX, max_freq = 0;
    int cpu;

    for_each_possible_cpu(cpu) {
        freq = cpufreq_quick_get_max(cpu);
        if (freq) {
            if (freq < min_freq)
                min_freq = freq;
            if (freq > max_freq)
                max_freq = freq;
        }
    }

    if (max_freq > min_freq) {
        big_core_threshold = (max_freq + min_freq) / 2;
        pr_info("Auto big-core frequency threshold: %u kHz (min=%u, max=%u)\n",
                big_core_threshold, min_freq, max_freq);
    } else {
        /**
		 * If no valid frequency can be obtained (e.g., all CPUs return 0), 
		 * or there is only one frequency available, use the default value of 2.0GHz. 
		 */
        big_core_threshold = 2000000;
        pr_warn("Failed to determine frequency threshold, using default %u kHz\n",
                big_core_threshold);
    }
}

static int __init cpuidle_cooling_late_init(void)
{
    struct cpuidle_device *dev;
    struct cpuidle_driver *drv;
    struct drv_node *entry, *tmp;
    int cpu, ret;
    bool already_registered;

	ret = fb_register_client(&fb_notifier);
	if (ret)
		pr_warn("Failed to register fb notifier, screen awareness disabled\n");

	/* Calculate the frequency threshold for the big-little core */
	calculate_big_core_threshold();

    /* 1. Create main sysfs directory FIRST */
    idle_cooling_kobj = kobject_create_and_add("idle_cooling", kernel_kobj);
    if (!idle_cooling_kobj) {
        pr_err("Failed to create idle_cooling kobject\n");
        return -ENOMEM;
    }
    if (sysfs_create_group(idle_cooling_kobj, &idle_cooling_attr_group)) {
        pr_err("Failed to create sysfs group\n");
        kobject_put(idle_cooling_kobj);
        return -ENOMEM;
    }

    /* 2. Now register cooling devices (they will create sub kobjects) */
    for_each_possible_cpu(cpu) {
        dev = per_cpu(cpuidle_devices, cpu);
        if (!dev)
            continue;
        drv = cpuidle_get_cpu_driver(dev);
        if (!drv)
            continue;

        already_registered = false;
        list_for_each_entry(tmp, &registered_drivers, node) {
            if (tmp->drv == drv) {
                already_registered = true;
                break;
            }
        }
        if (already_registered)
            continue;

        entry = kmalloc(sizeof(*entry), GFP_KERNEL);
        if (!entry)
            continue;
        entry->drv = drv;
        list_add(&entry->node, &registered_drivers);

        pr_info("Registering idle cooling for %*pbl\n",
            cpumask_pr_args(drv->cpumask));
        ret = __cpuidle_cooling_register(NULL, drv);
        if (ret)
            pr_err("Failed to register: %d\n", ret);
    }

    /* 3. Locate thermal zone and start control thread */
    soc_zone = thermal_zone_get_zone_by_name("soc_thermal");
    if (IS_ERR(soc_zone)) {
        pr_warn("soc_thermal zone not found, auto-control disabled\n");
        soc_zone = NULL;
        /* Continue */
    }

    if (idle_cdev_little || idle_cdev_big) {
        idle_control_task = kthread_run(idle_control_thread, NULL, "idle_control");
        if (IS_ERR(idle_control_task)) {
            pr_err("Failed to start idle control thread\n");
            idle_control_task = NULL;
        }
    } else {
        pr_warn("No idle cooling devices found, auto-control disabled\n");
    }

    return 0;
}
late_initcall(cpuidle_cooling_late_init);
