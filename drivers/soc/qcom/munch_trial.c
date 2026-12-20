// SPDX-License-Identifier: GPL-2.0-only
/* Read-only Android trial. The optional deadline is independent of userspace. */
#include <linux/init.h>
#include <linux/moduleparam.h>
#include <linux/reboot.h>
#include <linux/sched/signal.h>
#include <linux/workqueue.h>

#define MUNCH_DEFAULT_TIMEOUT 95

static unsigned int timeout_sec __ro_after_init = MUNCH_DEFAULT_TIMEOUT;
module_param(timeout_sec, uint, 0);
MODULE_PARM_DESC(timeout_sec, "Seconds to bootloader restart (0 disables, default 95)");

static unsigned long report_end;
static void munch_report(struct work_struct *work);
static DECLARE_DELAYED_WORK(munch_status, munch_report);

static void munch_report(struct work_struct *work)
{
	struct task_struct *p;
	char line[512];
	int n = 0;

	rcu_read_lock();
	for_each_process(p) {
		if (p->flags & PF_KTHREAD)
			continue;
		n += scnprintf(line + n, sizeof(line) - n, " %d:%s", p->pid, p->comm);
		if (n > sizeof(line) - 32) {
			pr_info("munch trial:%s\n", line);
			n = 0;
		}
	}
	rcu_read_unlock();
	if (n)
		pr_info("munch trial:%s\n", line);
	if (time_before(jiffies, report_end))
		schedule_delayed_work(&munch_status, 10 * HZ);
}

static void munch_return(struct work_struct *work)
{
	pr_notice("munch trial: timeout, returning to fastboot\n");
	kernel_restart("bootloader");
}
static DECLARE_DELAYED_WORK(munch_timeout, munch_return);

static int __init munch_trial_init(void)
{
	if (timeout_sec > 3600) {
		pr_warn("munch trial: invalid timeout, using default\n");
		timeout_sec = MUNCH_DEFAULT_TIMEOUT;
	}
	if (timeout_sec) {
		pr_notice("munch trial: read-only SCSI disks, %u second deadline\n",
			  timeout_sec);
		schedule_delayed_work(&munch_timeout, timeout_sec * HZ);
	} else {
		pr_notice("munch trial: read-only SCSI disks, no restart timer\n");
	}
	/* Bound the diagnostic task inventory even on an untimed boot. */
	report_end = jiffies + (timeout_sec ?: 600) * HZ;
	schedule_delayed_work(&munch_status, 5 * HZ);
	return 0;
}
late_initcall(munch_trial_init);
