# wakeguard KernelSU 模块（内核模块版，CI 自动编译）

把 `wakeguard` 打包成 **KernelSU / Magisk 模块**：内含预先编译好的各 GKI KMI
`.ko`，开机按 `uname -r` 自动选对的那个加载，**用户不需要自己编译**。

> 编译全部由 GitHub Actions 完成（使用 DroidVM 自己的 DDK 镜像
> `ghcr.io/ylarod/ddk-min:<KMI>`），产物直接是模块 zip：
> Actions → `ksu` workflow → `wakeguard-ksu-vX.Y.Z` artifact，
> 或打 `v*` tag 后自动发布到 Releases。

## 支持的 KMI（自动编译矩阵）

`android12-5.10` / `android13-5.10` / `android13-5.15` / `android14-5.15` /
`android14-6.1` / `android15-6.6` / `android16-6.12`

每个 KMI 编两个变体：

| 变体 | 内容 | 适用 |
|---|---|---|
| `<KMI>-kgsl.ko` | suspend block + CPU QoS + **kgsl GPU 保活** | 高通（Qualcomm） |
| `<KMI>-nokgsl.ko` | suspend block + CPU QoS | 通用/回退（如 MTK，或 kgsl 符号不可用） |

`load.sh` 先试 `kgsl` 变体（kgsl 晚加载会重试 5 秒），失败自动降到 `nokgsl`。

## 安装

1. 从 Actions 的 `ksu` workflow 下载 `wakeguard-ksu-vX.Y.Z` artifact（下载下来的 zip 本身就是可刷的模块包，不用再解一层），或从 Releases 下载 `wakeguard-ksu-vX.Y.Z.zip`。
2. KernelSU Manager（或 Magisk）→ 模块 → 从本地安装 → 重启。
3. 检查是否加载成功：

```sh
su -c 'cat /sys/class/wakeguard/wakeguard/state'
# 期望: armed=0 failed_safe=0 anomalies=0 cpu_qos=on kgsl=held   (非高通可能无 kgsl)
```

加载日志在 `/data/adb/modules/wakeguard/wakeguard.log`。

## 使用（DroidVM app 集成）

开机加载后默认 **disarmed**（不保活），跑 VM 期间由 app 打开：

```sh
su -c 'echo 1 > /sys/class/wakeguard/wakeguard/enable'    # 保活
su -c 'echo 0 > /sys/class/wakeguard/wakeguard/enable'    # 释放
```

也可用模块自带的帮助脚本 / KernelSU 的“操作”按钮：

```sh
su -c 'sh /data/adb/modules/wakeguard/wakeguard-ctl.sh enable'
su -c 'sh /data/adb/modules/wakeguard/wakeguard-ctl.sh status'
sh /data/adb/modules/wakeguard/action.sh        # KernelSU 管理器里的“操作”按钮：切换
```

想开机就直接保活（不需要 app 控制）：

```sh
su -c 'touch /data/adb/modules/wakeguard/auto_enable'   # 重启生效（insmod enable=1）
```

## KMI 识别与覆盖

`load.sh` 从 `uname -r` 解析：`6.1.75-android14-11-g...` → `android14-6.1`。
若识别不到或想强制指定：

```sh
echo 'KMI=android14-6.1' > /data/local/tmp/wakeguard.prop
```

## 模块目录

```
module.prop            # KernelSU/Magisk 元信息
customize.sh           # 安装时：chmod、清理旧根级 .ko、保留 auto_enable
post-fs-data.sh        # 开机：清日志 → load.sh boot
load.sh                # 选 KMI、insmod kgsl/nokgsl 变体
service.sh             # 迟到重试 + 记录状态
action.sh              # KernelSU 操作按钮：切换 enable
wakeguard-ctl.sh       # enable|disable|status
uninstall.sh           # disarm + rmmod
ko/<KMI>-{kgsl,nokgsl}.ko   # 由 CI 生成（不在 git 里）
```

## 自行编译（可选）

如果改了源码：

```sh
./build.sh                     # 用 DDK 镜像编全部 KMI，输出 dist/<KMI>-*.ko
./build.sh android14-6.1       # 只编一个
```

然后把 `dist/*.ko` 放到 `ko/` 下打 zip，或直接推提交让 CI 自动编。

## 故障保护（模块自带，防死机）

- 只用 PM 子系统引用计数 API：无 MMIO / 无中断 / 无 DMA / 无线程。
- 每层失败降级 + 记日志，全模块无 `BUG()`/`panic()`。
- init 自检：arm→disarm 验证 wakeup 真翻转，失败就拒绝加载（不会半初始化）。
- watchdog（默认 30s）：检测状态漂移，异常超 3 次 → fail-safe 释放并停摆。
- 加载失败自动回退 `nokgsl` 变体；完全加载不了就保持未加载，不影响系统。

## 限制

- 内核模块受 `vermagic`/KMI 约束，**不存在跨内核通用的 `.ko`**；本模块用 CI
  按 KMI 预编译来解决“用户不用编译”。只覆盖上面列出的 7 个 KMI。
- 需要设备能加载未签名模块（KernelSU 环境通常满足；DroidVM 自己的 `gunyah_*`
  模块也是同样方式加载）。
- `kgsl` 变体依赖高通厂商内核导出 `kgsl_get_device` /
  `kgsl_active_count_get` / `kgsl_active_count_put`；缺失时自动回退 `nokgsl`。

## 许可证

GPL-2.0-only。
