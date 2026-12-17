#include <linux/fs.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/kstrtox.h>
#include <linux/ktime.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/string.h>
#include <linux/time.h>
#include <linux/uaccess.h>

#define TSULAB_NAME	"tsulab"
#define TSULAB_VERSION	"2.0"

static unsigned int session_year = 2027;
static unsigned int session_month = 1;
static unsigned int session_day = 11;
module_param(session_year, uint, 0444);
module_param(session_month, uint, 0444);
module_param(session_day, uint, 0444);
MODULE_PARM_DESC(session_year, "year of the session start (default 2027)");
MODULE_PARM_DESC(session_month, "month of the session start, 1-12 (default 1)");
MODULE_PARM_DESC(session_day, "day of the session start (default 11)");

static struct proc_dir_entry *tsulab_entry;

static void format_duration(char *buf, size_t size, long long seconds)
{
	long long days, hours, minutes, rest;

	if (seconds < 0) {
		seconds = -seconds;
		days = seconds / 86400;
		hours = seconds % 86400 / 3600;
		minutes = seconds % 3600 / 60;
		rest = seconds % 60;
		scnprintf(buf, size, "%lld d %02lld:%02lld:%02lld ago",
			  days, hours, minutes, rest);
		return;
	}
	days = seconds / 86400;
	hours = seconds % 86400 / 3600;
	minutes = seconds % 3600 / 60;
	rest = seconds % 60;
	scnprintf(buf, size, "%lld d %02lld:%02lld:%02lld", days, hours,
		  minutes, rest);
}

static ssize_t tsulab_read(struct file *file, char __user *ubuf,
			   size_t count, loff_t *ppos)
{
	struct sysinfo info;
	time64_t now = ktime_get_real_seconds();
	time64_t start = mktime64(session_year, session_month, session_day,
				 0, 0, 0);
	long long until = (long long)(start - now);
	long long uptime = (long long)ktime_get_seconds();
	char left[64], up[64];
	char buf[512];
	int len;

	si_meminfo(&info);
	format_duration(left, sizeof(left), until);
	format_duration(up, sizeof(up), uptime);

	len = scnprintf(buf, sizeof(buf),
		       "name:           %s %s\n"
		       "uptime:         %lld s (%s)\n"
		       "memory:         free %llu MB of %llu MB\n"
		       "session start:  %04u-%02u-%02u 00:00:00\n"
		       "until session:  %lld s (%s)\n",
		       TSULAB_NAME, TSULAB_VERSION, uptime, up,
		       (unsigned long long)info.freeram * PAGE_SIZE >> 20,
		       (unsigned long long)info.totalram * PAGE_SIZE >> 20,
		       session_year, session_month, session_day, until, left);

	return simple_read_from_buffer(ubuf, count, ppos, buf, len);
}

static const struct proc_ops tsulab_proc_ops = {
	.proc_read = tsulab_read,
};

static int __init tsulab_init(void)
{
	tsulab_entry = proc_create(TSULAB_NAME, 0444, NULL, &tsulab_proc_ops);
	if (!tsulab_entry) {
		pr_err("%s: cannot create /proc/%s\n", TSULAB_NAME, TSULAB_NAME);
		return -ENOMEM;
	}

	pr_info("Welcome to the Tomsk State University\n");
	return 0;
}

static void __exit tsulab_exit(void)
{
	proc_remove(tsulab_entry);
	tsulab_entry = NULL;
	pr_info("Tomsk State University forever!\n");
}

module_init(tsulab_init);
module_exit(tsulab_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Asmanov L. P., group 932404");
MODULE_DESCRIPTION("TSU OS lab: /proc/tsulab with system parameters and time until session");
MODULE_VERSION(TSULAB_VERSION);
