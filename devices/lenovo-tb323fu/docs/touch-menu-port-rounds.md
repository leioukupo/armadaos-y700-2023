# 菜单触摸移植：轮次记录

配套设计页见 [touch-menu-port.md](touch-menu-port.md)。规则与二代 TB320FC 那套一致：

- **一轮只改一件事**，一行记录一轮；没有证据摘录的行不视为完成。
- 证据来自载荷内核回放的 ramlog（`dmesg | grep -E 'nvt#|tch#|kshim:'`）或主机测试结果。
  注意同一轮 `bytes=/lines=` 与上一轮完全相同 = 陈旧回放，不算新证据。
- 每轮记下：runtime 的 sha256、刷写的槽、回读 sha256、判定（PASS / FAIL / INCONCLUSIVE）。
- 任何写 boot 分区的轮次都要写"先备份"的位置和回滚点。
- 本分支的提交**暂不推远端**，等实机验证过再推；每轮对应的 commit 记在最后一列。

| 轮 | 日期 | 目标 | runtime sha256 | 槽 / 回读 | 证据摘录 | 判定 | commit |
|---|---|---|---|---|---|---|---|
| R0 | 2026-12-08 | 基线：无触摸 `tb323fu_unified_defconfig` 编译通过且恰为 4 MiB | `68da8b5318f0c2235164920bde1fe354949aeb33243ffbf0f35e0f5f2118147e` | 未刷（无实机） | `tb323fu_unified_defconfig: PASS (4 MiB; no undefined symbols)`，`build/baseline/kShimC.bin` size=4194304 | PASS（离线） | 本机 `y700-gen5`，未推远端 |
| R0.6 | 2026-12-09 | 查清 boot_a/boot_b 哈希差异：EDL 回读（13:05）是**安装前原厂状态**，在线读（18:18）是**安装后**状态 | — | 只读 | 回读 `boot_a.bin`=`5173be64…`（ANDROID! + 0x1000 处 `MZ` EFI 内核、无 kshim 串）、回读 `boot_b.bin`=`425382d5…` **全零**；在线两槽同为 `88bb20d1…` | PASS（无人在背后写分区） | |
| R0.7a | 2026-12-09 | 空操作重打包闸门（第一版设计） | — | 不写 | 解出在线 boot_a 的 manifest：**4 条目**，`[3] Attached Shim` 在 `0x26d0000` 4 MiB（sha `086fba1d…` 与 rootfs 暂存一致），base `原厂 Android` = 39,954,944 B 与 EDL 回读切出的 stock kernel 段同尺寸；两个菜单条目只有 64 B 的 type=7 别名 | **设计作废**：本机不是 `build_offline_boot.py` 的 8/9 条目布局；vendored `UnpackTool` 拒绝该镜像（invalid Manifest entry）。改为外科式替换 shim 区 | |
| R0.6b | 2026-12-10 | AVB 判定：改 `boot_a` 会不会让 locked+green 的机器拒绝启动 | — | 只读 | `vbmeta_a` 对 boot 用 **Chain Partition descriptor**（不是 hash）；板上 boot_a 自带 hash descriptor 仍声称原厂 `digest=8edebf60…`（覆盖 39,976,960 B）而实测 `2e752b5b…` **不命中**；`init_boot_a`（vbmeta_a 直接 Hash descriptor，2,904,064 B / `73f051e7…`）在覆盖区内被改（实测 `e1d01c0d…`）却仍 green；`abl_a b1504a04…`/`xbl_a d84f4784…`/`xbl_config_a 308831e8…`/`vbmeta_a 8284418a…`/`vendor_boot_a 17e870cc…`/`dtbo_a 0b7e6640…` 与安装前回读**逐字节一致** | **PASS：boot/init_boot 的 AVB hash 在这台机器上不构成闸门** | |
| R0.7a-gate | 2026-12-10 | 结构等价闸门：只换 4 MiB SHIM 槽，先换**同一份** runtime | 换入 `086fba1d…`（与槽内原值相同） | 不写 | 输入分区 `88bb20d1…` / 容器 `f87ac29c…`；输出分区 `ab258f99…` / 容器 `f87ac29c…`（**解压后逐字节一致**）；外层 gzip member 17,285,869→16,624,284（level 6，仅压缩层）；vbmeta_offset 仍 `0x107e000`，footer 字段未动；闸门 I1–I5 + `identity_swap` 全 true | **PASS** | `boot-shim-swap.py`（本轮提交） |
| R1a-cb | 2026-12-10 | R1a runtime 在构建机复现（gcc 13.3，与本机 gcc 12.2 sha 不同属正常） | `77b4f1db04f8c59807bf605a0a93ef53b18c0b8f7e06215ebf8f15376829943a` | 未刷 | `tb323fu_touch_r1_defconfig: PASS (4 MiB; no undefined symbols)`；`validation.json` `bytes:4194304 undefined_symbols:[] hardware_tested:false`；`comfyui:/srv/y700/kshim/src/build/touch-r1/kShimC.bin` | PASS（离线） | |
| R1a | 2026-12-08 | 解析设备树并回显事实，**不写任何 MMIO**（`tb323fu_touch_r1_defconfig`，PROBE_ONLY） | 本地 `build/touch-r1/kShimC.bin` 4194304 B（本地 gcc 12.2，与构建机 sha 不同） | 未刷（无实机） | runtime：`tb323fu_touch_r1_defconfig: PASS (4 MiB; no undefined symbols)`；主机测试：默认 FLAT 风格 **85/85 通过**（含新增 `nvt_test`），`-DKSHIM_TEST_MENU_STYLE=STAR_CHART` 时 `lvgl_test`/`lvgl_hdk_test` 失败为既有问题 | 离线 PASS / 上机 PENDING | 本机 `y700-gen5`（ahead 5，未推远端） |
| R0.7b | **等用户确认才跑** | 把闸门过的产物真写进设备：只写 `boot_a`（`boot_b` 留作活副本） | 待定（R1a runtime `77b4f1db…`） | 只写 `boot_a` | 写前备份 sha 已登记（见回滚点）；写后整分区读回比 sha256；重启验证三条路（菜单 / Android / ArmadaOS）+ `verifiedbootstate` 仍 green；设备保持插在 comfyui，`adb reboot edl` 作最后保险 | **PENDING（未获写入许可）** | |
| R1b | | 认领 SPI19 SE + pinmux + clock，读 chip ver / trim | | | `kshim: nvt stage=… id=…` | 阻塞：缺 SM8850P GCC 表 | |
| R2 | | 复位脉冲（gpio66）+ int（gpio158），读 FWINFO 与 x_max/y_max | | | `nvt: fwinfo …` | | |
| R3 | | host-download `novatek_ts_fw.bin`，等 `st=a3` | | | `nvt: dl step=… err=0` / `run st=a3 polls=…` | | |
| R4 | | 20 ms 轮询报告窗 → 触点 → 菜单可点 | | | `nvt: live … good=…` + `tch#` raw/nat/ptr | | |
| R5 | | 轴向标定 + handoff teardown（Android 触屏回归） | | | 单点定点日志；Android 点击与息屏唤醒复测 | | |
| R6 | | 主机侧解码测试、defconfig 打开、文档收口 | | | `just check` + kshim host tests | | |

