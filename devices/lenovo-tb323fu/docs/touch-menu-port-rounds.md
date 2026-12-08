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
| R0 | 待跑 | 基线：无触摸 `tb323fu_unified_defconfig` 编译通过且恰为 4 MiB | | — | `tools/build_runtime.py` 输出 + `validation.json` | PENDING | |
| R1 | | 认领 SPI19 SE + pinmux + clock，读 chip ver / trim | | | `kshim: nvt stage=… id=…` | | |
| R2 | | 复位脉冲（gpio66）+ int（gpio158），读 FWINFO 与 x_max/y_max | | | `nvt: fwinfo …` | | |
| R3 | | host-download `novatek_ts_fw.bin`，等 `st=a3` | | | `nvt: dl step=… err=0` / `run st=a3 polls=…` | | |
| R4 | | 20 ms 轮询报告窗 → 触点 → 菜单可点 | | | `nvt: live … good=…` + `tch#` raw/nat/ptr | | |
| R5 | | 轴向标定 + handoff teardown（Android 触屏回归） | | | 单点定点日志；Android 点击与息屏唤醒复测 | | |
| R6 | | 主机侧解码测试、defconfig 打开、文档收口 | | | `just check` + kshim host tests | | |

## 事实台账（跑一轮补一行）

| 待确定的事实 | 由哪一轮给出 | 结果 |
|---|---|---|
| 命中的 memory map（`EVENT_BUF_ADDR` 等） | R1 | |
| chip ver / trim | R1 | |
| 超采样系数与 x_max / y_max | R2 | |
| SM8850P 上 GENI SE 的 DMA 是否可用（SM8475 必须 PIO） | R3（先 PIO） | |
| 触摸矩阵轴向（是否又是 270°） | R5 | |
| 加 248 KB 固件后 4 MiB 槽位余量 | R3 | |

## 回滚点

| 项 | 位置 | sha256 |
|---|---|---|
| 刷写前 `boot_a` 备份 | | |
| 刷写前 `boot_b` 备份 | | |
