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
| R1a-obs | 2026-12-10 | 给 R1 补观测出口：NVT 事实发布成 `/chosen:kshim,nvt-dt-*`（v1 = 29 个大端 u32 cell） | `7f8dd04dd1f9fc3fc61e6bc8678816472bb0f5dbd2fcc4eff64856b4cdf11770` | 未刷 | comfyui `build/touch-r1-obs/kShimC.bin`：`tb323fu_touch_r1_defconfig: PASS (4 MiB; no undefined symbols)`；主机 `nvt_test` 两条新用例（合成树导出逐字段往返 / 未探针发 `-ENODATA`）稳定 PASS；OS 侧解码器 `diagnostics/read_nvt_probe.py` 在实机验证（出厂 runtime 下报 absent，exit=1） | 离线 PASS / 上机 PENDING | `8740b61d` + 修正 `bfc1aef1` |
| R1a | 2026-12-08 | 解析设备树并回显事实，**不写任何 MMIO**（`tb323fu_touch_r1_defconfig`，PROBE_ONLY） | 本地 `build/touch-r1/kShimC.bin` 4194304 B（本地 gcc 12.2，与构建机 sha 不同） | 未刷（无实机） | runtime：`tb323fu_touch_r1_defconfig: PASS (4 MiB; no undefined symbols)`；主机测试：默认 FLAT 风格 **85/85 通过**（含新增 `nvt_test`），`-DKSHIM_TEST_MENU_STYLE=STAR_CHART` 时 `lvgl_test`/`lvgl_hdk_test` 失败为既有问题 | 离线 PASS / 上机 PENDING | 本机 `y700-gen5`（ahead 5，未推远端） |
| R0.7b-1 | 2026-12-10 | **层1（同物 runtime）真机刷写**：只写 `boot_a`，验证我们的重打包框架在真机能启动 | 换入出厂原 runtime `086fba1d…`（与槽内原值相同） | 只写 `boot_a`（`boot_b` 未动） | 写前现场闸门：live `boot_a`=`88bb20d1…` 无漂移、`boot_b`=`88bb20d1…`；live 与候选**解压后容器逐字节相同**（都 `f87ac29c…`）、**vbmeta 块相同**（`4e68fcf0…`）、**footer 字段相同**（`orig=vbmeta_off=17,293,312`），差异只在前 17 个 1 MiB 块（压缩区）+ `kernel_size` 字段。写入 `dd … of=/dev/disk/by-partlabel/boot_a bs=4M conv=fsync`；读回 **`ab258f99…` = 候选 sha** ✓；`boot_b` 复测仍 `88bb20d1…` ✓ | 写入 PASS；**重启后启动验证 PASS（Linux 路径）**：84 秒回到 ArmadaOS；`boot_a` 读回仍是 `ab258f99…`（重启不被重写）；`/chosen` 里 13 个 `kshim,*` 属性齐全（`settings-build=native-ufs-settings-v3`、`launcher-settings-version=4`、`mmu-early=1,0`、`last-boot-v1`、`boot-timing-version=1`），`armada,boot-source=armada_boot`、`armada,root-medium=internal`、`armada,boot-witness` 都在 ⇒ 新写入的启动器跑完并完成了 Linux handoff。用户现场确认：**启动器菜单正常显示，Android 触屏照旧**。
Android 侧 adb 复核（`HA2PT55G`）：`ro.boot.verifiedbootstate=green`、
`ro.boot.flash.locked=1`、`ro.boot.slot_suffix=_a` —— 写入我们重打包的 boot_a 之后
系统自己报告仍是 locked+green，这是 AVB 那条结论由 OS 侧属性给出的独立确认 |
**PASS（层1，三条路全通）** | |
| R0.7b-3 | 2026-12-10 | **层3（R1a-obs `7f8dd04d…`）上机**：拿 SM8850P 的 SE/clock/pin 事实 | `7f8dd04d…` → 镜像 `a644c04f…` | 只写 `boot_a`（`boot_b` 未动） | 写入与读回都正确（`ab258f99 → a644c04f`），但**重启后落到 Android，ArmadaOS 起不来**（2.5 分钟不可达）；Android 侧仍 `slot_suffix=_a`、`verifiedbootstate=green`，说明启动器跑了并 handoff 到 base Android。根因：我们这份 runtime **没有磁盘引导** —— `strings` 对比出厂那份：`armada,boot-source` 1→**0**、`ext4` 2→**0**、契约标记 `ARMADA_LINUX_MIRROR_V1` 缺失。所以 type=7 的「机身 Linux」条目无法 staging，回落 `[0] 原厂 Android` | **FAIL（构料不全，非引导链问题）** | |
| R0.7b-3-fix | 2026-12-10 | 按官方 recipe 重建带磁盘引导的 R1a-obs runtime | 构建中 | 不写 | 官方 `build_files/build-edl-runtime.sh` 才是出货构法：pinned BearSSL `7bea48e5e850ab4cafbe68d3765cdaba13a86d6f` + 用仓库内**公钥** `system_files/etc/pki/containers/armadaos-freedom.pub` 生成 `armada_disk_boot_key.h`，再加 `-DKSHIM_STANDALONE=OFF -DKSHIM_RUNTIME_SLOT_SIZE=0x400000 -DKSHIM_UEFI_PAYLOAD= -DCMAKE_BUILD_TYPE=Release` 与 `runtimeCmakeArgs`；脚本还硬性要求 `ARMADA_LINUX_MIRROR_V1` 标记与 5 个 `*:BOOL=OFF` | **PASS（构料对齐）**：`e42736a6e90506a5b39eb7479102c1dfb1d87b961a4e15191f56a0a021b394fe`，4 MiB、0 未决符号、5 个 cache 键 OFF。与出厂 runtime 的 20 项特征串**逐项相等**（缺项 0）：`ARMADA_LINUX_MIRROR_V1` 1/1、`armada,boot-source` 1/1、`armada,root-medium` 1/1、`ext4` 2/2、`KSCFGR1` 2/2、`KSBOOTL1` 2/2、`ARMUPD1` 2/2、`VNDRBOOT` 1/1、`AVB0` 1/1、`kshim,boot-timing-ms` 1/1、`kshim,mmu-early` 1/1、`boot-witness` 1/1、`ramoops` 8/8、`qcom,kaanapali` 2/2、`lenovo,baldur` 1/1（`ARMBTV1/ARMDEP1/novatek_ts_fw/nt36536` 两边都是 0）。候选镜像 `boot_a-r1aobs-disk.img` = `3f9bcb61…`（容器 `4e304c15…`），闸门 I1–I5 全 true | |
| R0.7b-3b | 2026-12-10 | **层3b（构料等同的 R1a-obs `e42736a6…`）上机**：自研 runtime 是否即插即用 + 拿触摸事实 | runtime `e42736a6…` → 镜像 `3f9bcb61…`（容器 `4e304c15…`） | 只写 `boot_a`（`boot_b` 仍 `88bb20d1…`） | 写入/读回一致（`ab258f99 → 3f9bcb61`）；重启 **80 秒自动回到 ArmadaOS**（磁盘引导走通）；`/chosen` 里出现 `kshim,nvt-dt-v1`/`-bus`/`-clock-0`，解码器与原始 hexdump 交叉验证一致 | **PASS：自研 runtime 是出厂 runtime 的即插即用替身（这次有证据）** | |
| R1a-事实 | 2026-12-10 | 启动器眼中的**固件 DT** 触摸事实（首次实测） | — | 只读 | SE=`0x1a80000+0x4000`；bus compatible=`qcom,spi-geni`（Linux 侧是 `qcom,geni-spi`）；`pen-support`=真；reset=`gpio66 @ 0xf042004` ⇒ **固件里 TLMM 基址是 `0xf000000`，不是 Linux 侧的 `0xf100000`**；GCC=`0x100000+0x1f4200`；clocks=`[128]` 且名字是 `se-clk`（Linux 侧是 se=132 / ahb=133） | 已取到，见下条缺口 | |
| R1a-缺口 | 2026-12-10 | 解析器三处与固件 DT 对不上（R1b 之前必须修） | — | — | ① `spi-max-frequency` 在**父节点**（`tb323fu_android_touch.c` 早就知道并就地改 19.2M→4.8M），而 `touch_nvt.c` 只查子节点 ⇒ 上报 0 Hz；② 固件节点没有 `irq-gpios` ⇒ 上报 `int=none`（**当时推断错了**：`3eb91a92` 切出节点后确认固件用 `novatek,irq-gpio`，脚是 158，一直在那里）；③ pinctrl 解析出 `[66, 66]` 重复且没抓到 int 脚（Linux 侧是 158） | 待修（R1a-fix） |
| R0.7b-3b-确认 | 2026-12-10 | 层3b 的两条红线由用户实机判定 | — | 只读 | 用户回报：**启动器菜单正常显示**（自研 runtime 的 LVGL 菜单在真机渲染出来了，不只是默认项走通）、**Android 触屏照旧**（`CONFIG_KSHIM_TB323FU_ANDROID_TOUCH_4M8=y` 生效且没回归）；Android 侧自查 `verifiedbootstate=green`、`flash.locked=1`、`slot_suffix=_a`，`su` 上下文 `u:r:magisk:s0`；两侧都读到 `boot_a`=`3f9bcb61…`（= 层3b 候选，无漂移）、`boot_b`=`88bb20d1…`（未动） | **PASS（层3b 全面成立）** | |
| R1a-fix | 2026-12-10 | 解析器改按**固件命名**读事实，观测记录升 v2（离线 + 预置，未刷） | runtime `54d0ff80d355fa3eaec19e8dc87037dbf11a91c1ae2f8371074f204ce84fdf0c` → 镜像 `boot_a-r1afix.img` = `a7dbca0b39329269e9ab4212da9dbb4588a6dfe6ee8e6063c0c13a6646a90381`（容器 `d3bd720c…`） | 不写（板上仍是层3b `3f9bcb61…`，已复核无漂移） | **三处缺口的根因都是一条**：解析器假设 Linux 侧命名。① 中断：固件写 `novatek,irq-gpio=<…0x9e 0x2001>`（**gpio158 一直都在**，不是要从 `interrupts`/pinctrl 找），层3b 只查 `irq-gpios` 才报 `int=none`；② `spi-max-frequency` 只在 SE 节点（19.2M），现在父子各读一格并记生效值；③ `[66,66]` 是 `tp_reset_gpio` 这个 state 把 `mux{}`+`config{}` 拆开、两处都写 `gpio66`，按 state 子树遍历（`fdt_first_subnode` 递归、深度≤3，不再顺 `fdt_next_node` 扫到兄弟 state）+ 按引脚去重。顺手补 R1b/R2 要的既有事实：TLMM base `0xf000000`/217 脚、`novatek-mp-criteria-609F` 的 X_Channel=30 Y_Channel=48 IC_*_CFG_SIZE=30/48。`/chosen` 记录追加 11 格→**40 格 v2**（`kshim,nvt-dt-v2`，v1 的 29 格顺序不动），解码器先试 v2 再退 v1，**已拿板上现存 v1 实测解出**（version 1 / se 0x1a80000+0x4000 / rst 66 @ 0xf042004 / 128:se-clk）。闸门：`build/r1afix` 4 MiB+0 未决符号+5 个 `*:BOOL=OFF`；**新增 `boot/runtime-feature-diff.py`**，19 项特征与出厂 `TB323FU.bin` 逐项相等（缺项 0、新增 0）；`boot-shim-swap.py` I1–I5 全 true，`verify` 对板上层3b 镜像 `structural_equivalent=true`、槽外逐字节相同 | 离线 PASS / 上机 PENDING | `e17cf67b` |
| 层4（R1a-fix） | 2026-12-10 | **把修好的解析器刷上机**：三处缺口是否在真机上按固件命名读出全部事实 | runtime `54d0ff80…` → 镜像 `a7dbca0b…`（容器 `d3bd720c…`） | 只写 `boot_a`（Android 侧 `by-name/boot_a`，写 0.124 s / 774 M/s；`boot_b` 仍 `88bb20d1…`） | 写前 live=`3f9bcb61…` 无漂移 → 写 → **整分区读回 = `a7dbca0b…` 与候选一致**；`adb reboot` 后 **60 秒回到 ArmadaOS**；重启后 ArmadaOS 侧再读 `boot_a` 仍是 `a7dbca0b…`（更新器没动它）。`/chosen` 现在是 **`kshim,nvt-dt-v2`**（40 格），解码逐条命中预测：`SE 0x1a80000+0x4000`、bus `qcom,spi-geni`、**`spi speed 19200000 Hz`（bus 格 19.2M、child 格 0）** ← 层3b 报 0、**`int gpio158 @ 0xf09e004 flags 0x2001`** ← 层3b 报 none、`rst gpio66 @ 0xf042004 flags 0`、**TLMM `0xf000000` / 217 脚**、**pinctrl `[66]`（去重生效）**、**面板 `X=30 Y=48` / `IC 30×48`**、`clock 128:se-clk`、`GCC 0x100000+0x1f4200`（只记录不写） | **PASS（R1a-fix 全部兑现，无一条预测落空）** | `e17cf67b` + `a41314be` + `4bec3f63` |
| 层4-红线确认 | 2026-12-10 | 层4 的两条红线由用户实机判定 | — | 只读 | 用户回报：`adb reboot` 之后**启动器菜单仍在**、**音量键可以选择条目**、**Android 触屏正常**。也就是说自研 runtime（`54d0ff80…`）这一版：菜单渲染 ✓、按键输入 ✓、Android 侧 4.8M SPI 试验无回归 ✓ | **PASS（层4 全面成立，可作为后续轮的基线）** | |
| R1b（离线） | 2026-12-10 | 把 SM8850P/kaanapali 的 TLMM + GCC 事实落成**有出处的表**，并更正层4 那两个地址的含义 | 不改运行期代码（新增 `src/soc/kaanapali_hw.h` + `tests/kaanapali_hw_test.c`，`touch_nvt.h` 只改注释） | 不写 | **抓到一颗雷**：同一个引脚控制器在两棵树里基址不同 —— 固件/ABL 树 `pinctrl@f000000` compatible `qcom,canoe-tlmm` reg `0xf000000+0x202000`，upstream 树 `pinctrl@f100000` compatible `qcom,kaanapali-tlmm` reg `0xf100000+0x300000`，**中断都是 GSI 208** ⇒ 同一块。upstream 的 `PINGROUP()` 用 `REG_SIZE=0x1000`、`ctl_reg=0x1000*id`、`io_reg=+4`，所以真正的 CTL/IO 在 **固件基址 +0x100000** 那个 bank 里：层4 发布的 `0xf042004 / 0xf09e004` 是"固件树算出来的地址"，**比每个引脚寄存器低整整 1 MiB**，R2 写下去必然无效（与二代 SM8475 canoe 驱动那条 +0x100000 窗口完全同构）。正确值：gpio66 CTL `0xf142000` / IO `0xf142004`，gpio158 CTL `0xf19e000` / IO `0xf19e004`。表里同时钉下 SE 身份与 GCC：`spi@1a80000` = **QUPv4 wrap4 SE0**，vote 寄存器 `0x52018`（core bit24 / core_2x bit25 / **S0 bit26**），halt `0x23550 / 0x23564 / 0xa9004`，rcg `cmd_rcgr=0xa9014`，父源 map {TCXO 0, GPLL0_MAIN 1, GPLL0_EVEN 6}，19.2M = TCXO 不分频。**clock id 绝不能跨树翻译**：upstream 该 SE 是 `119 (GCC_QUPV3_WRAP4_S0_CLK)`，固件写 `128`，而 upstream 的 128 是 wrap4 **S4** 的 clk_src —— 拿 128 去查 upstream 表会挑错引擎。SE 总线四脚也从 Android 活 DT 里挖出来：gpio48/49/50/51 = `qup4_se0_l0..l3`（upstream 合并成一个 `qup4_se0`，mux 值都是 **1**），drive-strength 6、bias-disable | 离线 PASS（`kaanapali_hw_test` 在 `build/host-nosan` 连跑 20/20；`nvt_test` 同一目录 20/20） | 本轮提交 |
| R1c（上机） | 2026-12-10 | **只读**回读 R1b 表点名的 TLMM/GCC 格子：把"地址对不对"从推断变成测量 | runtime `7e661ea4…` → 镜像 `boot_a-r1c.img` = `89cadf0c2b52c3187df908ec6f623fae5544d01f4fd8eb71603ae25d268eb2c8` | 只写 `boot_a`（写前 live=`a7dbca0b…` 无漂移；`boot_b` 仍 `88bb20d1…`） | 写后整分区读回 = **`89cadf0c…`**；`adb reboot` 后 **75 秒回到 ArmadaOS**（15 次 load 没有卡住任何东西），重启后再读 `boot_a` 仍是 `89cadf0c…`。`/chosen:kshim,nvt-mmio-v1`(41 格) 真机读数：`gpio66 CTL 0xf142000=0x00000001 / IO=0`、`gpio158 CTL 0xf19e000=0x00000001 / IO=1`、`gpio48..51 CTL 0xf130000..0xf133000=0x00000801`（IO：48=1、49/50/51=0）、**GCC vote `0x152018=0x00000000`**、**branch halt `0x1a9004=0x88004000`**、rcg `0x1a9014=0x80000000`。⇒ 三条结论：① **+0x100000 的 bank 判断成立**——读出来是有结构的活寄存器（六个脚的值各不相同、halt 寄存器带 bit31/27/14 结构），不是全 0 浮值；② **SE 总线四脚在菜单期还是 mux=0（普通 GPIO）**，所以 R2 必须自己把 48/49/50/51 mux 到 `qup4_se0`（值 1），Android 是靠 vendor DT 给 SE 节点的 `pinctrl-0=<0x357..0x35a>` 自己改的，不会替我们提前弄好；③ **ABL 没打开 SE 时钟**：vote 三个位全 0，且 branch halt 的 bit31=1（clk-branch 语义 = halted）——两件独立读数互相印证 ⇒ R2 必须自己 claim 时钟（vote bit26 + 很可能还要 core bit24），这一层风险不能省。顺带抓到我自己表里一处位宽错：`PINGROUP` 12 个功能 ⇒ mux 字段是 `fls(11)=4` 位（CTL[5:2]），我原先按 11 位宽掩码，把 **bit11 = `egpio_present`** 读成"功能 512"；已改成 4 位宽并把 `0x801` 这条真值写进 `kaanapali_hw_test` 当回归 | **PASS（R1c 全部读数到位，R2 的两处未知都被消掉）** | `b3a6623b` + 本轮提交 |
| 层6a | 2026-12-10 | **启动器第一次写这台板子的引脚控制器**：SE 四脚 mux 的 poke-and-restore | runtime `5357b6257cc3755b53174af8893524883446e7f7cc5f458d99c95ba2f8c8ea74` → 镜像 `boot_a-l6a.img` = `f1f3bf9301e23a44a1f632672ce318fb8269e93ad0e00e0d21be63128d42d9ef` | 只写 `boot_a`（写前 live=`89cadf0c…` 无漂移；`boot_b` 仍 `88bb20d1…`） | 写后整分区读回 = **`f1f3bf93…`**；`adb reboot` 后 **60 秒回 ArmadaOS**（写 TLMM 没有卡住任何东西），重启后再读 `boot_a` 仍是 `f1f3bf93…`。`/chosen:kshim,nvt-mux-v1`(28 格) 实测：**refused=00 mismatch=00 unrestored=00**，四道全部 `asked=0x00000805 → read-back=0x00000805 → restored=0x00000801` ⇒ ① CTL 的 mux 位（CTL[5:2]）在这个启动阶段**确实可写**，写进去读得回来；② 只改那 4 位：`bit11 egpio_present`、`bit0 status` 等逐位保留（0x801→0x805 正好只差 bit2）；③ **原样恢复成功**，交给 Android 的板子和接手时是同一块。同 boot 的只读快照仍是 `0x00000801`（探针在快照之后才写），与恢复结论一致 | **PASS（"我们写它、它应答、我们再抹干净"这条链在真机上成立）** | `a1842c5a` + `9e6e056f` + `068f7a5f` |
| 层6b（离线） | 2026-12-10 | **启动器第一次动这台板子的时钟控制器**：wrap4 SE0 branch 的 claim-and-release，外加"两轮写之后再看一遍全部格子" | 待构料 | 计划只写 `boot_a` | 设计：① 先决条件两条 —— 本 boot 的只读快照必须存在且 `vote` 里 bit26 == 0（已经开着就是别人在用，一格都不写），快照点名的三个地址必须仍等于 `kaanapali_hw.h` 的表（表漂了就等于对着另一块寄存器动手）；② 写 `vote = before \| BIT(26)` 并读回（`vote_mismatch` 单独发布，不藏）；③ 在 **branch 自己的 halt 寄存器 `0x1a9004` 里等同一位 bit26**（upstream `gcc-kaanapali.c` 这条是 `BRANCH_HALT_VOTED` / `.enable_reg=0x52018` / `.enable_mask=BIT(26)` / `.halt_reg=0xa9004` ⇒ VOTED 分支看的是**同一个 enable 位**，不是经典的 bit31，**层5 台账里"确认 bit31 变 0"那句按此更正**），每轮 `delay(50)`、上限 64 次，绝不无限自旋；④ **无条件**把 `vote_before` 写回去，再等 bit26 落下（再 64 次上限）并读回 vote；⑤ rcg `0x1a9014` 前后各读一次、按两格发布（本轮**从不写** rcg，只证明没碰父源）。发布 `/chosen:kshim,se-clk-v1`（**16 格**：version/flags(6 位)/bit/polls/vote 地址+三个值/halt 地址+at-enable·seen(所有读到的或值)+after-restore/rcg before·after），另外新增 `/chosen:kshim,nvt-mmio-post-v1`（41 格，与原快照同布局）= 写轮跑完后用同一个 reader 把全部格子**再读一遍**，"什么都没留下"由两次独立测量对出来，而不是让探针自己给自己打分；解码器直接 diff 两份并列出仍然不同的格子 | 离线 PASS：`build/host-nosan` 新增 `tb323fu_se_clock_test` 连跑 **20/20**（覆盖 正常 ack+释放 / 慢 ack 慢释放 / 永不 ack 仍恢复 / 已开着则拒写 / 地址漂了就拒写 / 无快照不写 / 写不进去要报出来 / 导出 16 格往返 / **最终 fake 内存逐格 == 原值** / polls 有界）；`tb323fu_se_mux_test`·`nvt_test`·`kaanapali_hw_test` 各 **20/20**；全量 nosan **84/88**，4 条失败仍是 STAR_CHART 既有那四条（`lvgl_test`/`lvgl_hdk_test`/`menu_modern_test`/`tb323fu_menu_test:CheckGlyphs`，来自 upstream/main，本分支没碰菜单代码）。解码器改动已在合成 `/chosen` 上验过三条路径：正常解出、post 与原快照全等 ⇒ "every cell reads exactly as it did before"、故意把 `cs.CTL` 留在 `0x805` ⇒ 能点名列出残留格子 | 本轮提交 |
| 层6b（上机） | 2026-12-10 | **启动器第一次动这台板子的 GCC**：SE0 时钟分支 claim-and-release 的真机读数 | runtime `cbcbeec9b4d911612759580936b8a757e94156dabc20be425d27f0e933391c6a` → 镜像 `boot_a-l6b.img` = `b98ccb4b908acb794820c3d312cc5ffae58bcafdd5a32e82c907deb260cf4cb9` | 只写 `boot_a`（写前 live=`f1f3bf93…` 无漂移；`boot_b` 仍 `88bb20d1…`） | 写后整分区读回 = **`b98ccb4b…`**；`adb reboot` 后 **约 75 秒回 ArmadaOS**（写 GCC 没有卡住引导），重启后再读 `boot_a` 仍是 `b98ccb4b…`、`boot_b` 仍是 `88bb20d1…`。`/chosen:kshim,se-clk-v1`(16 格) 实测：`bit=26 polls=64 flags=ack_cleared,restored_ok`、**vote `0x152018`: before=`00000000` asked=`04000000` read-back=`04000000`** ⇒ ① **vote 是普通 RW**：写进去读得回来，撤票后读回 `00000000`。② **我抄来的"应答位"判据被真机否掉**：64 次轮询 ≈ 3.2 ms 内 halt `0x1a9004` 的 **bit26 一次都没出现**（`seen=88004000`，65 次读数一模一样）。③ 但**撤票后紧接着那一次读**同时看到 branch halt=`08004000`（**bit31 由 1 掉到 0**）和 rcg `0x1a9014`=`00000000`（**bit31 halt_ctl 也掉到 0**）⇒ 我们投的那一位**确实驱动了这条 branch 和它的父 RCG**，只是真正的"开着"标志是 **halt/rcg 的 bit31 == 0**（经典 BRANCH_HALT 形式），而且**从投票到状态可见的延迟 > 3.2 ms**（64 次没等到，恰好在撤票后那次读里露头）。④ **恢复由两次独立测量证明**：`kshim,nvt-mmio-post-v1`(41 格) 与写前快照**逐格相同**（六个 CTL/IO + halt `88004000` + rcg `80000000` + vote 0）——`08004000→88004000` 那次回升是硬件自动门控做的，我们从没写过 halt/rcg。⑤ 同 boot 的层6a mux 结论不变（四道全 ok） | **PASS（写 GCC 安全、可恢复、可证明无残留），但结论里带一条必须改的判据：6b-fix 要 poll 的是 halt bit31==0，预算要放大到 ≥20 ms** | `74917664` + 本轮提交 |
| 层6b-fix（离线） | 2026-12-10 | **只改一件事**：把"分支应答"的判据从 bit26 换成 **halt bit31==0**，并把等待预算从 64×50 µs 提到 **400×50 µs ≈ 20 ms** | 待构料 | 计划只写 `boot_a` | 为什么改：层6b 真机否掉了我抄来的语义（见上一行 ②/③）。这轮的产出是一个**数**——`polls_at_ack`：从投票到 `halt bit31` 清零要等多少次 50 µs，R3 第一次真用时钟时要靠它决定"多久之后才准碰 SE 寄存器"。改动面：① `kaanapali_hw.h` 钉下 `KSHIM_G5_GCC_BRANCH_HALT_BIT=31` / `KSHIM_G5_GCC_RCG_HALT_BIT=31` 与"实测的 halted 形状"两个常量，并给出 `kshim_g5_gcc_branch_running()/rcg_running()` 两个判据函数（注释里写清：upstream 的 `BRANCH_HALT_VOTED` 只告诉我们**往哪个寄存器投票**，不告诉我们**哪一位是答案**）；② 新增**第三条先决条件**：本 boot 快照里 halt bit31 已经是 0（分支已经为别人开着）⇒ 拒写，新 flag `already_running`；③ ack 成功时顺手读一次 rcg（`rcg_at_ack`），证明父源跟着 branch 一起起来、而我们仍然没写过它；④ 记录 `polls_at_ack` / `polls_at_release`（没发生就发 `0xFFFFFFFF`，不当 0 处理）；⑤ 导出记录升 **v2（20 格）**：v1 的 16 格顺序**不动**，追加 status_bit / polls_at_ack / polls_at_release / rcg_at_ack，解码器先试 v2 再退 v1，且解到 v1 时明确标注"这份 runtime 盯的是自己的投票位，结论不可信" | 离线 PASS：`tb323fu_se_clock_test` 重写成**按真机行为建模的 fake**（投票 ⇒ 隔 N 次等待后 halt **和 rcg 的 bit31 一起清零**；撤票 ⇒ 隔 M 次等待后回来），20/20 覆盖 正常 ack+释放 / **200 次(10 ms)才应答也必须等到并记数** / 永不应答仍恢复且 `polls_at_ack==NEVER` / 已投票拒写 / **已运行拒写** / 地址漂移拒写 / 无快照不写 / 写不进去要报出来 / 导出 **20 格**往返（含 status_bit=31 与两个 poll 计数）/ **最终 fake 内存逐格==原值**；`kaanapali_hw_test` 加了钉住"halted vs running 两个实测形状 + 判据函数"的断言，20/20；`mux`/`nvt` 各 20/20；全量 nosan **84/88**（失败的仍是 STAR_CHART 四条既有缺字）；解码器在合成 `/chosen` 上验过 v2 / v1 回退 / absent 三条路径 | 本轮提交 |
| 层6b-fix（上机） | 2026-12-10 | 把时钟应答判据换成 halt **bit31**、预算提到 20 ms，并把"等多久"发布成数据 | runtime `80cd411a732d0371b119811c384079cab97c616ede62fb11ce46c01743bf604f` → 镜像 `boot_a-l6bfix.img` = `1d2849bcd4788e3837fad8dd246012c3daeb345505afb647bbe634ad815ac497` | 只写 `boot_a`（写前 live=`b98ccb4b…` 无漂移；`boot_b` 仍 `88bb20d1…`） | 写后整分区读回 = **`1d2849bc…`**；`adb reboot` 后 **约 80 秒回 ArmadaOS**（20 ms 预算没有把引导拖慢），重启后 `boot_a` 仍是 `1d2849bc…`、`boot_b` 仍是 `88bb20d1…`。`/chosen:kshim,se-clk-v2`(20 格) 真机读数：`flags=enabled_ack,ack_cleared,restored_ok`、`vote 0x152018: 00000000 → asked 04000000 → read-back 04000000`、`polls=2 polls_at_ack=1 polls_at_release=2`、`halt: at-enable=88004000 → (等 1 次)running → after-restore=08004000 → (再等 1 次)88004000`、**`rcg_at_ack=00000000`**（父源跟着起来，我们仍没写过它）、`rcg_after=80000000`、**post 快照 41 格与写前逐格相同（left_behind 为空）**。⇒ ① **判据对了**：这条 branch 的"开着"就是 halt bit31 == 0，投票后 **≈1 次 50 µs 等待**就清，撤票后**再过 ≈1 次等待**才回到 halted（撤销不是瞬时的）；② 与层6b 的读数**并不一致**：那次 65 次读（3.2 ms）里 bit31 全程是 1，直到撤票后才看到 0 —— 同一份快照、同一段代码、只换了盯哪一位。**所以 status 的可见延迟不是一个稳定的数**（像是有慢采样/滞后），R3 的纪律必须是 **poll 到有界预算为止**，不能"固定 delay 一下就信"；③ `left_behind` 为空是本轮最硬的证据：写 GCC 之后，TLMM 六格 + halt + rcg + vote 全部读回原值 | **PASS（判据修正成立；R3 拿到了"要 poll、预算 ≥20 ms"这条纪律，而不是一个可以照着 sleep 的常数）** | `a13b8fb6` + 本轮提交 |
| 层6c（离线） | 2026-12-10 | **第一次往引擎里面看**：claim 时钟 → 只看 branch 自己说"已供电" → 读 SE 的 15 个 GENI 格子 → 归还时钟 | 待构料 | 计划只写 `boot_a` | 为什么要这一轮：R2 要配 SE，而三件事现在全靠猜 —— ① 这块引擎的 GENI 固件是什么家族（决定 SPI 配置寄存器在不在 0x224/0x230/0x25c/0x268 这套偏移上）；② `SE_GENI_DMA_MODE_EN`(0x258) 是不是已经被谁打开（二代上 DMA 挂着的 SE 被非 Linux 上下文碰过会复位 SoC）；③ 主/从命令引擎是不是空闲(0x604/0x634)、FIFO 里有没有东西(0x800/0x804)。实现：把层6b 的 claim-and-release 拆成 `kshim_se_clock_claim()`/`kshim_se_clock_release()` 两半（`probe()` = 两半串起来，语义不变），新增 `src/dt/tb323fu_se_observe.c`：claim → **再读一次 halt，只有 bit31==0 才允许读 SE**（这一族对没供电的 GENI 块发 load 是有名的总线挂死风险，所以"我们投过票"不构成读取许可，"它自己说开着"才构成）→ 读 15 格（偏移全部有出处：upstream v7.3-rc4 `include/linux/soc/qcom/geni-se.h` sha `30f381b6…` + `drivers/spi/spi-geni-qcom.c` sha `729cfb39…`，并与 CrDK `DebugUartLib` 独立使用的 0x68 + bits15:8 互证）→ **每条路径都 release**。SE 只读不写，且 API 层面就不接受 writer 之外的写路径。新增 `KSHIM_TB323FU_SE_OBSERVE`（依赖 SE_CLOCK_PROBE），开它就用 observe 取代独立的 claim-and-release 探针，`kshim,se-clk-v2` 照旧发布。新记录 `/chosen:kshim,se-obs-v1`（**38 格**：version/flags(CLAIMED·BRANCH_RUNNING·NO_READS·BAD_SE)/se_base(64)/polls_at_ack/polls_at_release/halt_at_read/reads + 15×(offset,value)），解码器把 fw_rev 的 protocol 字段、dma_mode、cmd 是否 idle、rx_fifo 字数都翻译成人话 | 离线 PASS：新测试 `tb323fu_se_observe_test` **20/20**，fake 里**单独计数对 SE 地址的 load**，钉住四条：① 正常路径读满 15 格且 `EngineWrites==0`、时钟归还（vote/halt/rcg 全回原值）；② **claim 成功但 branch 永不应答 ⇒ 一格都不读**（`EngineReads==0`）而票仍撤掉；③ branch 已被别人供电 ⇒ 照读，但**一次投票写都不发生**；④ DT 给的 SE 窗口不够大 ⇒ `bad_se` 且仍归还时钟。`tb323fu_se_clock_test`/`mux`/`nvt`/`kaanapali_hw` 各 20/20；全量 nosan **85/89**（失败的仍是 STAR_CHART 四条既有缺字）。解码器在合成 `/chosen` 上验过 se-obs 正常/absent 两条路径 | 本轮提交 |
| 层6c（上机） | 2026-12-10 | **第一次往引擎里面看**：claim 时钟 → branch 说"已供电" → 读 SE 的 15 格 → 归还 | runtime `084a9129636a41e5d8c273e9e9326851d8a4b7615aff0282ec31a1ba7924631d` → 镜像 `boot_a-l6c.img` = `7edf58734394286003ca012f981d11579485fcdde6bbdbd5d4d09e78041a244e` | 只写 `boot_a`（写前 live=`1d2849bc…` 无漂移；`boot_b` 仍 `88bb20d1…`） | 写后整分区读回 = **`7edf5873…`**；从 ArmadaOS 侧 `reboot` 后 **约 85 秒回 ArmadaOS**（对 SE 发 15 次 load 没有挂总线），重启后 `boot_a` 仍是 `7edf5873…`、`boot_b` 仍是 `88bb20d1…`。`/chosen:kshim,se-obs-v1`(38 格) 真机读数（`flags=clock_claimed_by_us,branch_running_at_read`、`halt_at_read=08004000`、`polls ack/release=1/2`、`reads=15`）：`+0x10 gen_cfg=0x48`、`+0x40 status=0`、`+0x60 clk_ro=1`、**`+0x64 ifdis_ro=1`**、**`+0x68 fw_rev=0x00000102` ⇒ protocol=1=GENI_SE_SPI、fw=2**、`+0x224 cpha=0`、`+0x230 cpol=0`、**`+0x258 dma_mode=1`**、`+0x268 wlen=0`、`+0x604 m_cmd=0`、`+0x610 m_irq=0`、`+0x634 s_cmd=0`、`+0x640 s_irq=0`、`+0x800 tx_fifo=0`、`+0x804 rx_fifo=0` ⇒ 五条结论：① **这块 SE 已经装载 SPI 协议微码**（protocol 字段 = 1，对照 upstream `enum geni_se_protocol_type` 与 CrDK `QUPV3_SE_TYPE` 完全一致），不需要 `geni_load_se_firmware`；② **它现在处于 DMA 模式**（`SE_GENI_DMA_MODE_EN`=1），并且 `GENI_IF_DISABLE_RO` 的 `FIFO_IF_DISABLE` 同时为 1 —— upstream `geni_se_io_set_mode()` 要走 FIFO 前正是**先清 0x258 这一位**，所以"清 DMA_MODE_EN ⇒ 重新使能 FIFO 接口"是 R3 要写的第一格，也是可写的（0x258 是可写寄存器）；③ 厂商 Android 走的是 **GPI DMA**：活 DT 里 `spi@1a80000` 有 `dmas=<0x350 …>` / `dma-names="tx","rx"`，0x350 = `gpi-top@0x1a00000`（12 个 GPII、`qcom,gpii-mask=0x1e`、`qcom,gpi-ee-offset=0x10000`）⇒ 我们**不照抄**（SMMU + GPI 环代价太大），但**handoff 前必须把 0x258 写回 1**，否则可能把 Android 的触摸驱动从它预期的模式里拽出来；④ 引擎**干净空闲**：两个命令引擎都是 0、IRQ 都空、FIFO 都空、SPI mode 0（CPOL=CPHA=0）、word length 未配置 ⇒ 从这里起步不用先做复杂的复位/清场；⑤ 时钟证据与层6b-fix 一致（ack 1 次 / release 2 次），**post 快照仍逐格相同** | **PASS（R3 的三条未知消掉两条半：微码已在、模式要我们切、引擎是空的；剩下"清 0x258 后 FIFO 真能不能用"必须用一次写来回答）** | `0aa2db75` + 本轮提交 |
| 层6d（离线） | 2026-12-10 | **第一次往引擎里写一个字**：借 `SE_GENI_DMA_MODE_EN`(0x258) 的 bit0 看清 FIFO 接口跟不跟着模式走，然后把原字节还回去 | 待构料 | 计划只写 `boot_a` | 设计（`src/dt/tb323fu_se_mode.c` + `/chosen:kshim,se-mode-v1`，12 格）：① **basis 是本 boot 层6c 的引擎读数**（不是记忆里的表）：0x258 与 0x64 必须在 se-obs 里出现过，且当时 bit0==1；否则 `refused`，连时钟都不去 claim。② claim 时钟（复用层6b 的 claim/release 两半），**只有 branch 自己说 bit31==0** 才继续，否则一格不写、票照还。③ 写之前**再读一次 0x258**：与层6c 看到的值不同 ⇒ 有别人在开这台引擎，拒写。④ 写 `val & ~BIT(0)` → 读回 → 读 0x64（`fifo_cleared` 就是本轮要的结论）→ **无条件写回原值** → 再读 0x258 与 0x64（`restored_match` / `fifo_restored`）→ 还时钟。别的都不碰：不动 IRQ 使能、不发命令、不建 DMA 环。⑤ 解码器直接给判决：跟着掉 ⇒ "PIO 路是开的"；不跟着掉 ⇒ "PIO 此路不通，按厂商 GPI DMA 规划" | 离线 PASS：`tb323fu_se_mode_test` **20/20**，fake 按**两种硬件行为**各跑一遍（FIFO 跟模式走 / FIFO  stubborn 不动），钉住：正常路径只有**两次**引擎写（借 + 还）且结束时 `0x258==1`/`0x64==1`/vote==0/halt 回 halted；格子漂移 ⇒ **一次引擎写都不发生**（票照还）；未供电 ⇒ 同上；没有层6c 读数或本来就不在 DMA 模式 ⇒ **连票都不投**；导出 12 格往返。**顺带抓到一处只有全量测试才会抓的错**：`main.c` 里我插 `#if/#endif` 时漏了一个 `#endif`（`error: unterminated #if`），aarch64 之外的主机测试目录不编 main.c，是 `android_touch_profile_test`（它按 defconfig 真编 main.c）逮到的 ⇒ 规矩补一条：每轮跑**全量 ctest**，不能只跑自己那几条。全量 nosan **86/90**（失败仍是 STAR_CHART 四条既有缺字） | 本轮提交 |
| 层6d（上机） | 2026-12-10 | **第一次往引擎里写一个字**：借 0x258 的 DMA_MODE_EN 位，看 FIFO 接口跟不跟着模式走 | runtime `a0529d21e89661a93b428276c3738aac8eb0b3a12a4cfc1b2ad1803a7f3784a3` → 镜像 `boot_a-l6d.img` = `59b82fc8008d7e29ee176698eb78d6789df1e7484eec66f067bf1579dff5da42` | 只写 `boot_a`（写前 live=`7edf5873…` 无漂移；`boot_b` 仍 `88bb20d1…`） | 写后整分区读回 = **`59b82fc8…`**；`adb reboot` 后 **约 85 秒回 ArmadaOS**，重启后 `boot_a` 仍是 `59b82fc8…`、`boot_b` 仍是 `88bb20d1…`。`/chosen:kshim,se-mode-v1`(12 格) 真机读数：`flags=attempted,clock_claimed,branch_running,readback_match,restored_match,fifo_restored`、**`SE+0x258: before=1 → asked=0 → read-back=0 → restored=1`**、**`SE+0x64: before=1 → while=1 → after=1`**、`polls_at_ack=1`，**post 快照逐格相同**。⇒ 答案是否定的，而且是有价值的那一种：① **0x258 是可写的普通 RW 单元格**（写 0 读回 0、写回 1 读回 1），启动器对引擎内部寄存器的写能力成立；② **清掉 DMA_MODE_EN 并不会让 `GENI_IF_DISABLE_RO` 的 FIFO_IF_DISABLE 掉下来**（三次读都是 1）⇒ "清模式位 ⇒ FIFO 接口回来"这条 upstream 顺序**在 SM8850P 上不成立**，光靠 SE+0x258 打不开 PIO 路；③ 但 `GENI_IF_DISABLE_RO(0x64)` 是**只读状态**，而 upstream `qcom-geni-se.c` 里另有一套 **可写**的 SE 接口控制格：`SE_GENI_CLK_CTRL 0x2000` / `SE_DMA_IF_EN 0x2004` / **`SE_FIFO_IF_DISABLE 0x2008`** —— 我们的 SE 窗口是 0x4000（DT 里 `reg=<0x1a80000 0x4000>`），这三个偏移正好落在**同一个 SE 窗口内**（而 DT 给的 wrapper 窗口只有 0x1ac0000+0x2000，装不下 0x2000+，所以它们几乎必然是"每 SE 一格"而不是"每 wrapper 一格"）⇒ **下一轮（层6e）就是把 SE+0x1000/0x2000/0x2004/0x2008 加进只读观测**，看清那块可写的 FIFO 开关现在是什么状态，再决定要不要 poke-and-restore 它；④ 本轮**没有留下任何东西**：0x258 回到 1、0x64 三次都是 1、post 快照与写前逐格相同、Android 侧接手时引擎仍在它预期的 GPI DMA 模式 | **PASS（写能力成立；PIO 假设被否掉，但下一步的落点从"猜"变成"SE+0x2008 这一格"）** | `c350239f` + 本轮提交 |
| 层6e（离线） | 2026-12-10 | 把引擎的**接口控制格**加进只读观测：`SE+0x1000 m_fw_rev` / `0x2000 clk_ctrl` / `0x2004 dma_if_en` / **`0x2008 fifo_if_dis`** | 待构料 | 计划只写 `boot_a` | 为什么：层6d 证明 `0x64 GENI_IF_DISABLE_RO` 只是**状态**、不跟 `0x258` 走，而 upstream `qcom-geni-se.c` 里那组**可写**的接口控制在 0x2000/0x2004/**0x2008**；DT 给 SE 的窗口是 `0x1a80000+0x4000`（装得下）、给 wrapper 的只有 `0x1ac0000+0x2000`（装不下）⇒ 落在 SE 自己窗口里。实现是纯扩展：`KSHIM_SE_OBS_COUNT` 15→**19**，`se-obs` 记录 **v1→v2（38→46 格）**，只在配对表尾部**追加**（v1 的前 38 格顺序一字不动，旧解码器仍读得出前 15 对）；解码器先试 v2 再退 v1，并给 0x2008 单独一句人话判决（"这就是可写的 FIFO 开关，它现在把 FIFO 关着" / "这里 FIFO 是开的"）。**一个 load 都不多写、不动任何别的格子** | 离线 PASS：`tb323fu_se_observe_test` 20/20（fake 里 19 个偏移全部点名核对，含新增四格；断言导出记录 **46 格**、`version==2`、`cells[8+2*18]==0x2008` 及其值；`branch 未供电 ⇒ EngineReads==0` 那条照旧成立）；`mode`/`clock`/`mux`/`nvt`/`kaanapali_hw` 各 20/20；全量 nosan 86/90（失败仍是 STAR_CHART 四条既有缺字）。解码器在合成 `/chosen` 上验过 v2 十九格、v1 回退、absent 三条 | 本轮提交 |
| 层6e（上机） | 2026-12-10 | 把引擎的接口控制格加进只读观测：`SE+0x1000/0x2000/0x2004/0x2008` | runtime `426c023085b3fdb3965456e25a0c5c02f5342b9e3eabc4ddffe6cedc19c28b07` → 镜像 `boot_a-l6e.img` = `beaed689f63b3861ad94adc0807f25921e2e02a04052a8bbc9b00fc572acdc8b` | 只写 `boot_a`（写前 live=`59b82fc8…` 无漂移；`boot_b` 仍 `88bb20d1…`） | 写后整分区读回 = **`beaed689…`**；`adb reboot` 后约 90 秒回 ArmadaOS，重启后 `boot_a` 仍是 `beaed689…`、`boot_b` 仍是 `88bb20d1…`。`/chosen:kshim,se-obs-v2`(46 格，19 对，`flags=clock_claimed_by_us,branch_running_at_read`、`halt_at_read=08004000`、`polls ack/release=1/2`)：新增四格 **`+0x1000 m_fw_rev=0x00000102`**（与 `+0x68` 同一数值 ⇒ SE 窗口这套布局自洽，protocol 仍是 1=SPI）、`+0x2000 clk_ctrl=0x00000001`（与只读镜像 `+0x60=1` 对上）、**`+0x2004 dma_if_en=1`**、**`+0x2008 fifo_if_dis=1`**；**post 快照 41 格与写前逐格相同（left_behind 空）** ⇒ 判决落定：FIFO 接口不是被 `0x258` 顺带关掉的，而是被 **`SE+0x2008` 这把可写的锁**明确关着的（`SE_DMA_IF_EN=1` 同时说明 DMA 接口是开着的）。⇒ 层6f 的动作确定：poke-and-restore `SE+0x2008` bit0，看 `+0x64` 与 FIFO 是否跟着活过来；若跟着活 ⇒ R3 走 FIFO/PIO；若不跟着活 ⇒ 只能按厂商的 GPI DMA 规划 | **PASS（R3 的分岔从"两处都猜"缩成"就这一格"** | `4f70f050` + 本轮提交 |
| 层6f（离线） | 2026-12-10 | **借第二把锁**：poke-and-restore 可写的 `SE+0x2008 SE_FIFO_IF_DISABLE`，同时盯着只读的 `+0x64` | 待构料 | 计划只写 `boot_a` | 这是 R3 架构的分岔点：如果 `0x2008` 清掉后 `+0x64` 的 FIFO_IF_DISABLE 跟着清 ⇒ FIFO/PIO 可用，R3 就能不碰 SMMU/GPI 环；如果仍不跟着清 ⇒ 只能按厂商的 **GPI DMA** 规划（代价：GCS/GPI 描述符环 + SMMU 上下文，风险大得多）。实现仍是 `src/dt/tb323fu_se_mode.c` 里同一次 claim 内的**第二次借还**：① basis 必须有本 boot 层6e 对 `0x2008` 的读数（没有 ⇒ `ctl_skipped`，只做原来的 0x258 借还）；② 写前**再读一次**，与本 boot 读数不同 ⇒ `ctl_moved`，不碰它；③ 读数 bit0 本来是 0 ⇒ `ctl_skipped`（已经开着，没必要证明）；④ 写 `val & ~1` → 读回 → **读 `+0x64`**（本轮要的结论）→ **无条件写回原值** → 再读回 + 再读 `+0x64`；⑤ 两次借还都做完才 release 时钟。记录 `kshim,se-mode` **v1→v2（12→18 格）**，v1 的 12 格顺序不动，尾部追加 `ctl_before/asked/readback/restored` + `ifdis_ctl_while/after`；flags 追加 6 位（含 `ctl_fifo_open` = 状态跟着开关活了） | 离线 PASS：`tb323fu_se_mode_test` 重写为**两个独立旋钮**的 fake（状态跟模式位吗 / 状态跟控制格吗），**四种组合都走**——因为本轮的意义就是事后能分辨是哪一种，而无论哪一种都必须把格子还回去；断言正常路径 `FakeSeWrites==4`（两次借还）、结束时 `0x258=1 / 0x2008=1 / 0x64=1 / vote=0 / halt 回 halted`；`0x2008` 漂移 ⇒ 一次都不写它（0x258 那对照做）；本来已开 ⇒ `ctl_skipped` 不碰；basis 里没有 `0x2008` 这一格（旧 runtime 的 se-obs）⇒ 只跳过半边。导出 18 格往返逐字段核对。全量 ctest 见本轮提交 | 本轮提交 |
| 层6f（上机） | 2026-12-10 | **借第二把锁成功**：清可写的 `SE+0x2008` ⇒ 只读 `+0x64` 的 FIFO_IF_DISABLE **跟着清了**，再原样还回去 | runtime `18a691464b3fc38d3d2893ae089c392d4147c733f9cccada6e761e39b7692f5c` → 镜像 `boot_a-l6f.img` = `f6ccd99b28c81e154732c7a0d65cb29862e8f694b4ad9bb4256d47fdcbd82ba2` | 只写 `boot_a`（本轮从 ArmadaOS 侧写；写前 live=`beaed689…` 无漂移；`boot_b` 仍 `88bb20d1…`） | 写后整分区读回 = **`f6ccd99b…`**；重启后约 85 秒回 ArmadaOS，`boot_a` 仍是 `f6ccd99b…`、`boot_b` 仍是 `88bb20d1…`。`/chosen:kshim,se-mode-v2`(18 格) 真机读数：`flags=attempted,clock_claimed,branch_running,readback_match,restored_match,fifo_restored,ctl_attempted,ctl_readback_match,ctl_restored_match,`**`ctl_fifo_open`**；`SE+0x258: 1→0→rb 0→back 1`；`+0x64` 在 0x258 清空期间 `1→1→1`（层6d 的否结论复现）；**`SE+0x2008: 1→0→rb 0→back 1`**；**`+0x64` 在 0x2008 清空期间 = 0，还原后 = 1**；`polls_at_ack=1`；**post 快照 41 格与写前逐格相同** ⇒ **判决：FIFO/PIO 在这块 SE 上是可达的** —— 只要把可写的 `SE_FIFO_IF_DISABLE(0x2008)` bit0 清掉，只读状态就承认 FIFO 接口开着（注意：**即使 DMA 模式 0x258 仍是 1**，FIFO 接口照样回来 ⇒ R3 不一定要动 0x258，这一点留给 R3 第一轮再测）。离岗前 0x2008 与 0x258 都必须写回原值 1，本轮已实测做得到 | **PASS（R3 的架构分岔落定：走 FIFO/PIO，不需要 GPI DMA 环与 SMMU）** | `270945e7` + 本轮提交 |
| 层7（离线） | 2026-12-10 | **第一次动面板自己的控制线**：给 reset（gpio66）打一个脉冲，途中读 int（gpio158）的 pad 电平，然后把两格都还回去 | 待构料 | 计划只写 `boot_a` | **先拆掉一颗自己埋的雷**（见「我犯过并被真机更正的错」最后一条）：原稿按 pinctrl-msm 老布局写 「IO bit1=输出使能、bit0=输出值」，而 kaanapali `PINGROUP()` 是 `in_bit=0 / out_bit=1 / oe_bit=9` —— **输出使能在 CTL bit9**，只写 IO 格的脉冲出不了芯片，读回却照样「成功」。改成 upstream `msm_gpio_direction_output()` 的两步：① 写 IO 锁存（bit1）② 再置 CTL bit9；三步时序 released(1 ms) → asserted(10 ms) → release（50 ms 后补一枪 int 采样）；③ 还原：先把 CTL 写回本 boot 原值（脚退回输入），再把 IO 写回原锁存值。**还原检查只比锁存位**：IO bit0 是 pad 实际电平、由板子写，不是我们的东西。先决条件（任一不过就**一格都不写**）：本 boot 有 reset+int 的读数；reset CTL 仍等于本 boot 读数且 mux==GPIO；IO 锁存位仍等于本 boot 读数（pad 电平漂了不算漂移）；**int CTL 也仍等于本 boot 读数且 mux==GPIO**（否则 IO bit0 不是我们看得懂的 pad，整个 int 观测就是假的）。发布 `/chosen:kshim,gpio-poke-v1`（**25 格**）：CTL found/driving/back、IO found + 三步 ask/读回 + 还原、int 四次 raw 电平（含 release 后 50 ms 那一枪）+ int CTL；flags 15 位把「锁存认了」与「pad 真动了」分开（`latch_*` vs `pad_*`）|**离线 PASS**：`build/host-nosan` 新增 `tb323fu_gpio_poke_test` 连跑 **10/10** —— fake 按寄存器语义建模：IO 读回 = 锁存位 + pad 位，pad 位在 OE 置起时跟锁存、OE 清零时跟板子；起点用层1c 的真值 CTL `0x00000001`/IO 0、int CTL `0x00000001`/IO 1。用例：正常脉冲（4 次 IO 写 + 2 次 CTL 写、int 一格不写、延时恰好 1+10+50 ms、两格都还原）/ **pad 不跟时的诚实上报**（锁存全 ok、pad 位全错 ⇒ 判决行说是驱动能力问题）/ reset mux 已归 QUP ⇒ 拒写 / **int mux 已归 QUP ⇒ 也拒写** / CTL 漂 ⇒ 拒写 / 锁存位漂 ⇒ 拒写 / **pad 电平漂 ⇒ 不拒**（它不归我们）/ int 槽没读数 ⇒ 拒写 / 无快照 ⇒ 拒写 / 导出 25 格逐字段往返。同目录 `kaanapali_hw_test`·`nvt_test`·`tb323fu_se_mux_test`·`tb323fu_se_mode_test`·`tb323fu_se_observe_test` 各 **10/10**；全量 nosan ctest **87/91**，四条失败仍是 STAR_CHART 既有那四条。解码器三条路径已在合成 `/chosen` 上验过（pad 跟着走 / 格子认了 pad 不跟 / refused），并给一句话判决。板上不动：`boot_a` 仍是层6f `f6ccd99b…` | 本轮提交 |
| 层7（上机） | 2026-12-10 | **第一次真驱动面板的 reset 脚**：CTL bit9 开输出、IO 锁存打脉冲，看 pad 跟不跟、int 回不回话 | runtime `6d64055d022b6d9861030b3b821f6b96d48b23a4af7e0b7d5fb5f74ff6ff4af6` → 镜像 `boot_a-l7.img` = `6eb7148ca73942741c6edc5f2a0ccb1734c1a62b214fb907e497a234c72bbf5f`（容器 `3221a3f5…`，槽外逐字节相同、I1–I5 全 true） | 只写 `boot_a`（**本轮从安卓侧 root 写**：写前 live=`f6ccd99b…` 无漂移；`boot_b` 仍 `88bb20d1…`） | 写 96 MiB / 0.055 s（1.7 GB/s）→ **整分区读回 = `6eb7148c…`** 与候选一致；重启后约 90 秒回 ArmadaOS，ArmadaOS 侧独立再读 `boot_a` 仍是 `6eb7148c…`（更新器没动）、`boot_b` 仍 `88bb20d1…`。`/chosen:kshim,gpio-poke-v1`(25 格) 真机读数：`flags=attempted,oe_set,latch_high,latch_low,latch_release,`**`pad_high,pad_low,pad_release`**`,latch_restored,ctl_restored,int_ctl_stable,int_high`；`gpio66 CTL 0xf142000: found=00000001 → driving=00000201（bit9 置起）→ back=00000001`；`IO 0xf142004: found=0 → released ask 2 读回 3（锁存=1 **pad=1**）→ asserted ask 0 读回 0（pad=0）→ release 读回 3（pad=1）→ 还原 0（pad 回到 0）`；`int gpio158 IO 0xf19e004：五次采样全 1`（released/asserted/release/+50 ms/after_restore）；**post 快照逐格与写前相同**（41 格，含这两个脚的 CTL/IO） ⇒ **判决：① CTL bit9 在这个阶段可写、可还 —— 启动器能把脚变成输出；② pad 真的跟着锁存走 —— reset 脉冲出到了线上（R2 的时序可以按它排）；③ reset 释放后 50 ms 内 int 没有可依赖的边沿 ⇒ 先按轮询排（**层7b 把这条降级为「未使能下的观测」**） | **PASS（R2 的前半成立：能驱动、能还原）；「中断指望不上」被层7b 降级** | `130cf10c` + 本轮提交 |
| 层7b（离线） | 2026-12-10 | **同一次脉冲，纯只读**：TLMM 的中断格在**未使能**时锁不锁边沿 | 待构料 | 计划只写 `boot_a`（基座 = 层7 `6eb7148c…`） | 层7 只采到五个 int 点，「没看见」有两种解释：**面板真没动** 或 **TLMM 在未使能时不锁存**。本轮不加任何写，只把两脚的 `INTR_CFG(CTL+8)` / `INTR_STAT(CTL+0xC)` 前后各读一遍（upstream `PINGROUP()`：`intr_raw_status_bit = 4`、`intr_status_bit = 0`、`intr_enable_bit = 0`），并**同时读对照脚 gpio66 自己的** `INTR_STAT` —— 那根线的边沿是层7 已证明由我们亲手打在 pad 上的，它亮不亮正好把上面两种解释分开。再加 16 次 × 2 ms 的 int 突发采样（只报 low/high/transitions 三个汇总数，不堆格子），别让短脉冲藏在两个采样点中间。导出 `kshim,gpio-poke-v2`（**43 格** = v1 的 25 格顺序不动 + 追加 18 格：int INTR_CFG 地址+前后、int INTR_STAT 地址+四次、对照脚 CFG 前后 + STAT 前后、突发汇总 4 格），flags 追加 9 位（`int_stat_changed`·`int_raw_before/after`·`rst_stat_changed`·`rst_raw_before/after`·`int_cfg_untouched`·`rst_cfg_untouched`·`burst_edge`）|**离线 PASS**：`tb323fu_gpio_poke_test` 连跑 **20/20** —— fake 把**两个锁存各自做成独立旋钮**（对照脚锁不锁 / 观测脚锁不锁 / 面板有没有说话），四种组合全走：`control_latches_but_observer_quiet`（⇒ 真没动）、`observer_latches_too`（⇒ 面板回话了）、`no_latch_visible_still_restores`（⇒ 不许假装成否证，照样把两格还原）、`burst_catches_a_short_pulse`（⇒ 五个单点全高、突发抓到 8 low/8 high/7 边沿）。断言：`INTR_CFG`/`INTR_STAT` **一次都没被写**（`IllegalWrites==0`）、raw 锁存不清 ack 所以还原后仍置位（这是"锁存"的定义）、延时 = 1+10+50+16×2 = 93 ms、43 格导出逐字段往返、v1 那 25 格语义不变。同目录相关测试各 10/10；全量 nosan **87/91**（四条 STAR_CHART 既有）。解码器先试 v2 再退 v1，四条路径（面板回话 / 只有对照脚亮 / 两个都没亮 / v1 无中断格）都在合成 `/chosen` 上验过并给一句话判决。板上不动：`boot_a` 仍是层7 `6eb7148c…` | 本轮提交 |
| 层7b（上机） | 2026-12-10 | TLMM 的中断格在**未使能**时锁不锁边沿（纯只读 + 对照脚） | runtime `9952944512e693fe0ebb91ac6eb373c81249a66cc085d5c3ae4b34b64505262e` → 镜像 `boot_a-l7b.img` = `2823bedb556d4875413f930b37142218bf670cc9ad7ca8aa575d9ddd68296b65`（容器换槽、I1–I5 全 true、`verify` 槽外逐字节相同；**候选 sha ≠ 上一轮 sha** 这条闸门本轮起生效） | 只写 `boot_a`（安卓侧 root，写前 live=`6eb7148c…` 无漂移；`boot_b` 仍 `88bb20d1…`） | 写 96 MiB / 0.055 s → **整分区读回 = `2823bedb…`**；约 100 秒回 ArmadaOS，ArmadaOS 侧独立再读仍是 `2823bedb…`、`boot_b` 仍 `88bb20d1…`。`/chosen:kshim,gpio-poke-v2`(43 格) 真机读数：层7 的三格结论**逐位复现**（CTL `00000001→00000201→00000001`、IO `found 0 → 3(pad 1) → 0(pad 0) → 3(pad 1) → 还原 0`、post 快照逐格相同）；新增：`burst n=16 low=0 high=16 edges=0`（50 ms 窗口里连一次抖动都没有）；**两脚 INTR_STAT 全程 0**（before/at_release/after_window/after_restore，raw bit4 从未置位）——**包括我们自己打在 gpio66 上的那个边沿也没被锁存**；`INTR_CFG` 前后逐位相同（`int_cfg_untouched`、`rst_cfg_untouched`，一次都没写），并且顺手读出**两脚中断是配过但没使能**：gpio158 `INTR_CFG = 0x00000742`、gpio66 `= 0x00000702` ⇒ bit0(enable)=**0**、bit1(polarity)=1、bit6(wakeup_present)=1 只有 158 有、target 字段 bit[10:8]=0b111 ⇒ **未使能 ⇒ TLMM 不锁存**（与 upstream 只在使能后才看 status 的做法一致） ⇒ 判决走第三岔：**层7 的"int 不回话"只是"未使能下的观测"，不是否证** | **PASS（方法有效、结论是"分不清但有机制解释"）：未使能的 TLMM 不锁边沿；要让 int 有意义，必须先对面板说话** | `a46fb2c0` + 本轮提交 |
| 层8（离线，R2a） | 2026-12-10 | **让这台引擎真的走完一条 FIFO 命令**——用 SPI **回环**，不碰任何脚、不碰面板 | 待构料 | 计划只写 `boot_a`（基座 = 层7b `2823bedb…`） | R2 之前最后一个"我们其实不知道"的环节不是面板，是**这台 SE 肯不肯按 FIFO 跑完一条命令**。把它和面板分开测：`SPI_GENI_SE_LOOPBACK(0x22c)` 让字节只在引擎内部转 ⇒ 四根总线脚不用 mux、reset 不用碰、板上什么都看不见。驱动侧不自己造轮子：**CrDK 的 `CrGeniInit/CrGeniSpiTransfer/CrGeniQuiesce`**（`CRDK_GENI` 由 `CONFIG_KSHIM_TOUCH=y` 打开，`qcom_bus.h` 早就把它绑成 `kshim_spi_transfer`）——它是纯 FIFO/PIO、只轮询本地 IRQ、不碰 GIC/DMA。顺序：claim 时钟 → 开 `SE+0x2008`（**CrGeniInit 会先看 `+0x64`，关着就直接 UNSUPPORTED**，所以必须按层6f 的顺序）→ Init → 置回环位 → 4 字节 TX+RX（`5a a5 12 34`，非对称，回环不可能是巧合）→ Quiesce → **自己补还 `FORCE_DEFAULT_REG(0x20)`**（CrDK 写它却不保存，这是个会漏的模式位）→ 还 0x2008 → release 时钟。交还是**测**出来的：27 格（CrDK 存的 26 + 0x20）逐格与本 boot 写前比对，命令残渣那 6 格（M_CMD0/M_CMD_CTRL/M_IRQ_STATUS/S_CMD_CTRL/TX_LEN/RX_LEN）只发布不判定 ——任何 SPI 驱动都会留那些。speed 2.4 MHz（divisor 8），刻意低于 19.2M 与 4.8M 试验值 | **离线 PASS**：`tb323fu_se_bus_test` 连跑 **12/12**，fake 是一台**引擎**不是脚本：命令由 M_CMD0 闩住、CS 先起、watermark 泵、FIFO 窗口进出；并且把**层6f 的因果规则写进模型**（`+0x64` 跟随 0x2008），于是"Init 前必须先开锁"变成可测而不是假设；回环只吐**已经发出去**的字节，echo 不能靠 fake 白送。用例：完整往返（lock 1→0→1、+0x64 1→0→1、loopback 0→1→0、tx==rx、27 格 0 处不同、时钟还回 halted）/ **锁开不了的反事实**（`+0x64` 不跟 ⇒ 不进引擎、一条命令都不发、格子照还）/ 时钟不属于我们 ⇒ SE 零写 / 没有 now_us ⇒ 不发传输（否则盲自旋）/ 回环位开了但不吐字节 ⇒ `echo_ok=false` 而 `xfer_ok=true`。全量 nosan **88/92**（四条 STAR_CHART 既有失败）。解码器直接吃 C 测试导出的**真实字节**（`KSHIM_SE_BUS_DUMP` 落盘）：happy path + init UNSUPPORTED + 某格没还 三条路径都验过，判决分档到「R2b 可以发真命令」/「CrGeniInit 门槛没过」/「命令没走完」/「走完了但没回声」 | 本轮提交 |
### 固件 DT 的真实触摸节点（从 EDL 回读的 `dtbo_a.bin` 切出来，已确认缺口成因）

切法：`dtbo_a.bin`（75,497,472 B）里按 DTB magic `d00dfeed` + 头部 totalsize 逐个 carve，
得 59 份可被 `dtc` 接受的 DTB，其中 7 份含 `novatek`，含 `kaanapali|baldur` 的是
`k001f5872` / `k002786d9`。节点形状（这就是启动器看到的样子）：

```
novatek@0 {
    compatible = "novatek,NVT-ts-spi";
    reg = <0x00>;  status = "ok";
    novatek,reset-gpio = <0xffffffff 0x42 0x00>;    /* gpio 66 */
    novatek,irq-gpio   = <0xffffffff 0x9e 0x2001>;  /* gpio 158，flag 0x2001 */
    pinctrl-names = "default";  pinctrl-0 = <0x36>;
    novatek,pen-support;  novatek,mp-support-dt;
    novatek-mp-criteria-609F@0 {
        IC_X_CFG_SIZE = <0x1e>;  IC_Y_CFG_SIZE = <0x30>;  IC_KEY_CFG_SIZE = <0x04>;
        X_Channel = <0x1e>;      Y_Channel = <0x30>;      /* 30 x 48 通道 */
        AIN_X/AIN_Y/AIN_KEY = 通道映射表 …
    }
}
```

⇒ **缺口 ②③ 的真因**：固件 DT 用的是带前缀的单数属性
`novatek,reset-gpio` / `novatek,irq-gpio`，Linux 侧才是 `reset-gpios` / `irq-gpios`。
我们的解析器只认 Linux 命名，所以 `int=none`、pinctrl 也只抓到复位脚。
中断脚就是 **gpio158（0x9e）**，与 Linux 侧一致 —— 之前"固件里没有 irq-gpios"是我读错属性名。

⇒ **缺口 ①** 由 `tb323fu_android_touch.c` 证实：`spi-max-frequency` 在**父节点**
`/soc/qcom,qupv3_4_geni_se@1ac0000/spi@1a80000`，原厂 19,200,000，启动器用
`fdt_setprop_inplace_u32` 就地改成 4,800,000（不能加子节点属性、不能改树大小）。

⇒ **给 R5 的免费输入**：`X_Channel=30`、`Y_Channel=48` 与 `AIN_X/AIN_Y` 映射表
（面板通道几何），加上 mp-criteria 子节点名 `novatek-mp-criteria-609F`（IC 型号线索）。

R1a-fix 要做四件事：属性名补 `novatek,irq-gpio`/`novatek,reset-gpio`；
`spi-max-frequency` 从父节点读并同时记录改写前后值；pinctrl 去重并保留 state 名；
clocks 只有一个时也要完整记录（实测固件里是 `128:se-clk`）。

### R1a-fix 的取材办法（避免再猜）

`dtbo_a.bin` 里只有 overlay（DTB magic 在 `0x780`、`0x59df2` … 多份），切不出合并后的基树。
真正的"启动器视角固件 DT"要从 **Android 侧 root 拉 `/proc/device-tree`（=`/sys/firmware/devicetree/base`）**：
那是 ABL 合并 base+dtbo 之后交给 Android 的同一棵树。拿到后用 `dtc -I dtb -O dts` 反解，
直接照它修解析器，并从同一份里读 GCC clock cells 与 TLMM 基址喂给 R1b。

| R1b | | 认领 SPI19 SE + pinmux + clock，读 chip ver / trim | | | `kshim: nvt stage=… id=…` | 阻塞：缺 SM8850P GCC 表 | |
| R2 | | 复位脉冲（gpio66）+ int（gpio158），读 FWINFO 与 x_max/y_max | | | `nvt: fwinfo …` | | |
| R3 | | host-download `novatek_ts_fw.bin`，等 `st=a3` | | | `nvt: dl step=… err=0` / `run st=a3 polls=…` | | |
| R4 | | 20 ms 轮询报告窗 → 触点 → 菜单可点 | | | `nvt: live … good=…` + `tch#` raw/nat/ptr | | |
| R5 | | 轴向标定 + handoff teardown（Android 触屏回归） | | | 单点定点日志；Android 点击与息屏唤醒复测 | | |
| R6 | | 主机侧解码测试、defconfig 打开、文档收口 | | | `just check` + kshim host tests | | |

