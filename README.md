# wakeguard

Keep the **CPU and GPU awake** across screen-off / lock screen, so a DroidVM
guest using virtio-gpu does not hang when the host suspends or the Adreno GPU
power-collapses.

> 锁屏时保持系统 CPU 与 GPU 清醒的内核模块，用于替代 DroidVM 用户态
> `PARTIAL_WAKE_LOCK`（该 wakelock 曾验证可修复 guest 0x116 挂起，但依赖 app
> 存活）。本模块在内核侧做同样的事，带故障保护，不会把系统搞死机。
>
> **开箱即用**：GitHub Actions 用 DroidVM 的 DDK 镜像按 GKI KMI 自动编译出
> 各内核的 `.ko` 并打包成 KernelSU/Magisk 模块 zip，**用户不需要自己编译**。

## Why

On Qualcomm DroidVM hosts, turning the screen off lets the system suspend and
the Adreno GPU power-collapse. A guest VM using virtio-gpu then stalls (guest
TDR / `0x116`) because the host GPU channel disappears underneath it. A
userspace `PARTIAL_WAKE_LOCK` held while a VM runs fixes it, but depends on the
app process staying alive. `wakeguard` holds the same state kernel-side and
adds explicit CPU / GPU hold layers.

## How it works

Three independent layers, each optional, each degrading independently on error:

| Layer | Mechanism | Effect |
|---|---|---|
| 1. Suspend block | `device_init_wakeup()` + `pm_stay_awake()` | Blocks system suspend (kernel equivalent of `PARTIAL_WAKE_LOCK`) |
| 2. CPU deep-idle block | `cpu_latency_qos_update_request(0)` | Keeps CPUs out of deep idle so the host keeps servicing the guest |
| 3. GPU power-collapse block | `kgsl_active_count_get()` (Qualcomm) | Keeps the Adreno GPU from nap/slumber (suspend *and* idle paths) |

Layer 3 is compiled only with `WAKEGUARD_KGSL=1` (the `-kgsl.ko` variant).
The `-nokgsl.ko` variant has layers 1+2 only and works on any SoC.

## Fault protection（故障保护）

The module is designed so it **cannot panic or hang the machine**:

1. **Only PM-subsystem refcount APIs.** No MMIO, no IRQ handler, no DMA, no
   kernel threads, no blocking calls in atomic context.
2. **Fail-soft on every error.** If a layer cannot initialize (e.g. the kgsl
   device is missing), it is disabled with a log line; the others keep working.
   No `BUG()`, no `WARN()`, no `panic()` paths anywhere.
3. **Init self-test.** The module arms and disarms the wakeup source once and
   verifies the refcount actually flips. If it does not, the module refuses to
   load (clean `-EIO`, nothing half-initialized).
4. **Watchdog.** A delayed work re-checks the wakeup-source state every
   `watchdog_sec` (default 30 s). On drift it repairs once; after
   `max_anomalies` (default 3) anomalies it disarms everything and stops
   (fail-safe) instead of looping.
5. **Clean unwind.** Any init failure unrolls everything; `rmmod` releases all
   layers and cancels the watchdog.
6. **Balanced refcounts.** Arm/disarm are idempotent and symmetric; the kgsl
   `get`/`put` pair is always balanced.
7. **Load-time fallback.** The KernelSU module retries `kgsl` while it comes
   up, and falls back to `nokgsl` if its symbols are unavailable.

If anything still goes wrong, the worst case is that the module disarms itself
and the original behavior returns — it never takes the system down with it.

## Auto build（自动编译）

The `ksu` workflow builds per-GKI `.ko` files inside the DroidVM DDK images
(`ghcr.io/ylarod/ddk-min:<KMI>`) and packages a KernelSU/Magisk zip:

| KMI | Android / kernel |
|---|---|
| `android12-5.10` | Android 12 / 5.10 |
| `android13-5.10` | Android 13 / 5.10 |
| `android13-5.15` | Android 13 / 5.15 |
| `android14-5.15` | Android 14 / 5.15 |
| `android14-6.1` | Android 14 / 6.1 |
| `android15-6.6` | Android 15 / 6.6 |
| `android16-6.12` | Android 16 / 6.12 |

Each KMI produces **both** `<KMI>-kgsl.ko` and `<KMI>-nokgsl.ko`. The zip is
available as the `wakeguard-ksu-*` artifact of the `ksu` workflow and is
attached to a GitHub release when a `v*` tag is pushed.

Local build (optional; needs Docker):

```sh
./build.sh                       # all KMIs -> dist/<KMI>-{kgsl,nokgsl}.ko
./build.sh android14-6.1         # one KMI
```

A separate `build` workflow compiles the same source against mainline Linux
5.10 / 5.15 / 6.1 / 6.6 / 6.12 (x86_64 + arm64 kgsl) as a fast API-regression
check.

## Install / use

See [`ksu/README.md`](ksu/README.md) for the KernelSU/Magisk module.

```sh
insmod wakeguard.ko enable=0        # load, do not arm yet
echo 1 > /sys/class/wakeguard/wakeguard/enable    # arm (keep awake)
cat  /sys/class/wakeguard/wakeguard/state         # armed=1 ...
echo 0 > /sys/class/wakeguard/wakeguard/enable    # disarm
rmmod wakeguard
```

Module parameters: `enable` (1/0, arm at load), `cpu_qos` (1/0),
`kgsl` (1/0, kgsl variant only), `kgsl_idx` (0), `watchdog` (1/0),
`watchdog_sec` (30), `max_anomalies` (3).

## Direct build of the .ko (without the module zip)

```sh
make KDIR=/path/to/android-kernel ARCH=arm64 CROSS_COMPILE=aarch64-linux-android- LLVM=1 WAKEGUARD_KGSL=1
```

Target: **GKI 5.10 – 6.12** (Linux 5.4+ source compatibility guards included).
Requires the device kernel to export the kgsl symbols for the `kgsl` variant;
otherwise use the `nokgsl` variant.

## On-device smoke test

```sh
sh selftest.sh
```

## Status

- [x] Core suspend block, CPU QoS, kgsl hold, watchdog, self-test.
- [x] Automated per-GKI build + KernelSU module packaging in CI.
- [ ] On-device validation on DroidVM host devices.
- [ ] Upstream to DroidVM after on-device validation.

## License

GPL-2.0-only. See [LICENSE](LICENSE).