## 基线构建的可复用数据

- 构建机 `comfyui`（cmake 3.28.3 / ninja / aarch64 gcc 13.3 / python 3.12.3 + kconfiglib venv）。
- 1413 个目标，`-j 16` 约 4 分钟；构建树 `build/baseline` 约 59 MB。
- 产物 `4194304` 字节，`validation.json` 里 `hardware_tested: false` —— 这条在实机验证前不该被改掉。
- 基线已存 `/srv/y700/g5/artifacts/kshim-tb323fu-baseline.bin`，后面每一轮的 size 都与它对比着看余量。

## 事实台账（跑一轮补一行）

| 待确定的事实 | 由哪一轮给出 | 结果 |
|---|---|---|
| 命中的 memory map（`EVENT_BUF_ADDR` 等） | R1 | |
| chip ver / trim | R1 | |
| 超采样系数与 x_max / y_max | R2 | |
| SM8850P 上 GENI SE 的 DMA 是否可用（SM8475 必须 PIO） | R3（先 PIO） | |
| **SM8850P / kaanapali 的 GCC clock 寄存器表**（`gcc-kaanapali.c` + `qcom,gcc-kaanapali.h` 不在仓库里） | R1a 回显 id，R1b 之前必须补表 | |
| 运行时设备树里 SPI 控制器的真实 compatible 字符串 | R1a | |
| ~~`boot_a` 内那段"启动链补丁容器"必须原样保留~~ **误判已更正**：`KSCFGR1`/`KSBOOTL1`/`ARMUPD1`/`VNDRBOOT`/`AVB0` 是 4 MiB shim 自己 rodata 里的常量（`storage_config.c` / `storage_ab.c` / `update_trial.h`），容器在 `0x2ad01dc` 就结束了 | R0.7a 已定 |
| AVB 是否拦改动（boot / init_boot 的 hash 是否生效） | R0.6b 已定 | **不拦**：板上 boot_a 与 init_boot_a 都在受保护字节内被改过，仍 locked+green 启动；启动链分区（abl/xbl/vbmeta）反而一个字节没变 |
| `UnpackTool` 为什么拒绝板上镜像 | R0.7a 已定 | manifest 用了 `type=7`（boot-disk 选择器），vendored packer 枚举只到 `MANIFEST=6` —— 板上镜像出自更新版 packer |
| 外层 gzip 能否逐字节复现 | R0.7a 已定 | **不能**：member 头 `MTIME=0 XFL=0 OS=10`（OS=10 非 GNU gzip/zlib），zlib level 1-9 × memLevel 8/9 × strategy 0-3 全遍历无命中（最近 level=3，差 53,192 B）→ 判据改为解压后结构等价 |
| 自研 runtime 是否保有出厂 runtime 的存储/设置/升级试用机制 | R0.7a 已定 | 保有：同一批魔数都在，出厂 `0xdaf68…` vs 自研 `0xce910…`（偏移差即代码量差） |
| 板上 manifest 的两个 Linux 条目名 | R0.7a 已定 | `机身 Linux`（先前误记为"菜单 Linux"）、`Linux 诊断模式`，都是 64 B 选择器存根 @ `0x2ad0000`/`0x2ad0040` |
| ~~boot_a 内 runtime 与 rootfs 暂存件不同版~~ **误报已更正**：同一份，sha `086fba1d…`，位于 gzip 解开的 `0x26d0000` | 已定 |
| 启动器自己的日志从哪读（pstore？`/dev/mem`？） | 已定 | ✗ pstore 空（活 DT 无 ramoops 节点）、✗ `/dev/mem` 被 `STRICT_DEVMEM` 拦；✓ 只有 `/chosen:kshim,*`。所以 R1a 必须先加 R1a-obs 把事实发布成 chosen 属性，否则刷了看不到 |
| 触摸矩阵轴向（是否又是 270°） | R5 | |
| 加 248 KB 固件后 4 MiB 槽位余量 | R3 | |