## 刷进去的 runtime 必须先过"构料等同"这道闸（层3 的教训）

只比 magic 字符串不够。以后任何自研 runtime 上机前，必须：

1. 用官方 `build_files/build-edl-runtime.sh` 的构法（或等价 cmake 参数集）构建：
   pinned BearSSL `7bea48e5…` + 由 `system_files/etc/pki/containers/armadaos-freedom.pub`
   生成的 `armada_disk_boot_key.h` + `-DKSHIM_STANDALONE=OFF`
   `-DKSHIM_RUNTIME_SLOT_SIZE=0x400000 -DKSHIM_UEFI_PAYLOAD= -DCMAKE_BUILD_TYPE=Release`
   加上 `edl-devices.json` 里该型号的 `runtimeCmakeArgs`。
2. 与出厂 runtime 做**特征串差分**，至少这几项必须齐：
   `ARMADA_LINUX_MIRROR_V1`（官方脚本硬性断言）、`armada,boot-source`、`ext4`、
   以及 `KSCFGR1/KSBOOTL1/ARMUPD1/VNDRBOOT/AVB0` 那批。
3. 检查 `CMakeCache.txt` 里 `KSHIM_STANDALONE` 与四个 `KSHIM_DIAG_*`、
   `KSHIM_RAMOOPS_RECOVERY_ONLY` 都是 `BOOL=OFF`。
