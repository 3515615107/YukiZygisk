/* SPDX-License-Identifier: Apache-2.0 OR GPL-2.0 */
/*
 * YukiZygisk - App process lifecycle and specialization events.
 *
 * License: Author's work under Apache-2.0; when used as a kernel module
 * (or linked with the Linux kernel), GPL-2.0 applies for kernel compatibility.
 *
 * Author: Rouyashiki Developers
 */

#include <linux/cred.h>
#include <linux/errno.h>
#include <linux/hashtable.h>
#include <linux/rcupdate.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/tracepoint.h>
#include <linux/types.h>
#include <linux/uidgid.h>
#include <linux/workqueue.h>

#include <trace/events/sched.h>

#include "host/host.h"
#include "host/policy.h"
#include "internal.h"
#include "klog.h" // IWYU pragma: keep

enum yz_lifecycle_state {
	YZ_LIFECYCLE_FORKED, /* born from zygote; identity not yet known */
	YZ_LIFECYCLE_SPECIALIZED, /* dropped to its app uid */
	YZ_LIFECYCLE_EXITED,
};

struct yz_lifecycle_child {
	struct hlist_node pid_node;
	pid_t pid; /* tgid of the app process; 0 == free slot */
	uid_t uid;
	u64 start_boottime;
	enum yz_lifecycle_state state;
};

/* Holds only live app processes; the free probe reclaims slots. */
#define YZ_LIFECYCLE_MAX_CHILDREN 512
static struct yz_lifecycle_child
    yz_lifecycle_children[YZ_LIFECYCLE_MAX_CHILDREN];
static DEFINE_SPINLOCK(yz_lifecycle_lock);
static DEFINE_HASHTABLE(yz_lifecycle_pids, 9);
/* SID of the live zygote process, learned without touching policy locks. */
static u32 yz_lifecycle_zygote_sid;
static struct tracepoint *yz_lifecycle_trace_fork_tp;
static struct tracepoint *yz_lifecycle_trace_free_tp;

static void yz_lifecycle_reset(void)
{
	unsigned long flags;

	spin_lock_irqsave(&yz_lifecycle_lock, flags);
	memset(yz_lifecycle_children, 0, sizeof(yz_lifecycle_children));
	hash_init(yz_lifecycle_pids);
	spin_unlock_irqrestore(&yz_lifecycle_lock, flags);
}

/* yz_lifecycle_lock must be held. */
static int yz_lifecycle_slot_of(pid_t pid)
{
	struct yz_lifecycle_child *child;
	int i;

	if (!pid) {
		for (i = 0; i < YZ_LIFECYCLE_MAX_CHILDREN; i++)
			if (!yz_lifecycle_children[i].pid)
				return i;
		return -1;
	}
	hash_for_each_possible(yz_lifecycle_pids, child, pid_node, pid)
	{
		if (child->pid == pid)
			return child - yz_lifecycle_children;
	}
	return -1;
}

static void yz_lifecycle_track(struct task_struct *task)
{
	pid_t pid = task->tgid;
	unsigned long flags;
	int i;

	spin_lock_irqsave(&yz_lifecycle_lock, flags);
	i = yz_lifecycle_slot_of(pid);
	if (i < 0)
		i = yz_lifecycle_slot_of(0);
	if (i >= 0 &&
	    (!yz_lifecycle_children[i].pid ||
	     yz_lifecycle_children[i].start_boottime != task->start_boottime)) {
		hash_del(&yz_lifecycle_children[i].pid_node);
		yz_lifecycle_children[i].pid = pid;
		yz_lifecycle_children[i].uid = (uid_t)-1;
		yz_lifecycle_children[i].start_boottime = task->start_boottime;
		yz_lifecycle_children[i].state = YZ_LIFECYCLE_FORKED;
		hash_add(yz_lifecycle_pids, &yz_lifecycle_children[i].pid_node,
			 pid);
	}
	spin_unlock_irqrestore(&yz_lifecycle_lock, flags);
}

void yz_lifecycle_on_exit(struct task_struct *task)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&yz_lifecycle_lock, flags);
	i = yz_lifecycle_slot_of(task->tgid);
	if (i >= 0 && yz_lifecycle_children[i].start_boottime ==
			  READ_ONCE(task->group_leader->start_boottime))
		yz_lifecycle_children[i].state = YZ_LIFECYCLE_EXITED;
	spin_unlock_irqrestore(&yz_lifecycle_lock, flags);
	yz_fd_handoff_release(task);
	yz_host_mount_release_task(task);
}

