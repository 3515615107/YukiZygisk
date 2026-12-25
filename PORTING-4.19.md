# YukiZygisk on Linux 4.19 (OnePlus 8T, LineageOS Android 17)

Status: **working on the target device.** The module boots, loads the external
LKM, starts the authenticated daemon, and injects the installed Zygisk modules
(LSPosed, HMA-OSS, Lineage Hide). The kernel image is unchanged.

## Target

- Device: OnePlus 8T (KB2000), arm64, 4 KiB pages, 39-bit VA
  (`CONFIG_PGTABLE_LEVELS=3`).
- Kernel: `4.19.325-cip137-st21-perf-g9a15643e7397`.
- Kernel features: LLVM LTO + `CONFIG_CFI_CLANG`, `CONFIG_KALLSYMS_ALL=y`,
  legacy SELinux (`selinux_state.ss`, `policy_rwlock`).
- Userspace: LineageOS Android 17/API 37, KernelSU 4.2.0-rc3 + SUSFS.
- KMI ID `10`, label **`android17-4.19`**. The label is only a
  build/installer selector for this custom 4.19 target, not the Android
  userspace version. Upstream uses IDs 8 and 9 for `android17-6.18-kg5` and
  `android17-6.18-kg6`, so the 4.19 target is appended after them.

## Porting notes

The project targets Android 5.10+ kernels. The following 4.19-specific work is
in this tree:

1. **Legacy SELinux backend** (`kernel/host/policy.c`): uses
   `selinux_state.ss`, `policydb`/`sidtab`, flex arrays, `hashtab_search`, and
   full policy copy/swap under `policy_rwlock`. The 5.10+ RCU policy view is
   emulated for the rest of the code.

2. **CFI-safe calls to private SELinux functions** (`kernel/host/raw_call.h`):
   the 4.19 Android kernel uses LLVM CFI with a per-page shadow that only
   contains functions whose addresses are taken in vmlinux. Private helpers
   such as `sidtab_search`, `hashtab_search`, `policydb_*`, and `avtab_*` are
   never address-taken there, so a normal function-pointer call from an LKM
   panics with `CFI failure`. Calls resolved through kallsyms now use a raw
   `blr` wrapper. The module itself remains CFI-instrumented (its `__cfi_check`
   is required for module init and kernel callbacks); CFI is not disabled
   globally.

3. **Fork tracepoint must not take `policy_rwlock`**: 4.19 SELinux protects its
   policy with an rwlock. Calling `yz_host_is_zygote()` from
   `sched_process_fork` (preemption disabled) can spin/deadlock against a
   policy writer. The lifecycle code now discovers the live zygote SID in
   process context by SELinux type, caches it, and compares the parent's SID
   in the tracepoint with a plain credential read. The cache is refreshed by
   the policy-change notifier. A command-name/root check remains as a fallback
   and for the first fork. The zygote main thread is named `main`, so relying
   on `comm` alone is not sufficient.

4. **LSM text patching on 3-level arm64** (`kernel/host/patch_text.c`): the
   kernel image uses section (block) mappings. The page-table walk now checks
   `pmd_sect`/`pud_sect` before treating the entry as bad. This fixes the
   `file_mprotect` and `bprm_committed_creds` hook patches. The hooks are
   required for exec-time injection.

5. **Fixed-policy storage**: upstream now stores the policy boot record in a
   root-only directory under `/data/adb/yukizygisk/policy` and binds it to the
   current boot ID, instead of writing to `/dev`. The earlier `/dev` parent
   exception is therefore no longer needed; both kernel and userspace use the
   upstream location and record format.

6. **KMI label and ID**: `android17-4.19` is appended after the upstream
   `android17-6.18-kg5` (ID 8) and `android17-6.18-kg6` (ID 9) targets, so its
   KMI ID is now `10`. Keep `build.sh`, `tools/viola.py`,
   `shared/viola/viola.c`, `module/common.sh`, and package names in sync.

7. **Debug controls**: `init_stage_mask`, `debug_minimal`, and the `skip_*`
   module parameters were added while isolating the boot failure. Their
   defaults (all stages enabled, no skips) preserve production behavior.

## Build

The repository also provides `.github/workflows/build-4.19.yml`, which builds
the exact `android_kernel_oneplus_sm8250@a961d4df4774` kernel tree with
`clang-r596125`, compiles `android17-4.19` (KMI ID 10), packages the module
with the P-521 development certificate, and publishes a GitHub pre-release.