4. **更正**：我先前写的"自研 runtime 是出厂 runtime 的正当替身"是**错的**——当时只核了
   存储/设置那批魔数，漏掉整个磁盘引导子系统（type=7 条目靠它），正是层3 失败的原因。

## 退路：现在的主通道是 Android root（实测），不是菜单也不是 9008

层3 把 A 槽换成缺磁盘引导的 runtime 后，**启动器连菜单一起跳过**（`[1] 机身 Linux` /
`[2] Linux 诊断模式` 无法 staging，只剩 base Android ⇒ 直接引导 Android），
所以"菜单里切 A/B 槽"在那种状态下用不上。真正可靠的是 Android 侧 root：

| 环节 | 实测 |
|---|---|
| Magisk | `magisk -v` = **31.1:MAGISK:R**（31100）；su 在 **`/debug_ramdisk/su`**，裸 `su` 不在 adb shell 的 PATH 里 |
| root 域 | `su -c id` → `uid=0 … context=u:r:magisk:s0` |
| 传输 | `adb push` 96 MiB：**209 MB/s / 0.46 秒**（Wi-Fi scp 传 96 MB 两次都把会话搞挂，别再走网络） |
| 写入 | `su -c "dd if=… of=/dev/block/by-name/boot_a bs=4M conv=fsync"`：**1.6 GB/s** |
| 校验 | 写前写后都 `su -c "dd if=/dev/block/by-name/boot_a bs=1M count=96 \| sha256sum"` |
| 独立性 | Magisk 补丁不在 `boot_a`（排除法：`boot`/`vendor_boot`/`dtbo`/`vbmeta` 与安装前回读逐字节一致，只有 `init_boot_a` 变了）⇒ **A 槽怎么写坏都不影响这条通道** |

