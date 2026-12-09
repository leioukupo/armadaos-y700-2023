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

| R1a | 2026-12-08 | 解析设备树并回显事实，**不写任何 MMIO**（`tb323fu_touch_r1_defconfig`，PROBE_ONLY） | 本地 `build/touch-r1/kShimC.bin` 4194304 B（本地 gcc 12.2，与构建机 sha 不同） | 未刷（无实机） | runtime：`tb323fu_touch_r1_defconfig: PASS (4 MiB; no undefined symbols)`；主机测试：默认 FLAT 风格 **85/85 通过**（含新增 `nvt_test`），`-DKSHIM_TEST_MENU_STYLE=STAR_CHART` 时 `lvgl_test`/`lvgl_hdk_test` 失败为既有问题 | 离线 PASS / 上机 PENDING | 本机 `y700-gen5`（ahead 5，未推远端） |
| R0.7b | 待跑 | 外科式替换：只换 `0x26d0000` 的 4 MiB shim（先换成同一份做闸门） | | 只写 `boot_a` | manifest 逐字段一致 + base/别名条目逐字节一致 + shim 一致；写后整分区读回 sha | 未开始 | |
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
| `boot_a` 内那段启动链补丁容器（`KSCFGR1`/`KSBOOTL1`/`ARMUPD1`，引用 abl_a/xbl_b 等）重打包必须原样保留 | 已确认，列为 R0.7 验收项 | |
| ~~boot_a 内 runtime 与 rootfs 暂存件不同版~~ **误报已更正**：同一份，sha `086fba1d…`，位于 gzip 解开的 `0x26d0000` | 已定 |
| 触摸矩阵轴向（是否又是 270°） | R5 | |
| 加 248 KB 固件后 4 MiB 槽位余量 | R3 | |

## 回滚点

| 项 | 位置 | sha256 |
|---|---|---|
| 刷写前 `boot_a` 备份 | | |
| 刷写前 `boot_b` 备份 | | |
