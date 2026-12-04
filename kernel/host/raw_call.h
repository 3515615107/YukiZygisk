/* SPDX-License-Identifier: Apache-2.0 OR GPL-2.0 */
/*
 * YukiZygisk - raw indirect calls for kallsyms-resolved kernel symbols.
 *
 * The 4.19 Android kernel uses LLVM CFI with per-page shadow entries that
 * only cover functions whose address is taken in vmlinux. Private SELinux
 * helpers are never address-taken there, so an instrumented callback from
 * this module always fails the CFI check. Keep those calls behind a raw
 * `blr` so the compiler cannot insert a CFI slowpath.
 *
 * License: Author's work under Apache-2.0; when used as a kernel module
 * (or linked with the Linux kernel), GPL-2.0 applies for kernel compatibility.
 *
 * Author: Rouyashiki Developers
 */
#ifndef _YUKIZYGISK_HOST_RAW_CALL_H
#define _YUKIZYGISK_HOST_RAW_CALL_H

#include <linux/compiler.h>
#include <linux/types.h>

#define YZ_RAW_CLOBBER_HIGH                                                    \
	"x9", "x10", "x11", "x12", "x13", "x14", "x15", "x17", "x30", "cc",    \
		"memory"

static __always_inline unsigned long yz_raw_call0(unsigned long fn)
{
	register unsigned long x0 asm("x0");
	register unsigned long x16 asm("x16") = fn;

	asm volatile("blr x16"
		     : "=r"(x0), "+r"(x16)
		     :
		     : "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8",
		       YZ_RAW_CLOBBER_HIGH);
	return x0;
}

static __always_inline unsigned long yz_raw_call1(unsigned long fn,
						  unsigned long a0)
{
	register unsigned long x0 asm("x0") = a0;
	register unsigned long x16 asm("x16") = fn;

	asm volatile("blr x16"
		     : "+r"(x0), "+r"(x16)
		     :
		     : "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8",
		       YZ_RAW_CLOBBER_HIGH);
	return x0;
}

static __always_inline unsigned long yz_raw_call2(unsigned long fn,
						  unsigned long a0,
						  unsigned long a1)
{
	register unsigned long x0 asm("x0") = a0;
	register unsigned long x1 asm("x1") = a1;
	register unsigned long x16 asm("x16") = fn;

	asm volatile("blr x16"
		     : "+r"(x0), "+r"(x1), "+r"(x16)
		     :
		     : "x2", "x3", "x4", "x5", "x6", "x7", "x8",
		       YZ_RAW_CLOBBER_HIGH);
	return x0;
}

static __always_inline unsigned long yz_raw_call3(unsigned long fn,
						  unsigned long a0,
						  unsigned long a1,
						  unsigned long a2)
{
	register unsigned long x0 asm("x0") = a0;
	register unsigned long x1 asm("x1") = a1;
	register unsigned long x2 asm("x2") = a2;
	register unsigned long x16 asm("x16") = fn;

	asm volatile("blr x16"
		     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x16)
		     :
		     : "x3", "x4", "x5", "x6", "x7", "x8",
		       YZ_RAW_CLOBBER_HIGH);
	return x0;
}

static __always_inline unsigned long yz_raw_call4(unsigned long fn,
						  unsigned long a0,
						  unsigned long a1,
						  unsigned long a2,
						  unsigned long a3)
{
	register unsigned long x0 asm("x0") = a0;
	register unsigned long x1 asm("x1") = a1;
	register unsigned long x2 asm("x2") = a2;
	register unsigned long x3 asm("x3") = a3;
	register unsigned long x16 asm("x16") = fn;

	asm volatile("blr x16"
		     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x16)
		     :
		     : "x4", "x5", "x6", "x7", "x8", YZ_RAW_CLOBBER_HIGH);
	return x0;
}

static __always_inline unsigned long yz_raw_call5(unsigned long fn,
						  unsigned long a0,
						  unsigned long a1,
						  unsigned long a2,
						  unsigned long a3,
						  unsigned long a4)
{
	register unsigned long x0 asm("x0") = a0;
	register unsigned long x1 asm("x1") = a1;
	register unsigned long x2 asm("x2") = a2;
	register unsigned long x3 asm("x3") = a3;
	register unsigned long x4 asm("x4") = a4;
	register unsigned long x16 asm("x16") = fn;

	asm volatile("blr x16"
		     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4),
		       "+r"(x16)
		     :
		     : "x5", "x6", "x7", "x8", YZ_RAW_CLOBBER_HIGH);
	return x0;
}

#endif /* _YUKIZYGISK_HOST_RAW_CALL_H */