已实测一次完整救回：`a644c04f…`（坏）→ 写层1 `ab258f99…` → 读回一致 → 50 秒回到 ArmadaOS，
13 个 `kshim,*` 属性在位，`armada,boot-source=armada_boot`。

**更正两条旧记录**：① "这台机器未 root"是 PATH 假阴性（`su` 不在 shell PATH，
`/debug_ramdisk/su` 可达）；解锁确实没有（`flash.locked=1` + green）。
② `init_boot_a` 的改动更可能是 **Magisk 的补丁**而非 ArmadaOS 安装器 —— 这对 AVB 那条
结论只会更硬：连第三方改过的受 hash 保护分区都能在 locked+green 下启动。

菜单里仍有 A/B 槽切换与 9008 排队动作（`menu_locale.c`），但只在启动器正常显示菜单时可用。

## R0.7b 备好待选的可刷镜像（都在 comfyui `/srv/y700/g5/artifacts/`，闸门 I1–I5 全 true）

**当前待刷（层4 = R1a-fix，已预置未写）**：comfyui `/srv/y700/g5/artifacts/boot_a-r1afix.img` =
`a7dbca0b39329269e9ab4212da9dbb4588a6dfe6ee8e6063c0c13a6646a90381`（容器 `d3bd720c…`，runtime
`54d0ff80…`）；已同时预置到平板 Android `/data/local/tmp/boot_a-r1afix.img` 与
ArmadaOS `/home/armada/boot_a-r1afix.img`，两处回读 sha 都与候选一致（Android 用 adb push，
96 MiB / 0.44 s；ArmadaOS 用 gzip 流式，约 16.6 MB —— **别用裸 scp，Wi-Fi 上会把会话搞挂**）。