struct yz_lifecycle_tracepoint_lookup {
	const char *name;
	struct tracepoint *tp;
};

static void yz_lifecycle_tracepoint_find(struct tracepoint *tp, void *priv)
{
	struct yz_lifecycle_tracepoint_lookup *lookup = priv;

	if (!lookup->tp && tp->name && !strcmp(tp->name, lookup->name))
		lookup->tp = tp;
}

static struct tracepoint *yz_lifecycle_lookup_tracepoint(const char *name)
{
	struct yz_lifecycle_tracepoint_lookup lookup = {
	    .name = name,
	};

	for_each_kernel_tracepoint(yz_lifecycle_tracepoint_find, &lookup);
	return lookup.tp;
}

static int yz_lifecycle_register_tracepoint(struct tracepoint **slot,
					    const char *name, void *probe)
{
	struct tracepoint *tp;
	int ret;

	if (*slot)
		return -EALREADY;

	tp = yz_lifecycle_lookup_tracepoint(name);
	if (!tp)
		return -ENOENT;

	ret = tracepoint_probe_register(tp, probe, NULL);
	if (ret)
		return ret;

	*slot = tp;
	return 0;
}

static void yz_lifecycle_unregister_tracepoint(struct tracepoint **slot,
					       void *probe)
{
	if (!*slot)
		return;

	tracepoint_probe_unregister(*slot, probe, NULL);
	*slot = NULL;
}

#ifdef CONFIG_TRACEPOINTS

static bool yz_lifecycle_zygote_comm(struct task_struct *task)
{
	return !strcmp(task->comm, "zygote") ||
	       !strcmp(task->comm, "zygote64");
}

/* Capture the SID of the running zygote in process context, before the
 * fork tracepoint needs it. The zygote's main thread is named "main", so
 * identify it by its SELinux type here (process context) and cache the SID
 * that the fork path can compare without taking policy_rwlock. */
static void yz_lifecycle_discover_zygote_sid(void)
{
	struct task_struct *task;
	u32 sid = 0, cached;

	rcu_read_lock();
	for_each_process (task) {
		const struct cred *cred = __task_cred(task);

		if (cred->uid.val != 0 ||
		    !yz_host_policy_cred_has_type(cred, "zygote"))
			continue;
		sid = yz_host_policy_cred_sid(cred);
		if (sid)
			break;
	}
	rcu_read_unlock();

	cached = READ_ONCE(yz_lifecycle_zygote_sid);
	if (sid && sid != cached) {
		WRITE_ONCE(yz_lifecycle_zygote_sid, sid);
		pr_info("yukizygisk: lifecycle: zygote sid=%u\n", sid);
	}
}

static void yz_lifecycle_refresh_sid_work_fn(struct work_struct *work)
{
	(void)work;
	yz_lifecycle_discover_zygote_sid();
}

static DECLARE_WORK(yz_lifecycle_refresh_sid_work,
		    yz_lifecycle_refresh_sid_work_fn);

void yz_lifecycle_policy_changed(void)
{
	if (READ_ONCE(yz_lifecycle_trace_fork_tp))
		schedule_work(&yz_lifecycle_refresh_sid_work);
}

static void yz_lifecycle_on_fork(void *data, struct task_struct *parent,
				 struct task_struct *child)
{
	const struct cred *cred;
	u32 parent_sid, zygote_sid;
	bool from_zygote;

	(void)data;

	/* thread-group leaders only -- skip the zygote's own worker threads */
	if (child->pid != child->tgid)
		return;

	/*
	 * 4.19 keeps the SELinux policy behind policy_rwlock. Taking that
	 * lock from the fork tracepoint (preemption disabled) can deadlock
	 * against a policy writer. Compare the parent's SID with the live
	 * zygote's SID instead; both are plain cred reads. The zygote's
	 * command name refreshes the cache after a policy reload.
	 */
	rcu_read_lock();
	cred = __task_cred(parent);
	parent_sid = yz_host_policy_cred_sid(cred);
	if (cred->uid.val == 0 && yz_lifecycle_zygote_comm(parent)) {
		if (parent_sid &&
		    parent_sid != READ_ONCE(yz_lifecycle_zygote_sid))
			WRITE_ONCE(yz_lifecycle_zygote_sid, parent_sid);
		from_zygote = true;
	} else {
		zygote_sid = READ_ONCE(yz_lifecycle_zygote_sid);
		from_zygote = parent_sid && zygote_sid &&
			      parent_sid == zygote_sid;
	}
	rcu_read_unlock();
	if (!from_zygote)
		return;

