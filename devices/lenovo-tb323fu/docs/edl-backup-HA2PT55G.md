# TB323FU 实机 EDL(9008) 全量备份规程与记录

对象：**HA2PT55G**，国行 `TB323FU_PRC`，接手时状态（全部只读采集）：

| 项 | 值 |
|---|---|
| fingerprint | `Lenovo/TB323FU_PRC/TB323FU:16/BQ2A.250831.001/ZUXOS_2.0.12.088_260610_PRC:user/release-keys` |
| Android / 内核 | 16 / `6.12.30-android16-5-...-ab13938768-4k` |
| 活动槽 | `_a` |
| 锁状态 | `ro.boot.flash.locked=1`、`vbmeta.device_state=locked`、`verifiedbootstate=green` |
| AVB | `vbmeta.size=18048`、`avb_version=1.3`、digest `ab3cdba078…`；boot `8edebf60…`、init_boot `73f051e7…`、vendor_boot `34073ebd…`、dtbo `e3a54b64…`、pvmfw `3d8af12d…` |
| vbmeta 设备 | `PARTUUID=1dee90ca-0502-b5b4-9534-3267371754d4` |
| 分区 | 146 个 by-name 条目，LUN 0–5（`sda`…`sdf`），bootdevice `1d84000.ufshc` |
| 电池 | 93 %（备份前要求 >50 %） |
| 连接位置 | `comfyui-root`（USB `17ef:7fe2` Lenovo LEGION Y700 Gen5） |

清单文件：`/srv/y700/g5/backup-HA2PT55G/inventory/{props.txt,by-name.txt}`。
Android 16 下 `/proc/partitions` 被拒（Permission denied），LUN 与分区容量只能从 EDL 读 GPT 得到。

## 为什么必须做

这份 dump 是唯一能救回下列分区的东西，任何固件包里都没有它们的真数据：
`persist`（传感器校准）、`devinfo`、`oemowninfo`、`modemst1/2`、`fsg`、`fsc`、`fs_bkup`、
`keystore`、`secdata`、`uefivarstore`，以及本机当前的 `super`、`boot_a/b`、`init_boot_a/b`、
`vbmeta*`、`dtbo`、`vendor_boot`、`efisp` 与各 LUN 的 GPT。

**dump 与这台机器绑定、含设备标识：绝不外传，绝不刷到别的平板上。**

## 上游已验证的做法（本机型）

来源：`kernel/tb323fu-linux-11a25bf8/…/docs/rooting.md` 第 1 步（作者在 TB323FU 实物上跑通过两次）。

1. **取固件包 → 得到 EDL loader**：包里的 `image/qsahara_device_programmer.x` 与它引用的 8 个 image
   才是 loader；这个平台上 loader 不是单文件，`image/` 必须整目录保留。loader 只要求匹配机型，
   不要求匹配固件版本或区域（所以 ROW 包对本机也可用）。
   - 官方渠道是 Windows 上的 Lenovo Software Fix：选中本机（连 USB 最好，或按 S/N 查），
     **只下载，绝不按 Rescue/Flash**，然后完全退出（它运行时占住 USB，LTBox 连不上）。
   - 没有 Windows：虚拟机里下载后把解包目录拷出来；或用第三方下载器（要 Lenovo 账号，
     上游标注未验证，且不应让工具代持凭据）。
   - LTBox v3.3.1 当时只接受 `.xml`，需要把 `.x` 按 LTBox 自身代码的解密方法解成
     `qsahara_device_programmer.xml`，并把 8 个 image 拷到旁边。新版本能否直接吃 `.x`：未验证。
2. **先 `adb kill-server`**：LTBox 直接对话设备，会和 adb server 抢。
3. **LTBox → Advanced → Dump Partitions**：选 loader → **Scan**（重启进 9008 并读 LUN 0–5 分区表）
   → 勾选**除 `userdata` 外的全部分区**（`super` 要勾，20 GiB，是当前系统的唯一副本；`userdata`
   是 file-based 加密，整块镜像无意义）→ 选输出目录（v3.3.2 选完目录就开跑，无二次确认）。
4. 实测规模：**142 个文件、26.21 GiB、约 5 分钟**，完事平板自己回 Android。
   LTBox **不显示完成提示**、文件日志也不记 dump —— 别把"回到首页"当成失败。
5. **验收**：每个 `<name>.img` 的字节数要与固件包 `gpt_main0.bin … gpt_main5.bin` 的分区大小逐条对上
   （GPT 按 4096 字节扇区计）。允许差异只有两处：`userdata`（有意不备）和 `last_parti`
   （包里 GPT 记 0 大小，LUN 1–5 上同名都在，结果只留一个文件）。
6. 写 SHA-256 清单，**dump + 清单 + 固件包**至少存两处（本机 + 外置盘/NAS）。
   空间预留约 60 GB（固件包 + 全量 dump）。

LTBox 把 `devinfo`、`persist`、`oemowninfo` 的 dump 失败当致命错误 —— 这三项失败就要当作备份未完成。

## 主机与工具现状（本环境）

| 路径 | 状态 |
|---|---|
| Windows 11 + LTBox v3.3.1/v3.3.2 | 上游**已验证**；LTBox 自带 Sahara/Firehose，需装 Qualcomm USB 驱动并重启 PC |
| Linux（comfyui） | LTBox 有 `.deb/.rpm/tarball`，设备访问靠 `ltbox --install-udev`；**本机型未验证**。本机现状：无 ltbox、无 edl、无 `qsahara*` loader、无固件包 |
| macOS | 上游只验证到"能起、adb 能看到平板"，EDL 与 root 未试 |

comfyui 上有 `sgdisk/fdisk`（GPT 校验用）与 python3.12；磁盘余 390 GB，够放 dump。

## 还没做 / 需要决定

- **没有 loader 就进不了 9008**：先要有 TB323FU 固件包的 `image/` 目录。
- 备份在哪台机器上做：沿用上游已验证的 Windows+LTBox，还是在 comfyui 上试 Linux LTBox（未验证路径）。
- 本次没有对设备做任何写操作：没有 reboot、没有进 9008、没有改分区；只跑了 `getprop`、
  `ls /dev/block/by-name`、`dumpsys battery`。comfyui 上的 adb server（pid 579280）仍在跑，
  用 LTBox 前要先 `adb kill-server`。
- `efisp` 当前是否全零未查（无 root 读不了块设备）；LTBox root 时会自行检查并要求 `efisp` 为空。