| 层 | 换入的 runtime | 输出镜像 sha256 | 解压后容器 sha256 |
|---|---|---|---|
| 1 闸门同物 | `086fba1d…`（出厂原样） | `ab258f99c540358888f6c32591eefe900c0a734c025fd7eaafef06ebda163b7f` | `f87ac29c…`（与板上正在跑的那份**逐字节相同**） |
| 2 自研基线 | `68da8b53…`（无触摸） | `86663942f2fc993033e5d3d103ad59d245f92436838a40a7093ee89dfc65111e` | `6266259e…` |
| 3 触摸 R1a-obs | `7f8dd04d…` | `a644c04f4fcb95e3eebce1b1b2d7acab8e37f7bcd69cea12ec00b7f224b878f2` | `837819dc…` |
| **3b 修正版（构料等同）** | `e42736a6…` | `3f9bcb61c3e99496007d70396171388bb5aa556b389d9cfb0b84b92d336f0023` | `4e304c15…` |

早先那份 `boot_a-r1a-candidate.img`（`05aee1a7…`）用的是修布局**之前**的 `77b4f1db…`，作废，只留作历史。

## 主机测试在这台容器里怎么跑才不被假象吃掉（本轮踩过，定成规矩）

同一批二进制、同一份代码，两次运行的失败集合不同。两条原因都不是回归：

