// SPDX-License-Identifier: GPL-2.0-only
/* Lab-only timeout independent of Android init, SELinux and USB enumeration. */
#include <linux/init.h>
#include <linux/reboot.h>
#include <linux/sched/signal.h>
#include <linux/workqueue.h>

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
	pr_notice("munch trial: read-only SCSI disks, 95 second deadline\n");
	schedule_delayed_work(&munch_timeout, 95 * HZ);
	schedule_delayed_work(&munch_status, 5 * HZ);
	return 0;
}
late_initcall(munch_trial_init);
