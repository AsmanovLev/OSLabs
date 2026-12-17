#include <linux/delay.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/kstrtox.h>
#include <linux/list.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/random.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>

#define TSULAB_NAME		"tsulab"
#define TSULAB_MAX_WORKS	64
#define TSULAB_CMD_MAX		64
#define TSULAB_MIN_STAGE_MS	1000

struct tsulab_work {
	struct work_struct work;
	struct list_head node;
	unsigned int id;
	unsigned int stages;
	unsigned int completed;
	bool cancelled;
};

static struct workqueue_struct *tsulab_wq;
static struct proc_dir_entry *tsulab_entry;

static DEFINE_MUTEX(tsulab_lock);
static LIST_HEAD(tsulab_works);
static unsigned int tsulab_next_id;
static unsigned int tsulab_active;
static unsigned int tsulab_queued_total;
static unsigned int tsulab_completed_total;
static unsigned int tsulab_cancelled_total;
static bool tsulab_cancelling;

static unsigned int stage_ms = TSULAB_MIN_STAGE_MS;
module_param(stage_ms, uint, 0444);
MODULE_PARM_DESC(stage_ms,
		 "duration of one stage in ms, at least 1000 (default 1000)");

static unsigned int max_active = 2;
module_param(max_active, uint, 0444);
MODULE_PARM_DESC(max_active, "max works executed in parallel (default 2)");

static void tsulab_run_stage(struct tsulab_work *item, unsigned int stage,
			     unsigned int stages)
{
	pr_info("%s: work %u: stage %u/%u\n", TSULAB_NAME, item->id,
		stage + 1, stages);

	msleep(stage_ms);
}

static void tsulab_work_handler(struct work_struct *work)
{
	struct tsulab_work *item = container_of(work, struct tsulab_work, work);
	unsigned int id = item->id;
	unsigned int stages = item->stages;
	unsigned int completed;
	unsigned int stage;
	bool cancelled;

	pr_info("%s: work %u started (%u stages, %u ms each)\n",
		TSULAB_NAME, id, stages, stage_ms);

	for (stage = 0; stage < stages; stage++) {
		bool stop;

		mutex_lock(&tsulab_lock);
		stop = item->cancelled;
		mutex_unlock(&tsulab_lock);
		if (stop)
			break;

		tsulab_run_stage(item, stage, stages);

		mutex_lock(&tsulab_lock);
		item->completed = stage + 1;
		mutex_unlock(&tsulab_lock);
	}

	mutex_lock(&tsulab_lock);
	list_del(&item->node);
	tsulab_active--;
	completed = item->completed;
	cancelled = item->cancelled && completed < stages;
	if (cancelled)
		tsulab_cancelled_total++;
	else
		tsulab_completed_total++;
	mutex_unlock(&tsulab_lock);

	pr_info("%s: work %u finished (%u/%u stages%s)\n", TSULAB_NAME,
		id, completed, stages, cancelled ? ", cancelled" : "");

	kfree(item);
}

static int tsulab_queue_one(unsigned int stages)
{
	struct tsulab_work *item;
	bool queued = false;

	item = kmalloc(sizeof(*item), GFP_KERNEL);
	if (!item)
		return -ENOMEM;

	item->stages = stages;
	item->completed = 0;
	item->cancelled = false;
	INIT_WORK(&item->work, tsulab_work_handler);

	mutex_lock(&tsulab_lock);
	if (tsulab_cancelling) {
		mutex_unlock(&tsulab_lock);
		kfree(item);
		return -EBUSY;
	}
	if (tsulab_active >= TSULAB_MAX_WORKS) {
		mutex_unlock(&tsulab_lock);
		kfree(item);
		return -ENOSPC;
	}

	item->id = ++tsulab_next_id;
	list_add_tail(&item->node, &tsulab_works);
	tsulab_active++;
	tsulab_queued_total++;

	queued = queue_work(tsulab_wq, &item->work);
	if (!queued) {
		list_del(&item->node);
		tsulab_active--;
		tsulab_queued_total--;
	}
	mutex_unlock(&tsulab_lock);

	if (!queued) {
		kfree(item);
		return -EIO;
	}
	return 0;
}

static unsigned int tsulab_random_stages(void)
{
	return get_random_u32_below(4) + 2;
}

static int tsulab_start(unsigned int n)
{
	unsigned int i;
	int ret;

	if (n == 0 || n > TSULAB_MAX_WORKS)
		return -EINVAL;

	for (i = 0; i < n; i++) {
		ret = tsulab_queue_one(tsulab_random_stages());
		if (ret)
			return ret;
	}
	return 0;
}

static void tsulab_cancel(void)
{
	struct tsulab_work *item;

	mutex_lock(&tsulab_lock);
	tsulab_cancelling = true;
	list_for_each_entry(item, &tsulab_works, node)
		item->cancelled = true;
	mutex_unlock(&tsulab_lock);

	flush_workqueue(tsulab_wq);

	mutex_lock(&tsulab_lock);
	tsulab_cancelling = false;
	mutex_unlock(&tsulab_lock);
}

static void tsulab_dump(void)
{
	struct tsulab_work *item;

	mutex_lock(&tsulab_lock);
	pr_info("%s: queued=%u active=%u completed=%u cancelled=%u\n",
		TSULAB_NAME, tsulab_queued_total, tsulab_active,
		tsulab_completed_total, tsulab_cancelled_total);
	list_for_each_entry(item, &tsulab_works, node)
		pr_info("%s: work %u: %u/%u stages%s\n", TSULAB_NAME,
			item->id, item->completed, item->stages,
			item->cancelled ? " (cancelling)" : "");
	mutex_unlock(&tsulab_lock);
}