1. **ASan 下的栈上限**。默认 8 MB 栈 + ASan 的 redzone/fake-stack 膨胀，会让 `qualcomm_test`
   `st_ftm5_test` `qcom_touch_platform_test` `dt_handoff_test` `menu_locale_test` 随机 SIGSEGV；
   而 ASan 默认 `handle_segv=1` 时它自己的处理器也栈溢出，于是**无限刷
   `AddressSanitizer:DEADLYSIGNAL`**（单跑 20 秒 240 MB），ctest 被拖死且看不到报告。
   对策：`ulimit -s 65536` + `ASAN_OPTIONS=handle_segv=0`。抬栈后这些"segfault"全变 Passed。
2. **`--timeout` 截断慢测试**。`dt_test`/`touch_test`/`tb323fu_menu_test` 在 ASan 下要几十秒，
   `--timeout 20` 把它们记成 Timeout。

3. **共享宿主会把测试压成 Timeout**。这台容器 8 核，但 `load average` 是宿主的；`ctest -j4` 时
   `qcom_bus_test`（平时 0.01 s）都能撑到 120 s 超时。改成 `ctest -j2 --timeout 600` 后同一批
   用例恢复正常时间。**Timeout 不等于失败**，先看负载再判定。
4. **`build/host-tests` 是 `KSHIM_TEST_MENU_STYLE=STAR_CHART` 的配置**，其中 `lvgl_test`
   `lvgl_hdk_test` `menu_modern_test` 两条断言在 2026-12-10 之前就是 abort（其二进制 mtime 停在
   12-08，且菜单测试不链接 `kshim_dt`、不含 `touch_nvt.h`）——**属既有状态，不算触摸轮的回归**；
   同样代码在 `build/host-flat`（FLAT）里两个测试都 PASS。判定回归要用**同风格**的构建目录对比。

5. **ASan 目录本身就有 ~25% 的启动期 SEGV，与代码无关**。`build/host-tests` 里同一个 `nvt_test`
   跑 20 次：改动后崩 5 次、改动前（把三份文件退回 `3eb91a92` 重新编）崩 4 次 —— **A/B 相同**。
   崩的那次**一行输出都没有**（连 `main()` 里加的 fprintf 都能打出来），`handle_segv=1` 时退化成
   435 MB 的 `AddressSanitizer:DEADLYSIGNAL` 刷屏、`handle_segv=0` 时是干净 SIGSEGV。
   ⇒ 单次崩、单次过**都不算证据**；要判定就得连跑 ≥20 次比**崩溃率**，并做同目录同配置的 A/B。
6. **要确定性结论就用无 sanitizer 的目录**（本轮新建，规矩固定下来）：

   ```sh
   V=$PWD/build-venv/bin
   cmake -S tests -B build/host-nosan -G Ninja -DPython3_EXECUTABLE=$V/python3 \
         -DKSHIM_TEST_MENU_STYLE=STAR_CHART -DKSHIM_TEST_SANITIZERS=OFF
   cmake --build build/host-nosan --target <你改的测试> -j4
   ```
   `-DPython3_EXECUTABLE` 必须指 venv 的 python，否则 `configure_kconfig.py` 报
   `ModuleNotFoundError: kconfiglib`。这个目录里 `nvt_test`/`kaanapali_hw_test` 连跑 20/20 稳定。
   **主机测试目录不编 `platform.c` / `main.c`**（只编被测源文件），所以运行期接线错误
   只有 aarch64 交叉构建才报得出来：层6a 就是这样抓到两处 —— `struct kshim_se_mux_probe`

- **补一条（层6d 实测）**：`main.c` 的预处理嵌套错误（漏一个 `#endif` → `error: unterminated #if`）
  在 host 目录里编不出来，是 `android_touch_profile_test`（它按 `tb323fu_touch_r1_defconfig`
  真编 `main.c`）逮到的 ⇒ **每轮必须跑全量 ctest**，不能只跑本轮新增的那几条。本轮就是这样
  先 84/88 好看、全量才看见 `android_touch_profile_test` 红了。
   其实是不存在的类型（typedef 的是匿名结构体），以及 `main.c` 漏 include。
   ⇒ **上机前的 aarch64 构建本身算一道闸，不能拿"主机测试全绿"替代它。**

   ASan 目录留着专门找越界，判定用 nosan。注意 nosan 目录默认只编你要跑的 target，
   `ctest` 会把没编的报成 `Not Run`（不是失败）。

   **nosan 全量基线（2026-12-10 实测，先编全量再 ctest）**：`82/86 Passed`，四条固定失败，
   全是 `STAR_CHART` 菜单风格的既有问题，**不是本分支的回归** —— 本分支对 kshim 快照只改了
   12 个文件（`git diff --stat upstream/main..HEAD`），没有一条碰菜单代码或菜单测试：

   | 失败用例 | 断言 | 出处 |
   |---|---|---|
   | `lvgl_test` `lvgl_hdk_test` | STAR_CHART 下的渲染断言 | upstream |
   | `menu_modern_test:238` | `KSHIM_MENU_IS_NATIVE ? Changed == 0U : Changed != 0U` | upstream `46deadbb` |
   | `tb323fu_menu_test:187 CheckGlyphs` | `lv_font_get_glyph_dsc(...) && !Dsc.is_placeholder` | upstream `529f42fe` |

   `CheckGlyphs` 那条要记住：STAR_CHART 用的是 `lxgw_wenkai_menu.ksf` 而不是
   `noto_sans_cjk_sc.ksf`（见 `tests/CMakeLists.txt`），所以**中文条目在这套字体下有缺字**。
   菜单最终要靠触摸点选（R4/R5），到那一步这几条必须要么修好要么解释清楚，不能装作没看见。