	yz_lifecycle_track(child);
	pr_info(
	    "yukizygisk: lifecycle: [fork] app pid=%d born from zygote %d\n",
	    child->pid, parent->pid);
}

static void yz_lifecycle_on_free(void *data, struct task_struct *p)
{
	unsigned long flags;
	bool tracked = false;
	uid_t uid = 0;
	int i;

	(void)data;

	if (p->pid != p->tgid)
		return;

	spin_lock_irqsave(&yz_lifecycle_lock, flags);
	i = yz_lifecycle_slot_of(p->pid);
	if (i >= 0 && yz_lifecycle_children[i].start_boottime ==
			  READ_ONCE(p->start_boottime)) {
		tracked = true;
		uid = yz_lifecycle_children[i].uid;
		hash_del(&yz_lifecycle_children[i].pid_node);
		yz_lifecycle_children[i].pid = 0;
	}
	spin_unlock_irqrestore(&yz_lifecycle_lock, flags);

	if (tracked) {
		pr_info("yukizygisk: lifecycle: [gone] app pid=%d uid=%u\n",
			p->pid, uid);
		yz_fd_handoff_release(p);
		yz_host_mount_release_task(p);
	}
}

void yz_lifecycle_init(void)
{
	int ret = yz_lifecycle_register_tracepoint(
	    &yz_lifecycle_trace_fork_tp, "sched_process_fork",
	    (void *)yz_lifecycle_on_fork);

	if (ret) {
		pr_err(
		    "yukizygisk: lifecycle: register fork probe failed: %d\n",
		    ret);
		return;
	}

	ret = yz_lifecycle_register_tracepoint(&yz_lifecycle_trace_free_tp,
					       "sched_process_free",
					       (void *)yz_lifecycle_on_free);
	if (ret) {
		pr_err(
		    "yukizygisk: lifecycle: register free probe failed: %d\n",
		    ret);
		yz_lifecycle_unregister_tracepoint(
		    &yz_lifecycle_trace_fork_tp, (void *)yz_lifecycle_on_fork);
		tracepoint_synchronize_unregister();
		return;
	}

	yz_lifecycle_discover_zygote_sid();
	pr_info("yukizygisk: lifecycle: lifecycle state machine armed\n");
}

void yz_lifecycle_exit(void)
{
	cancel_work_sync(&yz_lifecycle_refresh_sid_work);
	yz_lifecycle_unregister_tracepoint(&yz_lifecycle_trace_fork_tp,
					   (void *)yz_lifecycle_on_fork);
	yz_lifecycle_unregister_tracepoint(&yz_lifecycle_trace_free_tp,
					   (void *)yz_lifecycle_on_free);
	tracepoint_synchronize_unregister();
	yz_lifecycle_reset();
	yz_fd_handoff_cancel_all();
}

#else /* !CONFIG_TRACEPOINTS */

void yz_lifecycle_init(void)
{
	pr_warn("yukizygisk: lifecycle: CONFIG_TRACEPOINTS off; lifecycle "
		"monitor disabled\n");
}

void yz_lifecycle_exit(void)
{
	yz_lifecycle_reset();
	yz_fd_handoff_cancel_all();
}

void yz_lifecycle_policy_changed(void)
{
}

#endif /* CONFIG_TRACEPOINTS */

/* current == the specializing child; dropping to an app uid reveals its
 * identity -- the injection decision point. */
void yz_lifecycle_on_setresuid(uid_t old_uid, uid_t new_uid)
{
	unsigned long flags;
	pid_t pid = current->pid;
	int i;

	(void)old_uid;

	if (new_uid < 10000) /* app uids only */
		return;

	/* Isolated processes (appId 90000-99999) live in a tightly confined
	 * sandbox the core already tears itself out of in-process. The kernel
	 * must not specialize them or broker fds into them -- that domain is
	 * expected to stay pristine, and any kernel-side residue there is
	 * observable from inside the sandbox. */
	if (new_uid % 100000 >= 90000)
		return;

	spin_lock_irqsave(&yz_lifecycle_lock, flags);
	i = yz_lifecycle_slot_of(pid);
	if (i >= 0 && yz_lifecycle_children[i].state == YZ_LIFECYCLE_FORKED &&
	    yz_lifecycle_children[i].start_boottime ==
		current->start_boottime) {
		yz_lifecycle_children[i].uid = new_uid;
		yz_lifecycle_children[i].state = YZ_LIFECYCLE_SPECIALIZED;
	}
	spin_unlock_irqrestore(&yz_lifecycle_lock, flags);
}
