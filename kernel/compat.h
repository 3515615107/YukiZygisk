/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * YukiZygisk - Linux 4.19 compatibility shims.
 */
#ifndef _YUKIZYGISK_COMPAT_H
#define _YUKIZYGISK_COMPAT_H

#include <linux/version.h>
#include <linux/types.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 8, 0)
#include <linux/task_work.h>
typedef enum task_work_notify_mode yz_task_work_notify_mode;
#else
typedef bool yz_task_work_notify_mode;
#ifndef TWA_RESUME
#define TWA_RESUME true
#endif
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 5, 0)
/* 4.19 names the ns-resolution process start time start_time. */
#define start_boottime start_time
#endif

/* Symbol namespaces were introduced after 4.19. */
#ifndef MODULE_IMPORT_NS
#define MODULE_IMPORT_NS(ns)
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 10, 0)
/* 4.19 still exposes kzfree() for zeroing frees. */
#define kfree_sensitive(p) kzfree(p)
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 0, 0)
/* 4.19 arm64 names block mappings with *_sect() instead of *_leaf(). */
#define p4d_leaf(p4d) (false)
#define pud_leaf(pud) pud_sect(pud)
#define pmd_leaf(pmd) pmd_sect(pmd)
#endif

#endif /* _YUKIZYGISK_COMPAT_H */