差分（同一子集、同样抬栈）：改动后失败 3 个，改动前 `4525e338` 失败 5 个，集合不同且改动前更多
⇒ 不能把这种抖动算成 R1a-obs 的回归。**规矩：只认可稳定复现的针对性用例（如 `nvt_test`），
单次全量运行的 "85/85" 不再当证据写。** 另记既有隐患：`qualcomm_test`（`drivers/keys.c` /
`dt/keys.c`）在 ASan 下有真实的间歇性越界/栈问题，与本轮无关，但 R1b 要复用 `dt/keys.c` 的
线性引脚规则，做 R1b 前先收拾它。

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
| **SM8850P / kaanapali 的 GCC clock 寄存器表**（`gcc-kaanapali.c` + `qcom,gcc-kaanapali.h` 不在仓库里） | R1a 回显 id，R1b 之前必须补表 | id 已定：SE 只挂 **一个** clock，`128:se-clk`（Linux 侧是 se=132 / ahb=133，**不能照抄**）；GCC 窗口 `0x100000+0x1f4200`。**表本身仍未补，R1b 的活** |
| 触摸两条线的脚号、地址与 TLMM 基址 | 层4 已定 | reset **gpio66 @ 0xf042004**（flags 0）、interrupt **gpio158 @ 0xf09e004**（flags `0x2001`）；固件 DT 里 **TLMM 基址 = `0xf000000`、217 脚** —— 与 Linux 侧的 `0xf100000` 不同，R2 算地址必须用前者 |
| `spi-max-frequency` 声明在哪、值多少 | 层4 已定 | 只在 **SE 控制器节点**（`spi@1a80000`），原厂 **19,200,000**；面板子节点没有这一格。4.8M 试验就是就地改这一格（`fdt_setprop_inplace_u32`，不许改树大小） |
| 面板通道数 / IC 配置尺寸 | 层4 已定 | `novatek-mp-criteria-609F`：`X_Channel=30`、`Y_Channel=48`、`IC_X_CFG_SIZE=30`、`IC_Y_CFG_SIZE=48`（R2/R5 事件解码与超采样的输入） |
| 运行时设备树里 SPI 控制器的真实 compatible 字符串 | R1a 已定 | `qcom,spi-geni`（Linux 驱动叫 `qcom,geni-spi`，别按 Linux 名去找节点） |
| ~~`boot_a` 内那段"启动链补丁容器"必须原样保留~~ **误判已更正**：`KSCFGR1`/`KSBOOTL1`/`ARMUPD1`/`VNDRBOOT`/`AVB0` 是 4 MiB shim 自己 rodata 里的常量（`storage_config.c` / `storage_ab.c` / `update_trial.h`），容器在 `0x2ad01dc` 就结束了 | R0.7a 已定 |
| AVB 是否拦改动（boot / init_boot 的 hash 是否生效） | R0.6b 已定 | **不拦**：板上 boot_a 与 init_boot_a 都在受保护字节内被改过，仍 locked+green 启动；启动链分区（abl/xbl/vbmeta）反而一个字节没变 |
| `UnpackTool` 为什么拒绝板上镜像 | R0.7a 已定 | manifest 用了 `type=7`（boot-disk 选择器），vendored packer 枚举只到 `MANIFEST=6` —— 板上镜像出自更新版 packer |
| 外层 gzip 能否逐字节复现 | R0.7a 已定 | **不能**：member 头 `MTIME=0 XFL=0 OS=10`（OS=10 非 GNU gzip/zlib），zlib level 1-9 × memLevel 8/9 × strategy 0-3 全遍历无命中（最近 level=3，差 53,192 B）→ 判据改为解压后结构等价 |
| 自研 runtime 是否保有出厂 runtime 的存储/设置/升级试用机制 | R0.7a 已定 | 保有：同一批魔数都在，出厂 `0xdaf68…` vs 自研 `0xce910…`（偏移差即代码量差） |
| 板上 manifest 的两个 Linux 条目名 | R0.7a 已定 | `机身 Linux`（先前误记为"菜单 Linux"）、`Linux 诊断模式`，都是 64 B 选择器存根 @ `0x2ad0000`/`0x2ad0040` |
| ~~boot_a 内 runtime 与 rootfs 暂存件不同版~~ **误报已更正**：同一份，sha `086fba1d…`，位于 gzip 解开的 `0x26d0000` | 已定 |
| 启动器自己的日志从哪读（pstore？`/dev/mem`？） | 已定 | ✗ pstore 空（活 DT 无 ramoops 节点）、✗ `/dev/mem` 被 `STRICT_DEVMEM` 拦；✓ 只有 `/chosen:kshim,*`。所以 R1a 必须先加 R1a-obs 把事实发布成 chosen 属性，否则刷了看不到 |
| 重启后 `boot_a` 会不会被更新器重写 | 已定（部分） | 不会：层1 写入后重启（uptime 0 min）整分区读回仍是 `ab258f99…`，一字未变；写入前也读过一次 `88bb20d1…` 未漂移。升级流程是否改写仍未验证。**更正**：先前那条"设备自行重启一次（uptime 1:31）"是我误读 —— 那次其实是设备在 Android 侧（ArmadaOS 的 22 端口关着），根本没有重启 |
| 引脚寄存器到底在哪个基址（固件 vs upstream 两个基址） | R1b 已定 | 固件 `qcom,canoe-tlmm @0xf000000+0x202000` 与 upstream `qcom,kaanapali-tlmm @0xf100000+0x300000` 是同一块（中断都是 GSI 208）；**CTL = 0xf100000 + pin*0x1000，IO = +4**，层4 发布的 `0xf042004/0xf09e004` 低了 1 MiB，不能写 |
| 该 SE 的 GCC 时钟寄存器（wrap4 SE0） | R1b 已定 | vote `0x52018`：core bit24 / core_2x bit25 / S0 bit26；halt `0x23550 / 0x23564 / 0xa9004`；rcg `0xa9014`；19.2M = TCXO 不分频。**id 不可跨树翻译**（upstream 119，固件 128） |
| 菜单期 SE 总线四脚有没有已经被 mux 到 QUP | R1c 已定 | **没有**：gpio48/49/50/51 的 CTL 都是 `0x00000801`（mux=0，bit11=egpio_present）⇒ R2 必须自己写 mux=1(`qup4_se0`)，并在 handoff 前 quiesce 回原值 |
| 菜单期 SE 时钟是否已被 ABL 打开 | R1c 已定 | **没有**：GCC vote `0x152018` = 0（core/core_2x/SE0 三个位都 0），branch halt `0x1a9004` = `0x88004000`（bit31=1 ⇒ halted）⇒ R2 要自己 claim：写 vote bit26（SE0）、大概率还要 core bit24，然后确认 halt bit31 变 0 |
| `+0x100000` 的 TLMM bank 判断对不对 | R1c 已定（真机读数） | 对：六个引脚的 CTL/IO 读出来各不相同且有结构（egpio_present 位、status 位、halt 状态位），打偏 1 MiB 不会有这种形状 |
| 启动器在这个阶段能不能写 TLMM CTL、能不能干净恢复 | 层6a 已定 | **能**：gpio48..51 的 CTL 写 `0x801→0x805`（只动 mux 位）读回一致，再写回 `0x801` 读回一致，四道全 ok、无 mismatch 无 unrestored。写之前必须先看到"本 boot 实测值 + mux==GPIO"，不满足就拒写 —— 这套先决条件在真机上没有触发任何拒写 |
| branch 算不算"开着"要看 halt 寄存器的哪一位 | **层6b 真机已定** | upstream `gcc-kaanapali.c` 把 `gcc_qupv3_wrap4_s0_clk` 声明成 **`BRANCH_HALT_VOTED`** + `.enable_reg=0x52018 / .enable_mask=BIT(26) / .halt_reg=0xa9004` ⇒ `clk_branch2` 对 VOTED 分支的判据是 **status 寄存器里同一个 enable 位（bit26）**，不是经典的 bit31。层5 台账那句"确认 bit31 变 0"按此更正（`0x88004000` 的 bit31 是 rcg 的 halt 形状，与本分支无关） |
| vote 寄存器 `0x52018` 是不是普通 RW（把位写 0 能不能撤掉投票） | **层6b 已定（真机）** | 表里这条 branch **没有** 独立 clear 寄存器（只有 `enable_reg`），所以"把本 boot 看到的值原样写回去"应当等价于撤投票；真机：写 `04000000` 读回 `04000000`，写回 `00000000` 读回 `00000000` ⇒ **是普通 RW，写回原值就是撤投票**，不需要单独的 clear 寄存器；post 快照再独立证明一遍 |
| 只投 SE0 一位（不投 core/core_2x）能不能把 branch 拉起来 | **层6b 已定（真机）** | rcg `0x1a9014` 实测 `0x80000000`（bit31=halt_ctl ⇒ 父源关闭）。**能，但慢，而且要看对位**：投 SE0 后 rcg `0x1a9014` 的 halt_ctl(bit31) 与 branch halt `0x1a9004` 的 bit31 **都从 1 掉到 0**（=R 父源和分支都起来了），只是这发生在 64×~50 µs ≈ 3.2 ms 之后；我们盯的 bit26 全程没动。⇒ R3 的正确姿势：写 vote bit26 → **poll halt bit31 == 0**（预算 ≥20 ms，并顺手看 rcg bit31）→ 才碰 SE 寄存器；core/core_2x(bit24/25) 要不要一起投仍未测，R3 第一次真用时再测 |
| 投票到 `halt bit31` 清零要等多久 | **层6b-fix 已定（真机）** | 本轮 1 次 50 µs 等待就 ack，rcg 同时起来；撤票后再等 1 次才回到 halted。**但层6b 那次同样条件下 3.2 ms 内 bit31 全程是 1** ⇒ 两次读数不一致，说明**这个 status 的可见时刻不是常数**（慢采样/滞后）。R3 纪律：**poll 到 halt bit31==0 为止，预算 ≥20 ms，绝不"sleep 固定时间就当它开了"** |
| 只投 SE0 时父 rcg 会不会跟着起来 | **层6b-fix 已定（真机）** | 会：`rcg_at_ack = 0x00000000`（halt_ctl 清零 = 运行），而我们从头到尾没写过 rcg；撤票后 `rcg_after` 回到 `0x80000000`。⇒ SE0 这一位投票足以把 `wrap4_s0_clk_src`（TCXO 不分频）带起来，R3 不必先配 rcg；core/core_2x(bit24/25) 是否另有所需仍未测（SE 寄存器读写要不要它们，R3 第一次真访问时见分晓） |
| halt `0x1a9004` 里 bit27/bit14 是什么 | 未定 | 两次读数 `88004000` / `08004000` 里 bit27 与 bit14 恒定不动，只有 bit31 会变；先当保留位，不猜语义 |
| 清掉可写的 `SE+0x2008` 会不会让只读 `+0x64` 的 FIFO_IF_DISABLE 跟着清 | **层6f 已定（真机）** | **会**：`0x2008` 写 0 之后 `+0x64` 读到 0，写回 1 之后 `+0x64` 回到 1 ⇒ **FIFO/PIO 可达，R3 不需要 GPI DMA 环/SMMU**。纪律：R3 期间清 `0x2008` bit0，**handoff 前必须写回 1**（原值 1，本轮已实测能还原） |
| TLMM 的 IO 格里哪一位归我们写、输出使能到底在哪 | **层7 离线已定（上游出处）** | kaanapali `PINGROUP()`：`in_bit = 0`、`out_bit = 1`（两者都在 io_reg = CTL+4），`oe_bit = 9`（在 ctl_reg）。⇒ **IO bit1 = 输出锁存（我们写）**、**IO bit0 = pad 实际电平（板子写、只能读）**、**CTL bit9 = 输出使能**；upstream `msm_gpio_direction_output()` 先写 IO 锁存再置 CTL bit9，`tlmm_gpio_get()` 按 CTL bit9 决定读 IO 哪一位（`tlmm_pin_dbg_show()` 也是这么判的：`is_out = !!(ctl_reg & BIT(g->oe_bit))`，然后 out 看 IO 的 out_bit、in 看 in_bit）。只写 IO 格 = 信号进不了线 |
| 层1c 那两条 IO 读数在新字段下是什么意思 | **层7 离线已定** | gpio66 CTL `0x00000001`（mux 0、pull 字段 1、**OE=0**）+ IO `0` ⇒ 菜单期 reset 脚是**输入**、pad 被外部按在低（复位的有效电平），ABL 根本没驱动它；gpio158 CTL 同值 + IO `1` ⇒ int 空闲**高**，与固件 DT flags `0x2001`（高/上升有效）自洽 |
| 启动器在这个阶段能不能把 reset 真驱动起来（CTL bit9 可写吗、pad 跟不跟） | **层7 已定（真机）** | **能**：CTL `0x00000001 → 0x00000201`（bit9=oe_bit 置起）读回应答，IO 锁存位 1/0/1 三步全跟，且 **IO bit0（pad 电平）同步跟着走**（3/0/3）⇒ 脉冲真的出到线上；离岗前 CTL 写回 `0x00000001` 读回一致、IO 锁存写回 0 读回 0，post 快照 41 格逐格相同 ⇒ 交回 Android 的脚和接手时是同一块（输入 + 下拉 + pad 低） |
| reset 释放后面板会不会用 int（gpio158）回话 | **层7 已定（真机）** | 五次采样（released / asserted / release / release+50 ms / 还原后）**全是 1** ⇒ 没有可依赖的释放边沿。gpio158 CTL `0x00000001`（pull 字段=1 ⇒ upstream 语义是**下拉**）而 pad 读 1 ⇒ 是面板把线顶在高电平（与 NVT 空闲高、DT flags `0x2001` 一致）。⇒ R2/R4 按**轮询**排时序，不要等中断。**层7b 更正**：这两脚的中断根本没使能（`INTR_CFG` bit0=0），而未使能的 TLMM 连我们自己打的边沿都不锁存 ⇒ 这条只是「未使能下没看见」，不是「面板不会说话」 |
| 未使能的 TLMM 会不会锁存边沿（`INTR_STAT` raw=bit4） | **层7b 已定（真机）** | **不会**：连我们自己打在 gpio66 上、层7 已证 pad 跟着走的边沿，`INTR_STAT` 也全程 0。机制也对得上：两脚 `INTR_CFG` 的 enable 位都是 0（gpio158 `0x00000742`、gpio66 `0x00000702` ⇒ polarity bit1=1、wakeup_present bit6 只有 158 有、target bit[10:8]=7）⇒ ABL 配过但没使能。⇒ **层7 那句"int 不回话"要降级成"未使能下不回话"**，它不是否证 |
| 这台 SE 肯不肯按 FIFO 走完一条命令（引擎侧的总闸） | **层8 待上机** | 回环法已备好，板上看不见任何外部变化；结果码分档：`ok` ⇒ R2b 发真命令；`UNSUPPORTED` ⇒ Init 的门槛（协议号/接口开关/FIFO 深度）；`BUSY` ⇒ 引擎当时被别人占；`TIMEOUT` ⇒ 命令发出去不应答（看 scratch 的 M_IRQ_STATUS/M_CMD0）；`ok` 但没回声 ⇒ 回环位/打包可疑，而"引擎能应答命令"已成立 |
| CrGeniInit 会被我们量到的状态挡住吗 | **离线已定（对着真机读数算）** | 它先读 `+0x68`（协议字段，层6c 实测 `0x102` ⇒ 1=SPI ✓）和 `+0x64` 的 FIFO_IF_DISABLE（层6c 实测 **1** ⇒ 关着）——**所以必须按层6f 先清 `0x2008` 再 Init**，否则一上来就 UNSUPPORTED；再查两个命令引擎都不活跃、FIFO 空、`HW_PARAM` 深度 ≥4 且字宽 32 |
| CrDK 的 `Quiesce` 交还得干净吗 | **离线已定（读代码 + 模型核对）** | 它保存/恢复 26 格（含 `DMA_MODE_EN`、`GSI_EVENT_EN`、`IRQ_EN`、回环位），**但写了 `FORCE_DEFAULT_REG(0x20)` 却不保存** —— 这是个跨 handoff 的模式位 ⇒ 层8 自己存还，并把 27 格逐格对回 |
| 面板在复位/命令之后会不会拉 int（gpio158） | 未定 ⇒ **R2 顺带回答** | NVT 这类控制器通常只在**有数据/attention** 时才拉 int，光复位不一定会说话；所以先让总线活过来再问。R2 发第一条真命令时：使能 `INTR_CFG` bit0 → 发命令 → 把 `INTR_STAT` 写 0（kaanapali 没有 `intr_ack_high`，upstream `msm_gpio_irq_ack()` 就是往 status 写 0 ⇒ **"写回本 boot 看到的 0" 正好等于 ack**）→ `INTR_CFG` 写回 `0x742` ⇒ 格子原样交还 |
| 两脚的中断配置现值（ABL 留下的） | **层7b 已定（真机，只读）** | gpio158 `INTR_CFG=0x00000742` / `INTR_STAT=0`；gpio66 `INTR_CFG=0x00000702` / `INTR_STAT=0`。R2 要动 `INTR_CFG` 就必须以这两个值为 basis |
| R3 要不要连 `0x258`（DMA 模式）一起清 | 未定 | 层6f 是在 `0x258=1` 的情况下清 `0x2008` 就看到 FIFO 接口回来 ⇒ 大概率不必动 0x258；R3 第一次发真命令时顺带测（发一条最短的 SCK_ONLY/回环命令，看 m_cmd 与 irq 是否按 FIFO 路径走完） |
| SE 窗口里有没有那块**可写**的 FIFO 开关 | **层6e 已定（真机）** | upstream 的 `SE_FIFO_IF_DISABLE(0x2008)` / `SE_DMA_IF_EN(0x2004)` / `SE_GENI_CLK_CTRL(0x2000)` 在 SE 的 0x4000 窗口内可读；读出来 **`0x2008=1`（FIFO 接口被这把锁明确关着）**、`0x2004=1`（DMA 接口开着）、`0x2000=1`（与只读镜像 `+0x60` 一致）、`+0x1000=0x102`（与 `+0x68` 同值，protocol=1=SPI ⇒ SE 窗口这套布局自洽）。⇒ 层6f：poke-and-restore `0x2008` bit0，看 `+0x64` 跟不跟着清；跟 ⇒ R3 走 FIFO/PIO，不跟 ⇒ 只能按厂商 GPI DMA 规划 |
| 这块 SE 的 GENI 固件家族 / DMA 是否已挂载 / 命令引擎是否空闲 | **层6c 已定（真机）** | `fw_rev=0x00000102` ⇒ **protocol=1 = GENI_SE_SPI**（upstream `enum geni_se_protocol_type`：0 none / 1 SPI / 2 UART / 3 I2C / 4 I3C / 5 SPI_SLAVE / 255 未装载；CrDK `QUPV3_SE_TYPE` 同一套数值），微码已在、不用载 SE 固件。**`SE_GENI_DMA_MODE_EN(0x258)=1` 且 `GENI_IF_DISABLE_RO(0x64) 的 FIFO_IF_DISABLE=1`** ⇒ 现在被前一级留在 DMA 模式、FIFO 接口关着。m_cmd/s_cmd/irq/FIFO 全 0 ⇒ 引擎干净空闲，SPI mode 0 |
| R3 能不能走 FIFO/PIO（二代经验是 DMA 会复位 SoC） | **层6d 已定（真机）** | upstream `geni_se_io_set_mode()` 的顺序是：开 SE_IRQ_EN 的 M/S + DMA_TX/RX，**再清 `SE_GENI_DMA_MODE_EN`**，再把 `SE_GSI_EVENT_EN` 写 0 —— 也就是说 FIFO_IF_DISABLE=1 不是熔断，而是 DMA 模式的结果。R3 第一格就是清 0x258；离岗前**必须写回 1**（厂商 Android 的触摸驱动是按 GPI DMA 挂的：`spi@1a80000` 的 `dmas=<gpi-top@1a00000 …>`、`dma-names="tx","rx"`、`qcom,gpii-mask=0x1e`、`qcom,gpi-ee-offset=0x10000`） |
| 对没供电的 GENI 块发 load 会不会挂总线 | 层6c 已定 | 没赌：只在 branch 自己说供电时读，15 次 load 后引导照常（约 85 秒回来）。这条纪律保留给以后所有 SE 读 |
| 对没供电的 GENI 块发 load 会不会挂总线 | 层6c 的纪律 | 不赌：只有 branch 自己的 halt bit31==0 才读 SE；claim 失败/永不应答 ⇒ `EngineReads==0`（测试把这条钉住） |
| 触摸矩阵轴向（是否又是 270°） | R5 | |
| 加 248 KB 固件后 4 MiB 槽位余量 | R3 | |

## 回滚点