The manual environment used for the original package:

```sh
export VIOLA_PYTHON=/root/yukizygisk-venv/bin/python
export ANDROID_NDK=/root/android-ndk-r30
export GNUPGHOME=/root/yukizygisk-gnupg
# Development certificate in dev-public.asc is ECDSA P-521 + SHA512:
#   primary fingerprint: 5A882C086F8BFCAD8F6B0B97189403B2C80D0B6E
#   signing subkey:      09D5118511197201E9E10359B1B55FA38F1F0DF2
# Import the matching dev secret key into GNUPGHOME before signing.
DEV_KEY=09D5118511197201E9E10359B1B55FA38F1F0DF2
DEV_PUB=/root/YukiZygisk/dev-public.asc
```

Generate the dev Viola context and the userspace launcher:

```sh
./build.sh prepare --kmi android17-4.19 --android-platform android-37 \
  --viola-profile dev --viola-key "$DEV_KEY" --viola-public-key "$DEV_PUB"
./build.sh viola --kmi android17-4.19 --android-platform android-37 \
  --viola-profile dev --viola-key "$DEV_KEY" --viola-public-key "$DEV_PUB"
```

Build the 4.19 LKM against the device kernel out tree:

```sh
export PATH=/root/clang-r596125/bin:$PATH
make -C /root/android_kernel_oneplus_sm8250 \
  O=/root/android_kernel_oneplus_sm8250/out \
  M=/root/YukiZygisk/kernel ARCH=arm64 LLVM=1 LLVM_IAS=1 \
  CROSS_COMPILE=aarch64-linux-gnu- VIOLA_KMI_ID=10 modules

mkdir -p build/out/lkm
cp kernel/yukizygisk.ko build/out/lkm/android17-4.19_yukizygisk.ko
```

Build the daemon, ctl, and payloads, then package (reusing the staged LKM and
the launcher whose loader digest must match the LKM's embedded digest):

```sh
./build.sh daemon   --kmi android17-4.19 --android-platform android-37 ...
./build.sh ctl      --kmi android17-4.19 --android-platform android-37 ...
./build.sh payloads --kmi android17-4.19 --android-platform android-37 ...
./build.sh package  --kmi android17-4.19 --android-platform android-37 \
  --skip-kernel --skip-viola --skip-daemon --skip-ctl --skip-payloads ...
```

## Validation

Booted with the module enabled (no `disable` marker):

- `lsmod` shows `yukizygisk`.
- `yzctl status` reports:
  - Kernel control: available
  - ABI: arm64-v8a + armeabi-v7a
  - Root implementation: kernelsu
  - Safe mode: inactive
  - Injected records: 3
  - Zygotes: 2
  - Zygisk modules: 3
  - Native modules: 3
- The daemon log shows the zygote core loading LSPosed, HMA-OSS, and Lineage
  Hide, installing inline hooks, restoring the load policy, and injecting app
  processes (`injection=injected`).
- LSM hooks report `patched file_mprotect` and `patched bprm_committed_creds`.
- No `CFI failure`, kernel panic, or power-off during boot.

The device lacks `/system_ext/bin/tango_translator`, so the optional Tango
32-bit translator hook logs `unavailable err=-14`. Normal arm64 and arm32
Zygisk injection works without it.

## Historical port artifacts

Before merging the current upstream branch, the original v0.5.0 port produced:

- Package: `build/out/YukiZygisk-v0.5.0-10001-dev-android17-4.19-arm64-v8a.zip`
  (SHA-256 `2af433d31ac582ac7dc33c644a04366b6a87cd618f88707b614dcbaa0bbb90ef`).
- Staged LKM: `build/out/lkm/android17-4.19_yukizygisk.ko`
  (SHA-256 `bbcb35c6edf823cc9b6f18f2afd600211edbc7acc8380e4060458df481ebac40`).

Those binaries use the pre-merge KMI ID 9 and the old Viola protocol, so they
are not compatible with the current tree. The current build target is KMI ID
10 and `dev-public.asc` has been replaced with the P-521 development
certificate; rebuild and sign packages against this configuration.

## Recovery

The module is a normal KernelSU module. To disable it without booting Android
fully:

```sh
mkdir -p /data/adb/modules/yukizygisk
touch /data/adb/modules/yukizygisk/disable
```

or use the KernelSU manager. Remove `disable` and reboot to re-enable.