static ssize_t tsulab_read(struct file *file, char __user *ubuf,
			   size_t count, loff_t *ppos)
{
	struct tsulab_work *item;
	char *buf;
	size_t len = 0;
	ssize_t ret;

	buf = kmalloc(PAGE_SIZE, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	mutex_lock(&tsulab_lock);
	len += scnprintf(buf + len, PAGE_SIZE - len,
			 "workqueue: %s\n"
			 "stage: %u ms, max_active: %u\n"
			 "queued: %u, active: %u, completed: %u, cancelled: %u\n"
			 "works:\n",
			 TSULAB_NAME, stage_ms, max_active,
			 tsulab_queued_total, tsulab_active,
			 tsulab_completed_total, tsulab_cancelled_total);
	list_for_each_entry(item, &tsulab_works, node) {
		if (PAGE_SIZE - len < 64) {
			len += scnprintf(buf + len, PAGE_SIZE - len,
					 "  ... (truncated)\n");
			break;
		}
		len += scnprintf(buf + len, PAGE_SIZE - len,
				 "  id=%u %u/%u stages%s\n",
				 item->id, item->completed, item->stages,
				 item->cancelled ? " (cancelling)" : "");
	}
	mutex_unlock(&tsulab_lock);

	ret = simple_read_from_buffer(ubuf, count, ppos, buf, len);
	kfree(buf);
	return ret;
}

static ssize_t tsulab_write(struct file *file, const char __user *ubuf,
			    size_t count, loff_t *ppos)
{
	char buf[TSULAB_CMD_MAX];
	char *cmd;
	int ret;

	if (count == 0)
		return 0;
	if (count >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, count))
		return -EFAULT;
	buf[count] = '\0';
	cmd = strim(buf);

	if (!strcmp(cmd, "cancel")) {
		tsulab_cancel();
	} else if (!strcmp(cmd, "list")) {
		tsulab_dump();
	} else if (!strncmp(cmd, "start", 5)) {
		unsigned int n;

		if (kstrtouint(strim(cmd + 5), 0, &n))
			return -EINVAL;
		ret = tsulab_start(n);
		if (ret)
			return ret;
	} else {
		return -EINVAL;
	}

	return count;
}

static const struct proc_ops tsulab_proc_ops = {
	.proc_read = tsulab_read,
	.proc_write = tsulab_write,
};

static int __init tsulab_init(void)
{
	unsigned int works;
	int ret;

	if (stage_ms < TSULAB_MIN_STAGE_MS) {
		pr_warn("%s: stage_ms=%u < %u, using %u ms\n", TSULAB_NAME,
			stage_ms, TSULAB_MIN_STAGE_MS, TSULAB_MIN_STAGE_MS);
		stage_ms = TSULAB_MIN_STAGE_MS;
	}
	if (!max_active)
		max_active = 1;

	tsulab_wq = alloc_workqueue("%s", WQ_UNBOUND, max_active, TSULAB_NAME);
	if (!tsulab_wq) {
		pr_err("%s: cannot allocate workqueue\n", TSULAB_NAME);
		return -ENOMEM;
	}

	tsulab_entry = proc_create(TSULAB_NAME, 0644, NULL, &tsulab_proc_ops);
	if (!tsulab_entry) {
		pr_err("%s: cannot create /proc/%s\n", TSULAB_NAME, TSULAB_NAME);
		destroy_workqueue(tsulab_wq);
		return -ENOMEM;
	}

	works = get_random_u32_below(3) + 3;
	ret = tsulab_start(works);
	if (ret) {
		pr_err("%s: cannot queue initial works: %d\n", TSULAB_NAME, ret);
		proc_remove(tsulab_entry);
		tsulab_entry = NULL;
		destroy_workqueue(tsulab_wq);
		return ret;
	}

	pr_info("%s: loaded, /proc/%s created, %u works queued\n", TSULAB_NAME,
		TSULAB_NAME, works);
	return 0;
}

static void __exit tsulab_exit(void)
{
	struct tsulab_work *item, *tmp;
	unsigned int remaining;

	proc_remove(tsulab_entry);
	tsulab_entry = NULL;

	mutex_lock(&tsulab_lock);
	tsulab_cancelling = true;
	list_for_each_entry(item, &tsulab_works, node)
		item->cancelled = true;
	mutex_unlock(&tsulab_lock);

	flush_workqueue(tsulab_wq);
	destroy_workqueue(tsulab_wq);

	mutex_lock(&tsulab_lock);
	remaining = 0;
	list_for_each_entry(item, &tsulab_works, node)
		remaining++;
	WARN_ON(remaining != 0);
	list_for_each_entry_safe(item, tmp, &tsulab_works, node) {
		list_del(&item->node);
		kfree(item);
	}
	mutex_unlock(&tsulab_lock);

	pr_info("%s: unloaded: all works done, completed=%u cancelled=%u remaining=%u\n",
		TSULAB_NAME, tsulab_completed_total, tsulab_cancelled_total,
		remaining);
}

module_init(tsulab_init);
module_exit(tsulab_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Asmanov L. P., group 932404");
MODULE_DESCRIPTION("TSU OS lab: long works in a custom workqueue via /proc/tsulab");