## 回滚点

| 项 | 位置 | sha256 |
|---|---|---|
| 刷写前 `boot_a`（= 当前正在跑的那份） | 开发容器 `/root/y700-backups/boot_a-stock.img`；comfyui `/srv/y700/g5/r07a/inputs/installed-boot_a.img`（另有 `boot_a-installed.img` 同内容）；平板自身 `/tmp/boot_a-installed.img` | `88bb20d165ddeac98511d2783af8df7c731f5f4e20015d96d8ef12e2fa3550a7` |
| 刷写前 `boot_b` | 在线内容与 `boot_a` 相同（同一 sha）；EDL 回读那份是**安装前全零** | 同上；回读 `425382d5857f04fc49585cabbdef6fc647472ee26f52c54caaaeaad17320b3f8` |
| 原厂（安装前）`boot_a`，退回纯 Android 用 | comfyui `/srv/y700/g5/edl-backup/images/lun4/boot_a.bin`，已复制 `r07a/inputs/stock-boot.bin` | `5173be64d8f33749f477d59196367bdeee9536080109fb152a659a51b9ac0073` |
| 出厂 runtime（换回去用） | 容器 `/root/y700-backups/TB323FU.bin`；comfyui `r07a/inputs/TB323FU.bin`；也等于 rootfs 暂存 `/usr/share/armada/update-boot/runtimes/TB323FU.bin` | `086fba1daf6a3888fdf0abceb7e9af3f3e639401b3387e6207907e46871aa95f` |
| 9008 全分区回读 | comfyui `/srv/y700/g5/edl-backup/images/lun{0..5}/`（139 分区 / 26 GiB + sha256 + rawprogram/read XML），devprg 在 `/srv/y700/g5/devprg/` | 见 `edl-backup-HA2PT55G.md` |

写入路径固定用 `/dev/disk/by-partlabel/boot_a`（UFS 盘符会漂，不要写 `sdXn`）。