| 项 | 位置 | sha256 |
|---|---|---|
| 板内即时回滚件（Android root 可达） | 平板 `/data/local/tmp/boot_a-identity.img`（层1 `ab258f99…`） | `ab258f99c540358888f6c32591eefe900c0a734c025fd7eaafef06ebda163b7f` |
| **上一份（层6e `beaed689…`）**：层6f 出问题时立即还原 | ArmadaOS `/home/armada/boot_a-l6e.img`；comfyui `artifacts/boot_a-l6e.img`；runtime `artifacts/kshim-tb323fu-l6e.bin` = `426c0230…` | `beaed689f63b3861ad94adc0807f25921e2e02a04052a8bbc9b00fc572acdc8b` |
| **上一份（层6f `f6ccd99b…`）**：层7 出问题时立即还原 | 平板 Android `/data/local/tmp/boot_a-live-l6f.img`（板上 live 回读落盘）、ArmadaOS `/home/armada/boot_a-l6f.img`；comfyui `artifacts/boot_a-l6f.img`；runtime `artifacts/kshim-tb323fu-l6f.bin` = `18a69146…` | `f6ccd99b28c81e154732c7a0d65cb29862e8f694b4ad9bb4256d47fdcbd82ba2` |
| **上一份（层7 `6eb7148c…`）**：层7b 出问题时立即还原 | 平板 Android `/data/local/tmp/boot_a-l7.img`、ArmadaOS `/home/armada/boot_a-l7.img`；comfyui `artifacts/boot_a-l7.img`；runtime `artifacts/kshim-tb323fu-l7.bin` = `6d64055d…` | `6eb7148ca73942741c6edc5f2a0ccb1734c1a62b214fb907e497a234c72bbf5f` |
| **当前正在跑的这份**（层7b `2823bedb…`） | 平板 Android `/data/local/tmp/boot_a-l7b.img`、ArmadaOS `/home/armada/boot_a-l7b.img`（板上就地回读，不走网络）；comfyui `artifacts/boot_a-l7b.img`；runtime `artifacts/kshim-tb323fu-l7b.bin`（`build/l7b/kShimC.bin`）= `99529445…` | `2823bedb556d4875413f930b37142218bf670cc9ad7ca8aa575d9ddd68296b65` |
| （层7 那份） | 平板 Android `/data/local/tmp/boot_a-l7.img`（sha 已核对）；comfyui `artifacts/boot_a-l7.img`；runtime `artifacts/kshim-tb323fu-l7.bin`（`build/l7/kShimC.bin`）= `6d64055d…`；ArmadaOS `/home/armada/boot_a-l7.img`（本轮在 ArmadaOS 里直接从 live `boot_a` 回读落盘，sha 与候选一致 —— 96 MiB 不必走网络，板上就地复制） | `6eb7148ca73942741c6edc5f2a0ccb1734c1a62b214fb907e497a234c72bbf5f` |
| 更早（层6f `f6ccd99b…`，各侧副本明细） | ArmadaOS `/home/armada/boot_a-l6f.img`；comfyui `artifacts/boot_a-l6f.img`；runtime `artifacts/kshim-tb323fu-l6f.bin`（`build/l6f/kShimC.bin`）= `18a69146…`；**Android 侧已补**：平板 `/data/local/tmp/boot_a-live-l6f.img`（本轮在安卓里把 live `boot_a` 96 MiB 直接回读落盘，`sha256sum` = `f6ccd99b…` 与候选一致；顺带核对板上已有的层6e `beaed689…`、层6d `59b82fc8…`、层5 `89cadf0c…` 三份都对得上 ⇒ 从安卓侧退回任何一层都不依赖网络） | `f6ccd99b28c81e154732c7a0d65cb29862e8f694b4ad9bb4256d47fdcbd82ba2` |
| 更早（层6d `59b82fc8…`） | 平板 Android `/data/local/tmp/boot_a-l6d.img`、ArmadaOS `/home/armada/boot_a-l6d.img`；comfyui `artifacts/boot_a-l6d.img`；runtime `artifacts/kshim-tb323fu-l6d.bin` = `a0529d21…` | `59b82fc8008d7e29ee176698eb78d6789df1e7484eec66f067bf1579dff5da42` |
| **当前正在跑的这份**（层6e `beaed689…`） | 平板 Android `/data/local/tmp/boot_a-l6e.img`、ArmadaOS `/home/armada/boot_a-l6e.img`；comfyui `artifacts/boot_a-l6e.img`；runtime `artifacts/kshim-tb323fu-l6e.bin`（`build/l6e/kShimC.bin`）= `426c0230…` | `beaed689f63b3861ad94adc0807f25921e2e02a04052a8bbc9b00fc572acdc8b` |
| 更早（层6c `7edf5873…`） | ArmadaOS `/home/armada/boot_a-l6c.img`、平板 Android `/data/local/tmp/boot_a-l6c.img`；comfyui `artifacts/boot_a-l6c.img`；runtime `artifacts/kshim-tb323fu-l6c.bin` = `084a9129…` | `7edf58734394286003ca012f981d11579485fcdde6bbdbd5d4d09e78041a244e` |
| **当前正在跑的这份**（层6d `59b82fc8…`） | 平板 Android `/data/local/tmp/boot_a-l6d.img`；comfyui `artifacts/boot_a-l6d.img`；runtime `artifacts/kshim-tb323fu-l6d.bin`（`build/l6d/kShimC.bin`）= `a0529d21…` | `59b82fc8008d7e29ee176698eb78d6789df1e7484eec66f067bf1579dff5da42` |
| 更早（层6b-fix `1d2849bc…`） | 平板 Android `/data/local/tmp/boot_a-l6bfix.img`、ArmadaOS `/home/armada/boot_a-l6bfix.img`；comfyui `artifacts/boot_a-l6bfix.img`；runtime `artifacts/kshim-tb323fu-l6bfix.bin` = `80cd411a…` | `1d2849bcd4788e3837fad8dd246012c3daeb345505afb647bbe634ad815ac497` |
| **当前正在跑的这份**（层6c `7edf5873…`） | ArmadaOS `/home/armada/boot_a-l6c.img`（本轮从 ArmadaOS 侧写）；comfyui `artifacts/boot_a-l6c.img`；runtime 本体 `artifacts/kshim-tb323fu-l6c.bin`（`build/l6c/kShimC.bin`）= `084a9129…` | `7edf58734394286003ca012f981d11579485fcdde6bbdbd5d4d09e78041a244e` |
| 更早几份（都还在，槽外逐字节可换） | 平板两侧 + comfyui `artifacts/`：层1 `boot_a-identity.img` `ab258f99…`、层3b `boot_a-r1aobs-disk.img` `3f9bcb61…`、层4 `boot_a-r1afix.img` `a7dbca0b…`、层5 `boot_a-r1c.img` `89cadf0c…` | 见各行 sha |
| 板内即时回滚件（ArmadaOS 侧） | 平板 `/home/armada/pre-live-boot_a.img`、`/home/armada/boot_a-identity.img` | `88bb20d1…` / `ab258f99…` |
| 写入前的 `boot_a`（板上一份，立即回滚用） | 平板 `/home/armada/pre-live-boot_a.img` | `88bb20d165ddeac98511d2783af8df7c731f5f4e20015d96d8ef12e2fa3550a7` |
| 安装后、我们开始改之前的 `boot_a`（退回"只有原厂 runtime"用） | 开发容器 `/root/y700-backups/boot_a-stock.img`；comfyui `/srv/y700/g5/r07a/inputs/installed-boot_a.img`（另有 `boot_a-installed.img` 同内容）；平板自身 `/tmp/boot_a-installed.img` | `88bb20d165ddeac98511d2783af8df7c731f5f4e20015d96d8ef12e2fa3550a7` |
| 刷写前 `boot_b` | 在线内容与 `boot_a` 相同（同一 sha）；EDL 回读那份是**安装前全零** | 同上；回读 `425382d5857f04fc49585cabbdef6fc647472ee26f52c54caaaeaad17320b3f8` |
| 原厂（安装前）`boot_a`，退回纯 Android 用 | comfyui `/srv/y700/g5/edl-backup/images/lun4/boot_a.bin`，已复制 `r07a/inputs/stock-boot.bin` | `5173be64d8f33749f477d59196367bdeee9536080109fb152a659a51b9ac0073` |
| 出厂 runtime（换回去用） | 容器 `/root/y700-backups/TB323FU.bin`；comfyui `r07a/inputs/TB323FU.bin`；也等于 rootfs 暂存 `/usr/share/armada/update-boot/runtimes/TB323FU.bin` | `086fba1daf6a3888fdf0abceb7e9af3f3e639401b3387e6207907e46871aa95f` |
| 9008 全分区回读 | comfyui `/srv/y700/g5/edl-backup/images/lun{0..5}/`（139 分区 / 26 GiB + sha256 + rawprogram/read XML），devprg 在 `/srv/y700/g5/devprg/` | 见 `edl-backup-HA2PT55G.md` |

写入路径固定用 `/dev/disk/by-partlabel/boot_a`（UFS 盘符会漂，不要写 `sdXn`）。

## 我犯过并被真机更正的错（继续登记，别重犯）

- 把 `PINGROUP()` 的 mux 字段当成 11 位宽（其实是 `fls(nfuncs-1)=4` 位，CTL[5:2]），
  于是真机 `CTL=0x801` 被我解码成"功能 512"。位宽是从功能数推的，不是从 `nfuncs` 直接抄。
- `0x100000 + 0xa9004` 我算成 `0x10a9004`（十六进制加法当成字符串拼接），测试断言把它逮住了。
- 把 upstream 的 `BRANCH_HALT_VOTED` 理解成"status 寄存器里看**同一个 enable 位**（bit26）"，于是层6b 的轮询盯错了位：真机 65 次读数里 bit26 一次都没出现，反倒是 **bit31 掉了**（0 = 开着，经典形式）。抄语义要抄到**这一条 branch 在这一块硅上的应答**才算数 —— 现在按真机改成 poll `halt & BIT(31) == 0`。
- 想从**一次**真机读数里拿一个"开启延迟常数"（层6b 说 >3.2 ms、层6b-fix 说 ≈50 µs，两次同一条件不同结果）—— 状态寄存器不是事件计数器，可见时刻会漂。凡是要给下一轮当参数的测量，都得**重复**或明确写成"有界 poll"而不是"照这个数 sleep"。
- 把"post 快照逐格相同"当成理所当然前，先想过 `08004000` 这个中间读数会不会是残留；实际它是硬件自动门控回摆，独立第二次读正好把这一点钉死。
- **seam 的地址语义**：CrDK 的 `CrIo.read32/write32` 收的是**绝对地址**（`config.base + reg`），我在转发里又加了一次 base ⇒ 第一次跑就 assert"读到窗口外"。接别人的 io/回调层，第一件事是把它传的是绝对还是相对地址确认清楚，别按直觉补基址。
- **构料构的是上一轮**：comfyui 的 `/srv/y700/repo` 靠 `git pull` 拿代码，本地没提交的改动它看不见。层7b 第一次构出来的镜像 sha 与层7 **完全相同**才发现（runtime 一模一样）。规矩：**离线代码先 commit+push，再上构建机**；构完必做「候选 sha ≠ 上一轮 sha」这一步（本轮之前是顺手核对，现在算闸门）。
- 把 pinctrl-msm 的**老布局**（IO 格 bit1 = 输出使能、bit0 = 输出值）当成 kaanapali 的，差点把层7 就这么刷上去：本 SoC 的 `PINGROUP()` 写的是 `in_bit = 0 / out_bit = 1 / oe_bit = 9`，**输出使能在 CTL bit9**，只写 IO 格的脉冲永远出不了芯片，而「读回一致」看起来会像成功。补一条规矩：**写引脚的轮次，测试的 fake 必须按寄存器语义建模**（哪一位是板子写的只读状态、哪一位要靠另一个格子的使能位才生效），不能按我们以为的语义建模 —— 否则测试只是把同一份心智错误抄写一遍，越跑越自信。

## R1b 抓来的参考件（都带 sha256，谁都能复核我抄的数对不对）

upstream 取自 `torvalds/linux` **v7.3-rc4** = `93f51579e7df248780214094418f205253383cc5`
（这个 base 是仓库 `kernel/tb323fu-linux-11a25bf8/*/kernel/PROVENANCE.md` 自己声明的）：

| 文件 | sha256 |
|---|---|
| `drivers/clk/qcom/gcc-kaanapali.c` | `6fcd0f5c5725a39a0fc52bf97a0ef2605c329003e2e4d22ed2b2e7072abe5492` |
| `drivers/pinctrl/qcom/pinctrl-kaanapali.c` | `ccf066c64d9697478ed2a2d2ef9a19fa0a463b967415c2e2271836da67a5f5e0` |
| `include/dt-bindings/clock/qcom,kaanapali-gcc.h` | `fbfec4c0b2d88a93561b84fc6eaca0ee59bb84ee2e13c3e91f8f996940bbbe1c` |
| `arch/arm64/boot/dts/qcom/kaanapali.dtsi` | `60d8f77348a12bb8b531320d81262aaf743622c29b5d620e210f8a8715edf6ee` |
| `include/linux/soc/qcom/geni-se.h` | `30f381b699634b240854f4a1f6f73f7418308f32255befbadbfd90f790e454a6` |
| `drivers/spi/spi-geni-qcom.c` | `729cfb397367c028b4657fa7a213a6f9a71de8a9f89d7c9b54aa5187469aa73d` |
| `drivers/pinctrl/qcom/pinctrl-msm.c` | `7e0ed6d16f7e7577c110174b46db8800c92cb53d92ffef7e84ad43b0c7c12d41` |
| `drivers/pinctrl/qcom/pinctrl-msm.h` | `68e7845e7f785a84c476b03b347b09fbf6789de991f4d0684b81d2af6354d814` |
| `drivers/i2c/busses/i2c-qcom-geni.c` | `cf483ae86095771077f8a967536b1ea5d14243a93c7b40b7ab44725052b949e3` |
| `drivers/soc/qcom/qcom-geni-se.c` | `b410341312c63f6c5626f236a2b646f761f2cddac11c18cb63c71b6484650375` |

真机侧（Android 运行时，只读取自 `/sys/firmware/fdt`）：`/srv/y700/g5/ref/android-live-fdt.dtb` =
`2b86f459149d0fbf7ccf2662562792e56c0faa971b939ee01b37e0db8d21caa8`（968,727 B，decompile 出 42,281 行）。
它顺带证实了 **4.8 MHz 试验在真机上确实生效**：`.../spi@1a80000/spi-max-frequency` 实测已是
`0x00493e00` = 4,800,000，而不是原厂 19,200,000。

调试期的临时挂载（Android 侧 `mount -t debugfs none /dev/fs_dbg`，只为读 pinctrl 的
`pinmux-pins`/`pinmux-functions`；不重启就消失，不改任何东西）观察到：gpio48-51 被
`1a80000.spi` 持有、gpio66 被 `spi19.0` 持有（function gpio）、gpio158 走 `gpio-request`。
