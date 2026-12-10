# Y700 五代 kShimC 菜单触摸（移植记录）

目标：让 TB323FU 的 STAR_CHART 启动菜单可以用手指点选要启动的系统，而不只依赖实体音量键 + Power。
本页记录移植的事实基础、协议契约、shim 侧缺口、上机轮次计划和红线。**当前状态：尚未实现，未上机。**

相关入口：[五代设备文档](../README.md)、[五代引导构建](../boot/star-chart-build/README.md)、
[kShimC 快照](../boot/kshim-success-source/README.md)、[依赖准备](../boot/kshim-success-source/DEPENDENCIES.md)。

## 现状（代码侧）

| 事实 | 位置 |
|---|---|
| 五代 runtime 配置里触摸是关的 | `configs/tb323fu_unified_defconfig` 中 `# CONFIG_KSHIM_TOUCH is not set` |
| 现有触摸驱动只有 ST FTM5（I2C GENI） | `src/drivers/st_ftm5.c`、`src/dt/touch.c` 的 `kshim_dt_touch()` 只匹配 `st,fts` |
| Kconfig 里只有一个总开关 | `src/Kconfig`：`config KSHIM_TOUCH`（"Enable DT-selected ST FTM5 touch input"） |
| 菜单侧的触摸落点已存在 | `src/ui/lvgl_port.c` 的 `kshim_lvgl_touch`，`src/core/platform.c` 的 `start_touch` / `menu_frame` / `touch_quiesce` |
| 共享触摸核（旋转、多点、emit）已存在 | `src/drivers/touch.c` + `src/include/touch.h` |
| GENI SPI 主机在 CrDK 补丁层里已有 | `ports/crdk/patches/0002-freestanding-resources.patch`：`CR_GENI_SPI`、`struct CrSpiSegment`、`CrGeniSpiTransfer` |

也就是说：**UI 落点和触摸核不用重写，缺的是"五代这颗触摸屏的 DT 解析 + 控制器驱动 + SM8850P 的引脚/时钟表"。**

## 历史与丢失说明（重要）

Y700 二代（TB320FC / SM8475）的菜单触摸是**做过并上机验证过**的，但那份实现**只存在于构建机
`comfyui:/srv/y700/kshim-gen2/src`**，从未进入 Freedom 仓库，也没有推到任何 Git 远端。该目录已被清理，
以下四处都确认没有副本：Freedom 仓库全部 ref 的历史、`sunflower2333/kShimC`（main / feature/2610 /
integrate/2610-kernel-split / tb323fu-offline-bringup）、GitHub 代码检索、其余已接入主机。

已确认丢失的源码文件（来自 `/root/y700-tools/kshim-c58-export.py` 的清单）：

- `src/drivers/nvt_spi.c`
- `src/include/nvt_dev.h`
- `src/core/platform.c` 中的 NVT 段（`nvt_touch_start`、50 Hz 轮询、`nvt#NN` 日志、handoff 收尾）
- `tests/nvt_frame_test.c`

幸存的**知识**（本页与记忆库已合并收录）：

| 幸存物 | 内容 |
|---|---|
| `devices/lenovo-tb320fc/boot/kshim-slots/`（分支 `main`） | README + `tb320fc_ufs_{a2,b}_defconfig` + `build_runtime.sh`：证明 `CONFIG_KSHIM_TOUCH_NVT_SPI/FW` 这组符号的存在与构建约束 |
| `/root/y700-tools/kshim-gen2-c51..c60.sh` | 每轮的目标与判定方式（c51 = 认领 SE 读 trim id；c58 = host-download + 菜单内 live 引擎） |
| `/root/y700-tools/a180-c60-patch.py` | 二代轴向标定的完整推理与 `KSHIM_TOUCH_ROTATION_270` 结论 |
| OneSSH 记忆库（`comfyui-root` bank） | 寄存器契约、`RESET_STATE_RUNNING=0xa3` 的等待、报告窗解码、坐标映射与踩坑记录 |

**结论：这次是给五代重写，不是在两代之间搬代码。** 二代那颗是 NT36523N，五代这颗是 NT36536，
连内核驱动都不是同一个（见下表），照搬既不正确也没有可搬的东西。

## 五代硬件事实（TB323FU / "baldur" / SM8850P）

来源：`packages/kernel/dts/baldur-touch.dtsi`、`packages/kernel/PATCHES.md`。

| 项目 | 值 |
|---|---|
| 触摸 IC | **NT36536**（NT36523 TDDI 的触摸半区） |
| 内核驱动 | Novatek 自家 host-download 驱动 `drivers/input/touchscreen/nt36536`（补丁 `0164`、`0165`、`0166`、`0167`），**与四代的 `0140` NVT36XXX SPI 驱动并存但不同** |
| 总线 | `&spi19`，vendor 节点 `spi@1a80000 touchscreen@0`，`reg = <0>` |
| compatible | `novatek,NVT-ts-spi` |
| 时钟 | **4.8 MHz**（dtsi 明确：vendor 的 19.2 MHz 在这块屏上不工作） |
| INT | TLMM **gpio158**，`GPIO_ACTIVE_HIGH`，`input-enable; bias-disable` |
| RESET | TLMM **gpio66**，`drive-strength = <16>`，`bias-pull-up`（vendor `tp_reset_gpio`，驱动会脉冲它） |
| 供电 | `&vreg_l4b_1p8 { regulator-always-on; }`；触摸 VDD 常供，驱动不管 supply |
| 笔 | `novatek,pen-support` |
| 固件 | `firmware-name = "novatek/novatek_ts_fw.bin"`；仓库内 `system_files/usr/lib/firmware/novatek/novatek_ts_fw.bin`，**253952 字节**，SHA-256 `a374ce0856f9e61bd62de955e93d2585963a0636ff7390de2248386e896c114f` |
| 面板 | CSOT NT36523，1904x3040 原生，UI 逆时针 270° 后 2560x1600 逻辑 |

**关键推论**：NT36536 走 host-download，固件不跨复位存活（这是二代在同一族芯片上实测过的事实）。
所以 shim 要菜单触摸，就必须在 runtime 里自己把 `novatek_ts_fw.bin` 灌进去，并等复位状态到位——
不能指望 ABL 或 Android 已经把固件加载好。

## NT36536 的 SPI 协议契约

来源：`packages/kernel/patches/0164-Input-touchscreen-import-NT36536-host-download-SPI-d.patch`。
移植时要按这份实现，不要按记忆里的二代版本。

### 页寻址与读写

```c
/* 设页：3 字节写 */
buf = { 0xFF, (addr >> 15) & 0xFF, (addr >> 7) & 0xFF };
/* 写一字节：2 字节写，偏移字节取低 7 位（写掩码 a|0x80 的语义在偏移上体现为 &0x7F） */
buf = { addr & 0x7F, data };
/* 读一字节：先设页，再 { addr & 0xFF, 0x00 } 读 2 字节，返回值在 buf[1] */
```

宏：`SPI_WRITE_MASK(a) = (a | 0x80)`、`SPI_READ_MASK(a) = (a & 0x7F)`、`DUMMY_BYTES = 1`。
批量搬运分块：`NVT_TRANSFER_LEN = 63*1024`（写）、`NVT_READ_LEN = 8*1024`（读）。

### EVENT_MAP 偏移（相对 `EVENT_BUF_ADDR`）

| 名称 | 偏移 |
|---|---|
| `EVENT_MAP_HOST_CMD` | 0x50 |
| `EVENT_MAP_HANDSHAKING_or_SUB_CMD_BYTE` | 0x51 |
| `EVENT_MAP_RESET_COMPLETE` | 0x60 |
| `EVENT_MAP_FWINFO` | 0x78 |
| `EVENT_MAP_PROJECTID` | 0x9A |

### 复位状态（`EVENT_MAP_RESET_COMPLETE`）

```
RESET_STATE_INIT      = 0xA0   // IC reset
RESET_STATE_REK               // ReK 基线
RESET_STATE_REK_FINISH        // 基线就绪
RESET_STATE_NORMAL_RUN        // 正常运行（= 0xA3）
RESET_STATE_MAX       = 0xAF
```

`nvt_check_fw_reset_state()` 的等待是 10 ms × 50 次（`RESET_STATE_INIT` 才是 10 次）。
二代的实测教训直接适用：**只等到下载步骤里的 0xA0..0xAF 区间不算数**，必须读到
`0xA3`（normal run）才算报告窗可用；早读会拿到 `ff 00 00 …` 之类的垃圾帧，checksum 永不为 0。

### 寄存器发现与关键地址

NT36536 的 memory map 按芯片版本/trim 选择，候选在 `nt36xxx_mem_map.h`（例如
`NT36536_cascade_memory_map.EVENT_BUF_ADDR = 0x130900`）。runtime 里必须**先读 chip ver / trim
再选表**，不能写死。相关硬件寄存器地址（新式 TDDI）：

| 用途 | 地址 |
|---|---|
| `chip_ver_trim_addr` | 0x1FB104 |
| `swrst_sif_addr` | 0x1FB43E |
| `crc_err_flag_addr` | 0x1FB535 |

（旧式带 ISP 的表是 0x3F004 / 0x3F0FE / 0x3F135，legacy 是 0x1F64E / 0x1F01A；五代实际命中哪张表由 trim 决定。）

### 启动与固件下载序列（内核侧顺序，shim 要复刻的核心）

1. `nvt_bootloader_reset()` → 复位脚与 SIF 复位（`swrst_sif_addr` 上写 0x55 / 0xAA / 0x69 一组）
2. `nvt_boot_ready()`：`BOOT_RDY_ADDR` 写 1，等 5 ms；无 HWCRC 时再写 0 并把 `POR_CD_ADDR` 写 0xA0
3. host-download：按 BLD/ILM/DLM 的长度与目标地址分块写（`TX_AUTO_COPY_EN` 写 0x69 或 0x56，取决于 `auto_copy` 检查方式），随后 CRC 校验（`DMA_CRC_EN_ADDR` / `BLD_ILM_DLM_CRC_ADDR` / `DMA_CRC_FLAG_ADDR`）
4. `nvt_check_fw_reset_state(RESET_STATE_NORMAL_RUN)` → 等到 0xA3
5. `nvt_fw_crc_enable()`：清 `EVENT_MAP_RESET_COMPLETE`，`EVENT_MAP_HOST_CMD` 写 0xAE
6. 之后进入事件轮询

## shim 侧要实现的四块

1. **DT 解析**：`novatek,NVT-ts-spi` 分支——SPI 父节点（`qcom,spi-geni`，reg `0x1a80000`）、cs、
   `irq-gpios` / reset（当前 `kshim_dt_touch()` 只认 `fts,irq-gpio`/`fts,reset-gpio`）、`spi-max-frequency`、
   pinctrl 状态、clocks。结果要能填 `struct CrQupResources`（`geni`、`vote`、`rcg`、`ahb_halt[2]`、
   `serial_halt`、`bus_pins[2]`、`irq_pin`、`reset_pin`、`cmd_db`、RPMh TCS 等）。
2. **SM8850P / kaanapali 的引脚与时钟表**（当前最大的硬缺口）：
   `src/dt/gpio.c` 的 `kshim_dt_soc()` 只认 8150/8250，`CrAndroidPin` / `CrAndroidClock`
   （在 `ports/crdk/patches/0002`）也只有这两张表，所以对 kaanapali 一律返回 NULL。
   - 引脚：`src/dt/keys.c` 已经有 kaanapali 的线性 TLMM 规则可直接复用——
     DT base `0xf100000`（已含 bank 移位，**不能再加 canoe 的 0x100000**），
     普通 GPIO 寄存器 = `base + N*0x1000 + 4`，常规脚 0..216（217 是 UFS reset 专用，排除）。
     gpio158 / gpio66 都在范围内。
   - 时钟：需要 SM8850P 的 GCC clock id → `{vote, mask, halt, rcg}`。做法与当年给 SM8475（"cape"）
     补表相同：从板级源码里的 vendor GCC 驱动与 `dt-bindings/clock/qcom,gcc-*` 头把 SPI19 的
     se-clk / m-ahb / s-ahb id 及对应寄存器偏移推出来。**不要**去改 `ports/crdk/patches/*` 的已有补丁，
     那会破坏 `UPSTREAM.json` 记录的补丁哈希；新增能力优先落在 kshim 自己的 `src/dt/` 里。
3. **控制器驱动** `src/drivers/nvt_spi.c` + `src/include/nvt_dev.h`：按上面的契约实现
   认领 SE → 复位 → 读 trim/chip ver → 选 memory map → host-download 固件 → 等 0xA3 →
   周期轮询报告窗 → 解码触点 → 交给共享触摸核；以及 quiesce（handoff 前干净放手）。
4. **生命周期接入** `src/core/platform.c`：按触摸种类分派（FTM5/I2C 与 NVT/SPI 两套），菜单帧循环里
   20–50 ms 轮询（二代实测 20 ms 可用），`kshim_platform_prepare_handoff()` 里 teardown。
   **这一条做不好就会把 Android 的触屏搞坏**——`CONFIG_KSHIM_TB323FU_ANDROID_TOUCH_4M8`
   就是为这类交接回归而存在的（把原厂 NVT 的 SPI 频率降到 4.8 MHz 再交接）。

### Kconfig / 构建

- 新增 `CONFIG_KSHIM_TOUCH_NVT_SPI`（驱动与 GENI SPI 传输）与 `CONFIG_KSHIM_TOUCH_NVT_FW`
  （内嵌 host-download 固件），与既有 `CONFIG_KSHIM_TOUCH` 的关系要定清楚：后者目前语义是
  "DT-selected ST FTM5"，改名或加并列开关都可以，但**别让四代配置被顺带打开触摸**。
- CMake：`set(CRDK_GENI ${CONFIG_KSHIM_TOUCH})` 要覆盖 NVT 分支；固件 blob 内嵌可照
  字体 blob 的做法（`configure_file(... ui_font_blob.S.in)` + `OBJECT_DEPENDS`）。
- 固件来源用构建参数传（二代是 `-DKSHIM_NVT_FIRMWARE=<path>`），仓库里现成有
  `system_files/usr/lib/firmware/novatek/novatek_ts_fw.bin`，把它的 SHA-256 写进构建校验。
- **4 MiB 槽位是硬上限**：固件 blob 就占 248 KB，加上 STAR_CHART 字库与现有 runtime，
  每轮都要 `stat -c %s build/*/kShimC.bin` 断言 4194304，接近上限时先看 size 报告再决定取舍。

## 上机轮次计划（实机回来后再跑）

| 轮 | 做什么 | 唯一判定证据 |
|---|---|---|
| R0 | 基线：无触摸的 `tb323fu_unified_defconfig` runtime 编译通过、4 MiB | `build/baseline/kShimC.bin` size/sha |
| R1 | 认领 SPI19 SE、pinmux、clock；只读 chip ver / trim | ramlog `kshim: nvt stage=… id=…` |
| R2 | reset 脉冲（gpio66 低 10 ms）+ int（gpio158）配置；读 FW info 块与 x_max/y_max | `nvt: fwinfo …` |
| R3 | host-download `novatek_ts_fw.bin`；等 0xA3 | `nvt: dl step=… err=0`、`nvt: run st=a3 polls=…` |
| R4 | 20 ms 轮询报告窗 → 解触点 → 喂 `kshim_touch` → 菜单可点 | `nvt: live … good=…`、`tch#` 行的 raw/nat/ptr |
| R5 | 轴向标定 + handoff teardown（含 Android 触屏回归） | 单点定点日志；Android 侧点击/息屏唤醒复测 |
| R6 | 主机侧解码测试、defconfig 打开、文档收口 | `just check` + kshim host tests |

### 轴向标定流程（不要照抄二代结论）

二代（NT36523N）最后是 `KSHIM_TOUCH_ROTATION_270`，原因是那颗模块的触摸矩阵相对面板扫描轴
转了 90°。**五代这颗必须重测**，方法固定：

1. 只用**单点定点**，不用"按顺序点四角"当观测（那是二代误判轴向的直接原因）。
2. 每条日志同时打三套坐标：`raw`（控制器原始）、`nat`（经触摸核 rotation 后）、`ptr`（进 LVGL 后）。
3. `native = raw / N`，N 是控制器的超采样系数（二代是 10，raw 量程 16000x25600 → 1600x2560）；
   五代的量程要由 R2 读到的 x_max/y_max 决定，不要沿用。
4. `kshim_lvgl_touch` 再按 `CONFIG_KSHIM_UI_ROTATION_CCW=270` 转到横屏逻辑坐标；
   **触摸核这一层不要重复旋转**（`rotation` 与 `flip_x/flip_y` 二选一，别两边都转）。

### 日志怎么读（二代踩过的坑，直接适用）

- 载荷内核里的 `y700_ramlog` 会把 shim 的 ring 回放进 dmesg：`dmesg | grep -E 'nvt#|tch#|kshim:'`。
- **同一轮 `bytes=/lines=` 与上一轮完全相同 = 陈旧回放**，别当成新证据。
- 环缓冲一行只有约 60 字符，长行会被切；关键字段要放在行首附近。

## 红线

- 只碰共享 `boot_a`；**绝不**改 `recovery`、`dtbo`、`vbmeta`、`vendor_boot`、`super`（patched bootloader
  只放宽 `boot`，改 recovery 曾把整个 slot 标成 unbootable，最后靠 EDL 重写分区表才救回）。
- 每次写 boot 分区：先备份 → 写 → **整分区读回 sha256 与镜像比对**。设备侧永远用
  `/dev/disk/by-partlabel/boot_<slot>`，UFS 盘符会漂。
- 每轮只改一件事，改完先看证据再改下一处；不要把多轮揉进一次刷写。
- 构建脚本里不要用 `nm … | grep -q`（`set -o pipefail` 下 grep 早退会让 nm 收到 SIGPIPE(141)，
  检查会永远误报或永远漏报）；先把 nm 输出落到文件再 grep。
- 配置的真凭据是 `build/<name>/generated/include/config.h`，不是 flags.make（Ninja 对象目录叫
  `kShimC.elf.dir`，且 `-D` 类选项不在那里）。
- `KSHIM_DIAG_*`、`KSHIM_QUIRK_*`、`KSHIM_GEN2_ENTRY_VIA_HEADER` 这类是 **CMake 选项而非 defconfig 符号**，
  漏传会让 `config.h` 相同但代码布局不同、sha 对不上。

## 环境与构建（/srv/y700 已重建）

`/srv/y700` 之前被清理，现在按下面的布局重建，**这次代码只在 git 分支里，不再放野树**：

```
/srv/y700/repo          clone 本仓库，工作分支 y700-gen5
/srv/y700/kshim/src     kshim 工作树（快照副本 + 固定依赖，rsync 单向同步，排除 lib/ third_party/ build/）
/srv/y700/kshim/src/build-venv    kconfiglib（genconfig 在 PATH 里）
/srv/y700/g5/artifacts  每轮 kShimC.bin
```

依赖固定版本见 [DEPENDENCIES.md](../boot/kshim-success-source/DEPENDENCIES.md)：
CrDK `b6c33351…`、picolibc `f7edb086…`、LVGL `7f07a129…`、libfdt 取自 kShimC `82ce6eaa…`
并补 `#include <stdlib.h>`（适配后 SHA-256 `132cb14b…` 校验）；`ports/crdk/patches/*.patch` 先统一 LF。

基线构建：

```sh
cd /srv/y700/kshim/src
export PATH="$PWD/build-venv/bin:$PATH"
python3 tools/build_runtime.py --config configs/tb323fu_unified_defconfig --out build/baseline --jobs 16
```

产物必须恰好 4194304 字节
重建工作树时的两个已踩过一次坑（都会以奇怪的方式失败）：

- **rsync 的 exclude 要锚定层级**：`--exclude 'lib/'` 不带前导斜杠会连快照里的
  `src/include/lib/` 一起排掉，构建时报 `fatal error: lib/stdport.h: No such file or directory`
  （`src/include/kshim.h` 引用它）。正确写法是 `--exclude '/lib/' --exclude '/third_party/'
  --exclude '/build/' --exclude '/build-venv/'`。
- **`--delete` 会带走 venv**：`build-venv` 不在源里，rsync 不排除它就会删掉，
  然后 `genconfig` 消失、CMake 配置阶段报错。上面那条 exclude 同时解决这件事。
- **新 build 目录要先落 `.config` 再跑 `cmake`**：`build_runtime.py` 自己会写 `.config`，
  但出货轮还要 `runtimeCmakeArgs` 与 BearSSL/公钥头这些额外 `-D`，只能先手工 configure 一次；
  而空目录里 cmake 会按 Kconfig **默认值**生成 `.config`，于是
  `CMake Error: KSHIM_DISK_BOOT requires CONFIG_KSHIM_UFS_NATIVE_IO and CONFIG_KSHIM_UFS_SETTINGS`。
  正确顺序（层3b / R1a-fix 都这么走，`.config` 与 `build/r1aobs-disk/.config` 逐字节相同）：

  ```sh
  mkdir -p build/<round>
  sed -E 's/^CONFIG_KSHIM_UEFI_TEST_MENU=.*$/# CONFIG_KSHIM_UEFI_TEST_MENU is not set/' \
      configs/tb323fu_touch_r1_defconfig > build/<round>/.config
  cmake -S . -B build/<round> -G Ninja -DKSHIM_STANDALONE=OFF -DKSHIM_RUNTIME_SLOT_SIZE=0x400000 \
        -DKSHIM_UEFI_PAYLOAD= -DCMAKE_BUILD_TYPE=Release \
        -DKSHIM_TB323FU_ANDROID_TOUCH_4M8_TRIAL=ON \
        -DKSHIM_DISK_BOOT_BEARSSL=/srv/y700/g5/deps/bearssl \
        -DKSHIM_DISK_BOOT_KEY_HEADER=/srv/y700/g5/deps/armada_disk_boot_key.h
  python3 tools/build_runtime.py --config configs/tb323fu_touch_r1_defconfig --out build/<round> --jobs 16
  ```
- **上机前必做特征串差分**：`boot/runtime-feature-diff.py <出厂 TB323FU.bin> <候选 kShimC.bin>`。
  规则是"候选可以**多**特征，但绝不能**少**"——层3 那次整块磁盘引导被编译掉，4 MiB 尺寸与构建日志
  都不报错，只有特征串能看见（`ARMADA_LINUX_MIRROR_V1` 1→0）。

；`build_runtime.py` 会拒绝未定义符号并写 `validation.json`（`hardware_tested: false`）。
**离线构建通过只说明编译链接成立，不代表真机验收。**

## R1a 已落地的代码（离线完成，未上机）

轮次拆细了一次：**R1a 只读设备树并把事实打出来，不写任何 MMIO**；真正去 claim 时钟、
读 trim 是 R1b。理由很直接——SM8850P 的 GCC 寄存器表还没有从 vendor 源码转录出来，
在没核实偏移之前往 QUP 的时钟寄存器写值就是拿启动冒险。

新增/改动都在 `devices/lenovo-tb323fu/boot/kshim-success-source/`：

| 文件 | 内容 |
|---|---|
| `src/include/nvt_dev.h` | NT36536 的线协议契约（页寻址、读写位、EVENT_MAP、RESET_STATE、host-download 寄存器），全部来自补丁 0164 |
| `src/include/nvt_spi.h`、`src/drivers/nvt_spi.c` | 协议驱动：`set_page` / `read_bytes`（按 0x80 边界自动翻页）/ `read_u24` / `reset_state` / `probe_identity`；总线是函数指针，主机测试可以用假总线 |
| `src/include/touch_nvt.h`、`src/dt/touch_nvt.c` | 设备树读取：SE 基址、cs、`spi-max-frequency`、INT/RESET 脚（kaanapali 线性 TLMM 规则）、pinctrl 状态里的脚名、GCC clock id；外加 `kshim_nvt_report()` 回显 |
| `src/Kconfig` | `KSHIM_TOUCH` 改成伞形开关，下面 `KSHIM_TOUCH_ST_FTM5`（默认 y，保持既有行为）、`KSHIM_TOUCH_NVT_SPI`、`KSHIM_TOUCH_NVT_PROBE_ONLY`（默认 y） |
| `CMakeLists.txt` | 按 FTM5 / NVT 分别选择源文件 |
| `src/core/platform.c` | `nvt_probe_report()`：PROBE_ONLY 时在菜单启动前回显 DT 事实；Novatek 机型上跳过 FTM5 认领 |
| `configs/tb323fu_touch_r1_defconfig` | 独立实验配置，**没有动** `tb323fu_unified_defconfig`，出货配置保持不变 |
| `tests/nvt_test.c` | 协议编码、RESET_STATE 判定、线性 TLMM 地址、假总线身份探测（全 0 / 全 FF 必须判"没有芯片"）、翻页读取、以及一份 baldur 形状合成设备树的解析断言 |

合成树上 `kshim_nvt_report()` 的输出形态（就是 R1a 要在板子上看到的东西）：

```
nvt dt se=1a80000+4000 cs=0
nvt dt hz=4800000 pen=1 bus=qcom,spi-geni-qcom
nvt dt int=158 addr=f19e004
nvt dt rst=none
nvt dt pin0=158:ts-int-default-state
nvt dt pin1=66:ts-reset-default-state
nvt dt clocks=2
nvt dt clk0=132 se
nvt dt clk1=133 ahb
nvt dt gcc=100000+14000 (not touched)
```

`rst=none` 是有意的：TB323FU 的触摸节点只声明 `irq-gpios`，复位脚只存在于 pinctrl 状态名里
（`ts-reset-default-state` → `gpio66`），所以 `pin0`/`pin1` 两行才是复位线的真正来源。
`clocks=` 那两行就是 R1b 需要的输入——板子上真实 ID 是几，跑一次 R1a 就知道。

## 本地构建工作区（不需要实机，也不需要往构建机搬文件）

移植期绝大多数验证是离线的：编 runtime、跑主机测试。本机 `/root/y700-build` 就是为这个建的，
结构与 comfyui 一致，`local-setup.sh` 可重复执行：

```sh
/root/y700-build/local-setup.sh                       # 快照 -> 工作树 + 固定依赖 + venv
cd /root/y700-build/kshim/src && export PATH="$PWD/build-venv/bin:$PATH"
python3 tools/build_runtime.py --config configs/tb323fu_unified_defconfig --out build/baseline-local --jobs 8
python3 tools/build_runtime.py --config configs/tb323fu_touch_r1_defconfig --out build/touch-r1 --jobs 8
cmake -S tests -B build/host-tests -G Ninja && cmake --build build/host-tests -j 8 && ctest --test-dir build/host-tests
```

环境要求，其中两条会以最奇怪的方式失败：

- apt 需要 `cmake ninja-build device-tree-compiler rsync python3-venv g++-aarch64-linux-gnu binutils-aarch64-linux-gnu`
  （`tests/CMakeLists.txt` 用 `find_program(DTC_EXECUTABLE dtc REQUIRED)`）。
- **Python 必须 ≥ 3.12**：`ports/crdk/prepare.py` 调 `tar.extractall(..., filter="data")`，
  3.11 下直接 `TypeError`，报出来是 "Cannot prepare pinned CrDK and verified patches"。
  本机用 `uv python install 3.12` + `uv venv --python 3.12 build-venv` 解决。
- 本地 aarch64 gcc 与构建机版本不同（本机 12.2，comfyui 13.3），**产物 sha 不会相同**；
  要对照可复现性就在 comfyui 上编（基线 4 MiB 已在两处各自 PASS：comfyui `68da8b53…`）。

测试环境的已知差异：`-DKSHIM_TEST_MENU_STYLE=STAR_CHART` 时 `lvgl_test` 与 `lvgl_hdk_test` 会失败
（`KSHIM_UI_CONFIRM_DURATION_MS` 断言），用默认 FLAT 风格跑就通过；这不是移植引入的。

写这套测试时踩到的 `dt_*` / libfdt 规则（下次别再猜）：

- `dt_reg()` 不接受"没有 ranges 就是恒等映射"：simple-bus 必须显式给 `ranges`（空属性 = 恒等）。
- `dt_specifier()` 严格按 cell 数解析，夹具里 `fdt_setprop` 的长度必须是数组元素个数，
  复用一块 scratch buffer 时写 `sizeof(blob)` 会把多余垃圾 cell 塞进属性里。
- `compatible` 是 NUL 分隔的字符串列表，不是 `char *[]`。
- 断言失败在 ASan 下会刷出上 G 的 `DEADLYSIGNAL`；调试时用 `ASAN_OPTIONS=handle_segv=0`，
  诊断写 `stderr`（stdout 在 abort 前不会刷新）。

## 代码怎么到构建机（分支暂不推远端期间）

`y700-gen5` 现在只存在于本机，GitHub 上那份还停在 `2605ebca`，所以 **comfyui 不能靠 `git pull`
拿到新代码**。约定：

1. **本地仓库 `y700-gen5` 是唯一真源**，每轮改动先在那里提交（不推送）。
2. **已升级为 git bundle 直连**（2026-12-10，比逐文件 `file_write` 原子且省得多）：
   开发容器里
   `git bundle create /tmp/y700-gen5-ahead.bundle upstream/main..y700-gen5`
   → `scp` 到 `comfyui:/srv/y700/transport/`
   → 在 `/srv/y700/repo` 里 `git fetch <bundle> y700-gen5 && git reset --hard FETCH_HEAD`。
   为此在 comfyui 的 `/root/.ssh/authorized_keys` 加了容器专用密钥
   （`~/.ssh/comfyui-sync`，注释 `y700-gen5-sync-from-devcontainer`；容器 `~/.ssh/config` 里是
   `Host comfyui`）。**这条通路是临时方便，不用了就从那行 authorized_keys 删掉。**
   之后 rsync 方向仍是 **仓库 → 工作树**（exclude 必须带前导斜杠锚定），反向不要同步。
3. 每轮构建产物落 `/srv/y700/g5/artifacts/`，sha256 记进轮次表。
4. 等实机验证完成，再 `git push -u origin y700-gen5`；届时 comfyui 侧改回 `git pull` + rsync。
5. 任何时候都不要把 `/srv/y700/kshim/src` 里的手工改动当作可以累积的资产——它是一次性构建树，
   会被 rsync 覆盖。**代码只长在 git 里**，这条是上次源码丢失的直接教训。

## 设备实测盘查（2026-12-09，实机 192.168.31.23）

连法：平板上开了系统 sshd（`sudo systemctl enable --now sshd.service`，或 Freedom Control 的 SSH 开关）。
注意镜像默认 `systemctl disable sshd.service`，且 USB 那条 `armada-usb-ssh.socket` **只允许密钥登录**；
MTP 打开时 NCM/USB-SSH 会下去（与 `sshd.service` 互斥）。

| 项 | 实测值 |
|---|---|
| 系统 | `ArmadaOS-Freedom 20261122.8a01bc5`，内核 `7.2.6`，ostree/bootc 部署 |
| 机型 | `model = "Lenovo Legion Tab Y700 5th Gen"`，`compatible = "lenovo,baldur qcom,kaanapali"` |
| **kShimC 在跑** | `/proc/device-tree/chosen/` 里有全套 `kshim,*`：`boot-timing-ms`、`boot-entry-counter-ms`、`mmu-early`、`next-action`、`last-boot-v1`、`launcher-settings-version`、`settings-build = native-ufs-settings-v3`、`edl-request-*` |
| 引导源 | `armada,boot-source = armada_boot`、`armada,boot-stage = os`、`armada,root-medium = internal` |
| **ArmadaOS 引导分区** | `ARMADA_BOOT` **1 GiB**（挂载为 `/boot`，ext4，BLS `ostree-1.conf`）、`ARMADA_BACKUP` **2 GiB**（shim 设置区 + 恢复） |
| **`boot_a` / `boot_b` 是原厂 Android** | 两者 sha256 相同 `88bb20d165ddeac98511d2783af8df7c731f5f4e20015d96d8ef12e2fa3550a7`，96 MiB（`sde12` / `sde54`），**里面没有 kShimC** |
| 其它分区 | `dtbo_a/b` 72 MiB、`init_boot_a/b` 8 MiB、`vendor_boot_a` 96 MiB、`vbmeta_a` 64 KiB（`AVB0` 头在）、`super` 20 GiB、`misc` 1 MiB（`sda4`）、`userdata` 128 GiB |
| `efisp` | 3 MiB，**非空**（偏移 0 是 `MZ`，PE 头）：引导链已被改过（免解锁那条），不要乱动 |
| 触摸（Linux 侧） | `nt36536_ts` 已加载，SPI 设备 `spi0.0`，路径 `soc@0/1ac0000.geniqup/1a80000.spi/spi_master/spi0/spi0.0` |
| 触摸 DT（Linux 侧） | `spi@1a80000`：`compatible="qcom,geni-spi"`、`reg=<0 0x1a80000 0 0x4000>`、`interrupts=<0 0x358 0x04>`、`clocks=<0x2e 0x77>`（`se`）、`pinctrl-0=<0x83 0x84>`；子节点 `touchscreen@0` `irq-gpios=<&tlmm 0x9e 0>` = **gpio158** |
| 触摸 DT（shim 看到的原厂 Android 侧） | 路径 `/soc/qcom,qupv3_4_geni_se@1ac0000/spi@1a80000/novatek@0`，`spi-max-frequency` 在**父节点**上（19.2 MHz → `tb323fu_android_touch.c` 就地改成 4.8 MHz） |
| 设备上的打包/刷写工具 | `/usr/libexec/armada/kshim-tools/`：`MultiBootKernelPatcher`、`UnpackTool`、`avbtool.py`、`repack_boot_v4.py`；编排脚本 `armada-kshim-prepare` / `armada-kshim-sync` / `armada-kshim-state` / `armada-bootimg-update` / `armada-bootimg-finalize` |
| 刷 `ARMADA_BOOT` 的东西 | `armada-bootimg-update`、`armada-bootimg-finalize`、`libarmada-update-ab.so`、`armada-installer`、`armada-boot-hotkeys` |
| bootimg 几何 | `/usr/lib/armada/bootimg-args`：`--base 0x10000000 --pagesize 2048 --kernel_offset 0x00008000 --ramdisk_offset 0x06000000 --tags_offset 0x00000100 --header_version 0 --os_version 12.0.0`，`ARMADA_CMDLINE_MAX=512` |
| 日志/证据通道 | `ramoops@c2000000` 保留区在（`/sys/fs/pstore` 当前为空，取法待确认）；`kshim-firmware@…` 有 22 个保留区；`/chosen/kshim,*` 可读出 shim 计时与设置 |

**已做的备份**：`boot_a` 全量 96 MiB → 构建侧 `/root/y700-backups/boot_a-stock.img`（sha `88bb20d1…` 一致）、
`dtbo_a` → `dtbo_a.img`（sha `0b7e6640f4ab7296a142c421d2e9040f2815dd3b1e0e1bcda87c89cb8e228426`）、
Linux 侧 DT → `live.dts`。**`boot_a` 与 `boot_b` 内容相同**，且都不是 ArmadaOS 的引导，
所以刷 `ARMADA_BOOT` 出问题时，Android 侧的 boot 完好，恢复面比二代宽。

### 对移植计划的直接影响

1. **不要往 `boot_a` 刷五代 runtime。** 五代的 shim 在 `ARMADA_BOOT` 载荷里（`armada,boot-source=armada_boot`），
   `armada-kshim-*` 那套的 `PROFILE` 写的是 `lenovo,elden/qcom,sm8750`（四代），正是上游文档说的
   "不能把它当作五代已完成的 OTA 支持"。五代的刷写路径要先从 `armada-bootimg-update` /
   `armada-bootimg-finalize` / `kshim-tools/MultiBootKernelPatcher` 这条确认。
2. 好消息是**菜单已经在跑**，只是触摸关闭：`tb323fu_unified_defconfig` 里
   `# CONFIG_KSHIM_TOUCH is not set`。所以移植目标就是"把 NVT/SPI 触摸装进现在这个 runtime"，
   不是引入新的引导链。
3. **五代 Android DT 里 `spi-max-frequency` 挂在控制器父节点**（不是子节点），这与 Linux 侧 dtsi 的写法不同；
   驱动读频率时要按 shim 看到的这份来。
4. 证据通道要先落实：先确认 shim 的日志环怎么取（`ramoops@c2000000` 为空说明不是 pstore 自动导出，
   可能需要显式读那块保留区），否则 R1 之后的轮次没有观测手段。

### 启动器到底装在哪里（已确定，这条决定刷写与回滚方案）

**启动器 runtime 在 `boot_a` / `boot_b` 里，但是压缩的**，所以任何按明文字符串的分区搜索都会扑空。实测结构：

```
boot_a (96 MiB, ANDROID!)
  0x0000  android boot header：kernel_size = 0x0107c2ed (17,285,869 B)，ramdisk 字段处记 1584 B
  0x1000  gzip 流（1f 8b 08）
          └─ 解开得 44,892,636 B：
               [0 .. 0x26d0000)        Linux（ARMd=ARM\x64 EFI Image 样式）
               [0x26d0000 .. +4 MiB)   kShimC runtime（STAR_CHART 菜单、写 /chosen 的那位）
               紧接其后                另一个 ANDROID! 头（内层 Android boot）
  0x5ffffc0 AVBf 尾部
```

`boot_a` 与 `boot_b` **内容完全相同**（sha `88bb20d1…`），即两槽各自带着同一套「Android 内核 + 启动器 + 内层 Android boot」。
这与上游 EDL 文档的说法一致：两槽保留原有 Android 内核与 ramdisk，另加 Freedom 启动器与 Linux 入口描述；
更新与回滚期间 `boot_a`/`boot_b`/槽位选择/用户数据保持原状，Linux 内核与 initramfs 走 `ARMADA_BOOT`(1 GiB ext4)。

由此得到的三条硬结论：

1. **要换启动器就得重写 `boot_a`（gzip 容器）**，不是往 `ARMADA_BOOT` 放文件，也不是替换 `/usr/share/armada/update-boot/runtimes/TB323FU.bin`
   （那只是 rootfs 里的暂存件）。设备上的 `armada-bootimg-update` / `armada-bootimg-finalize` 在
   `boot-medium-gate` 判定 `internal` 时**故意拒绝写入**，所以没有受支持的设备侧启动器写入通道；
   正路是 EDL 部署包 / 安装器那条（`docs/edl-package.zh-CN.md`、`edl-devices.json`）。
2. **回滚面比二代好**：`boot_b` 是一份与 `boot_a` 完全相同的活副本。只写 `boot_a` 的话，
   万一它起不来，`boot_b` 仍在原位可作 dd 源；再加上已备份的 `boot_a-stock.img`，不必然要进 9008。
   但**一次只动一个槽**，且写后必须整分区读回比 sha256。
3. **`boot_a` 里的 runtime 与 rootfs 暂存件是同一份**（按 64 字节前缀重新定位到 `0x26d0000`，
   逐字节相同，sha256 `086fba1daf6a3888fdf0abceb7e9af3f3e639401b3387e6207907e46871aa95f`）。
   早先记录的"版本不一致"是**提取边界取错**造成的误报，已更正：改 runtime 重打包的效果可以直接归因，
   不需要拿"版本不同"当解释。

启动器身份的证据链（都来自实机）：`/proc/device-tree/chosen/` 里的 `kshim,*`
（`boot-timing-ms`、`boot-entry-counter-ms=4823`、`mmu-early`、`settings-build=native-ufs-settings-v3`、
`launcher-settings-version=4`、`last-boot-v1`、`next-action`、`edl-request-*`）+ `armada,boot-source=armada_boot`
+ `armada,root-medium=internal`；OS 侧解码器在 `/usr/lib/armada/updates/boot_context.py`
（写明 "kShim evidence sources: 1 firmware bootargs, 2 firmware initrd bootconfig"，
witness 路径 `/sys/firmware/devicetree/base/chosen/armada,boot-witness`）。

`/usr/share/armada/update-boot/edl-devices.json` 里 TB323FU 的机型档案（这就是官方刷写地图的一部分）：

| 字段 | 值 |
|---|---|
| `displayName` | Lenovo Legion Y700 Gen 5 |
| `compatible` | soc `SM8850`，device `baldur`；`required` `lenovo,baldur` + `qcom,kaanapali`；`forbidden` `lenovo,elden`、`qcom,sm8750` 等 |
| `runtimeConfig` | **`configs/tb323fu_unified_defconfig`**（`runtimeSource` = `devices/lenovo-tb323fu/boot/kshim-success-source`） |
| `runtimeCmakeArgs` | **`-DKSHIM_TB323FU_ANDROID_TOUCH_4M8_TRIAL=ON`**（交接时把原 Android 触摸控制器限到 4.8 MHz）；四代与 TB710FU 为 `OFF` |
| `bootPartitionBytes` | 100663296 |
| `diagnosticMode` | `verbose`（去 `quiet`/`loglevel=`，补 `loglevel=8 ignore_loglevel printk.time=1 initcall_debug rd.debug`） |
| `extraArgs` | `baldur.end=hold`、`cpuidle_psci_domain.allow_cluster_off=0`、`msm.dpu_use_virtual_planes=0` |
| `earlyDrivers` | `qcom_pil_info`、`qcom_common`、`qcom_sysmon`、`qcom_q6v5`、`qcom_q6v5_pas`、**`nt36536_ts`** |
| `firmwareSha256` | `novatek/novatek_ts_fw.bin` = `a374ce08…`（与仓库内那份一致）、`gen80200_zap.mbn` = `2d56c203…` |

**给触摸移植的一个直接利好**：`novatek/novatek_ts_fw.bin` 已经在启动器要求早加载的固件清单里，
且五代 `extraArgs`/`earlyDrivers` 都是现成的 —— 说明 runtime 侧本来就具备"早加载固件"的机制，
host-download 用的 blob 可以从同一份文件取（sha 已有官方记录，可直接做构建校验）。

### 更正：不存在"第二段启动链补丁容器"（上一轮的误判）

上一轮记录说 runtime 之后紧跟一段 3,298,044 字节的 `ANDROID!` + `ARMd` 容器 —— **这是错的**。
按 manifest 逐条目定位后，容器在 `0x2ad01dc` 就结束了（解压总长 44,892,636 B），
runtime 之后只剩 476 字节：两个 64 B 选择器存根 + 60 B manifest 头 + 4 条 `56+nameLen` 条目。

那些标记其实是 **4 MiB shim 自己 rodata 里的字符串常量**，都能在源码里对上：

| 标记 | 出处 | 出厂 runtime 内偏移 | 我们 R0 自研 runtime 内偏移 |
|---|---|---|---|
| `KSCFGR1` | `src/core/storage_config.c`（启动器设置记录） | `0xdaf68` | `0xce910` |
| `KSBOOTL1` | `src/core/storage_config.c`（`KSHIM_BOOTLOG_MAGIC`） | `0xdaf70` | `0xce918` |
| `ARMUPD1` | `src/include/update_trial.h`（升级试用记录） | `0xdaf80` | `0xce928` |
| `VNDRBOOT` / `AVB0` | `src/core/storage_ab.c`（校验 vendor_boot / vbmeta 分区魔数） | `0xdaf50` | `0xce8f8` |

顺带一个好消息：自研 runtime 里同一批魔数都在，说明"存储 / 设置 / 升级试用"这套机制
**没有**被我们的构建丢掉 —— 自研 runtime 是出厂 runtime 的正当替身（源码树也确认是同一棵，
`runtimeSource = devices/lenovo-tb323fu/boot/kshim-success-source`）。

于是重写 `boot_a` 的不变量收敛成一条，且可以机器判定：

> **解压后的容器里，只有 `[0x26d0000, 0x2ad0000)` 这 4 MiB 变；其余字节、manifest、AVB vbmeta 块
> 全部逐字节不变。**

这条由 `devices/lenovo-tb323fu/boot/boot-shim-swap.py` 的闸门 I1–I5 强制，不再靠人盯。

### 实机锁与 root 状态（2026-12-09，adb 序列号 `HA2PT55G`，当时在 Android 侧）

| 属性 | 值 |
|---|---|
| `ro.boot.flash.locked` | **1** |
| `ro.boot.verifiedbootstate` | **green** |
| `ro.boot.veritymode` | enforcing |
| `ro.boot.vbmeta.device_state` | locked |
| `ro.boot.slot_suffix` | `_a` |
| `ro.product.model` | TB323FU |
| Android 侧 `su` | 不存在（**未 root**） |

**这台 TB323FU 既没解锁也没 root**，ArmadaOS 是在 `locked + green` 下跑起来的，靠的就是上面那段启动链容器
（与上游给 TB710FU 记录的 `testkey` 链、给 TB323FU 记录的 RAM-patched ABL 链同族）。
因此比二代多一条约束：**所有动作都要维持 locked/green 可成立**，不能假设 fastboot 可用，也不能假设 root 可用。
另注：固件是 **国行** `TB323FU_CN_OPEN_USER_Q00020.0_A16_ZUXOS_2.0.12.088_ST_260610`，
上游五代文档的实测机是 ROW，国行这条路径本来就标着"未实测"。

USB 实测：comfyui（192.168.31.3）上 `adb` 认到 `17ef:7fde Lenovo LEGION Y700 Gen5`；
设备在 Android 时 ArmadaOS 的 22 端口关闭，两侧切换靠启动器菜单或热键。

### 层1 上机后的独立确认（OS 自己报的，不是我的哈希推算）

写完 `boot_a`（`ab258f99…`）重启进 Android，adb 读：`ro.boot.verifiedbootstate=green`、
`ro.boot.flash.locked=1`、`ro.boot.slot_suffix=_a`。也就是说不只是"原厂安装器留下的 boot/init_boot
哈希不匹配也能 green"，**我们自己重打包的那份同样 locked+green 启动**，且启动器菜单与 Android
触屏都正常。

### AVB 实测：boot / init_boot 的 hash descriptor 在这台机器上不构成闸门

这条回答"改 `boot_a` 会不会让 locked 机器变红或不启动"，全部来自实测
（国行 ZUXOS 2.0.12.088，`flash.locked=1` + `verifiedbootstate=green`）：

1. `vbmeta_a`（板上与安装前回读**逐字节一致**，sha `8284418a…`）里对 **boot 用的是 Chain Partition
   descriptor**（rollback location 3，内嵌 pubkey sha1 `8fcb864f…`），不是 hash descriptor ——
   所以 boot 的校验材料在 boot 自己的 `AVBf` footer + vbmeta 块里。
2. boot 自带的 hash descriptor：`img_size=39,976,960`、`salt=c77d542d…`、`digest=8edebf60…`。
   * 安装前回读 `boot_a.bin`：`sha256(salt ‖ partition[0:39,976,960]) = 8edebf60…` —— **命中**，原厂自洽。
   * 板上正在跑的 `boot_a`（`88bb20d1…`）：同一算法得 `2e752b5b…` —— **不命中**。
     安装器把那 2,432 B 的 vbmeta 块整体搬到新位置（footer 的 `original_image_size` 与
     `vbmeta_offset` 都 = 17,293,312），**descriptor 内容一个字没改**，
     也就是说明知哈希对不上照样发布。
3. 更直接的旁证：`init_boot_a` 是 `vbmeta_a` 里**直接的 Hash descriptor**（2,904,064 B / digest `73f051e7…`）。
   安装后板上那份在哈希覆盖区内确实被改过：`sha256(salt ‖ online[:2904064]) = e1d01c0d…` ≠ `73f051e7…`
   （按 1 MiB 分块比对，第 0/1/2 块都变了；回读那份能命中 `73f051e7…`，所以不是我校验方法错）。
   机器照样 `locked + green` 正常启动。
4. 安装器**没有**动启动链本身：`abl_a` `xbl_a` `xbl_config_a` `vbmeta_a` `vendor_boot_a` `dtbo_a`
   与安装前 EDL 回读逐字节一致（sha 见轮次页台账）。

⇒ **换 `boot_a` 里那 4 MiB 不会触发 AVB 变红/拒绝启动。** 这不是推测，而是"已经有人改了这两个
   分区的受保护字节、设备照样 green"的观测事实。
   尽管如此，替换工具仍然**原样保留 vbmeta 块**、只在载荷变长时才移动 footer 字段，
   不去把宽松性当依赖 —— 万一某次固件更新收紧了校验，我们的产物结构上仍是合规的。

### 两份 boot_a 哈希的差异已解释（不是有人写了分区）

| 来源 | `boot_a` | `boot_b` | 状态 |
|---|---|---|---|
| EDL 回读（12-09 13:05） | `5173be64…`：`ANDROID!`，`0x1000` 处是 `MZ` EFI 内核，**无 kshim 串** | `425382d5…`：**整片全零** | 安装前原厂（只占 A 槽） |
| 在线 dd（12-09 18:18） | `88bb20d1…`（gzip：MBKP 容器 = 原厂 Android base + 4 MiB shim + 两个 boot-disk 选择器 + KPMF manifest） | 同为 `88bb20d1…` | 安装后（安装器写两槽） |

两条好处：① 打包缺的"本机原厂 Android boot"签名源就在回读里
（`comfyui:/srv/y700/g5/edl-backup/images/lun4/boot_a.bin`，已复制成 `/srv/y700/g5/r07a/inputs/stock-boot.bin`）；
② 退回纯 Android 有非-9008 的路：把回读的 `boot_a.bin` 写回 A 槽、`boot_b` 归零即可还原原厂状态。
9008 仍是最后保险（回读含 139 个分区、26 GiB、含全部 sha256 与 rawprogram/read XML，
devprg 在 `/srv/y700/g5/devprg/devprg_legion-y700-5-2.0.11.043/`，进 9008 用 `adb reboot edl`）。

### 实测：设备上的 boot_a 是 **4 条目 manifest**，不是 `build_offline_boot.py` 的 8/9 条目布局

把在线 `boot_a`（`88bb20d1…`）`0x1000` 起的 gzip 段解开得 44,892,636 B 的 MBKP patched Image，
按 vendored packer 的 `inc/manifest.h` 结构解析（现在的权威解析在
`devices/lenovo-tb323fu/boot/boot-shim-swap.py`），结果：

```
KPMF @ 0x2ad0080（共 348 B）  v0.1  count=4  default=1  timeout=8000
baseImage: instructions=0x147dfc19fa405a4d  imageSize=40,697,856
           manifestOffset=0  manifestSize=0  shimOffset=0
[0] off=0x00000000 size=39,954,944 type=1 LINUX              flags=0x5(BASE|EXEC) align=21  "原厂 Android"
[1] off=0x02ad0000 size=64         type=7 BOOT_DISK_SELECTOR flags=0x4(EXEC)      align=3   "机身 Linux"
[2] off=0x02ad0040 size=64         type=7 BOOT_DISK_SELECTOR flags=0x4(EXEC)      align=3   "Linux 诊断模式"
[3] off=0x026d0000 size=4,194,304  type=3 SHIM               flags=0x4(EXEC)      align=2   "Attached Shim"
容器结束 0x2ad01dc == 解压总长 44,892,636 B（manifest 尾与容器尾对齐）
```

含义与影响（都是硬事实）：

1. **base 条目就是原厂 Android 内核**：`39,954,944` 字节，与从 EDL 回读 `boot_a.bin` 切出的
   `stock_boot[0x1000:0x1000+kernel_size]` 完全同尺寸 —— 签名源与 base 都对得上。
2. **kShimC runtime 在 `0x26d0000`，4 MiB，条目名 `Attached Shim`**，与 sha `086fba1d…` 一致。
3. **两个 Linux 菜单条目只有 64 字节的 type=7 选择器存根**（`机身 Linux`、`Linux 诊断模式`），
   Linux 内核/initramfs/dtb **不在这个容器里**，而是启动器去 `ARMADA_BOOT`(ext4) 读
   （`boot_disk_load.c` / `boot_disk_manifest.c`，磁盘侧记录魔数 `ARMBTV1`）——
   这解释了为什么 44.9 MB 的容器里只有 40 MB 的 Android base。
4. `build_offline_boot.py` 产出的是 **8 条目 / 9 条目**（内嵌 DTB 与 External Initramfs），
   与本机的 4 条目布局不同；**所以不能用它来重打本机这块 boot_a**，否则会换掉整套引导布局。
5. `UnpackTool` 拒绝这个镜像的真因已定位：**`type=7` 不在 vendored packer 的枚举里**
   （`manifest.h` 只到 `MF_ENTRY_TYPE_MANIFEST = 6`）。所以板上这块 boot_a 是用比仓库 vendored
   版更新的 packer 打的，`packages/kshim-tools/vendor/packer` 那份既不能解也不能重打。
6. `baseImage.imageSize = 40,697,856` 恰好等于 shim 槽起点 `0x26d0000` —— 补丁器把 shim 直接
   接在 base image 声明的末尾（base 条目实际 39,954,944 B，中间 742,912 B 是对齐填充）。

因此 R0.7 改成**外科式替换**，判据（2026-12-10 修正版）：

- 只换 `[3] Attached Shim` 的 4 MiB 载荷，其余一切不动（见上文的不变量）。
- 外层 gzip **不要求**字节级复现：原厂 member 头是 `CM=8 FLG=0x00 MTIME=0 XFL=0 OS=10`，
  遍历 zlib level 1-9 × memLevel 8/9 × strategy 0-3（mtime=0）无一命中，最接近的
  `level=3 memLevel=8 strategy=0` 得 17,339,061 B（差 53,192 B）。`OS=10` 说明写它的不是
  GNU gzip/zlib，压缩器身份未知且不可得 —— 所以判据改为**解压后结构等价**，
  并明确"差异只允许出现在压缩层"。
- 闸门轮先换成**同一份** runtime；过了才换 R1a 的 runtime。

### R0.7a 空操作重打包闸门（先证明打包链可复现，再换 runtime）

排除过程（保留作为教训）：`kshim-build-boot.py` 是**四代专用**
（`REQUIRED_COMPATIBLE = lenovo,elden / qcom,sm8750`，明确禁止 `lenovo,baldur`、`qcom,kaanapali`）；
`devices/lenovo-tb323fu/boot/star-chart-build/build_offline_boot.py` 虽然面向五代，
但它产出 **8/9 条目**布局（内嵌 DTB 与 External Initramfs），与本机这块 4 条目 boot_a 不是一回事，
**用它重打等于换掉整套引导布局** —— 两条都不能用，所以下面改成外科式替换。

打包器已在构建机用仓库内 vendored 源码本机编译成功：`packages/kshim-tools/vendor/packer`
`cmake -DBUILD_SHIMS=OFF` → `/srv/y700/g5/packer-host/{MultiBootKernelPatcher,UnpackTool}`（x86-64 静态）。
坑：`UnpackTool` 只接受 **MBKP 打过补丁的 arm64 Linux Image**，直接喂 boot_a 会报
`Input is not an ARM64 Linux Image`；要先从 `0x1000` 取 `kernel_size` 那段 gzip、解开（本机得 44,892,636 字节）再解包。

**闸门判据（已修正并执行）**：不再要求逐字节复现外层 gzip（理由见上一节），
改为解压后结构等价。工具已落到 git：`devices/lenovo-tb323fu/boot/boot-shim-swap.py`
（只用 stdlib，三个子命令 `inspect` / `swap` / `verify`）。它按 `manifest.h` 的结构解析 KPMF，
只替换 SHIM 槽，闸门 I1–I5：容器长度不变 / 槽外字节不变 / manifest 字节不变 /
vbmeta 字节不变 / 新 runtime 是合法 ARM64 Image 且装得下。

**R0.7a 闸门：PASS（2026-12-10，未写设备）**

```
输入  boot_a 分区 88bb20d1…  容器 f87ac29c…  shim 槽 086fba1d…
换入  同一份 runtime TB323FU.bin 086fba1d…
输出  分区 ab258f99…          容器 f87ac29c…（与输入逐字节一致）
外层  gzip member 17,285,869 → 16,624,284（level 6，小 661,585 B），kernel_size 字段同步更新
      vbmeta_offset 仍在 0x107e000，footer 字段未动；footer 前余量 83,367,488 B
闸门  I1 I2 I3 I4 I5 全 true；identity_swap=true；outer_gzip_bytes_identical=false（仅压缩层）
```

### 观测通道（实机查清，直接决定 R1a 上机有没有意义）

启动器的 `printf` 走 PL011 UART，板子上没有可用串口；所以"刷进去能不能看到东西"必须另找路。实机结果：

| 通道 | 实测 | 可用性 |
|---|---|---|
| `/sys/fs/pstore/` | **空** | ✗ —— 活设备树里**根本没有 ramoops 节点**（`find /proc/device-tree -iname "\*ramoops\*"` 无结果），所以载荷内核没挂 ramoops；shim 的 `tb323fu_ramoops_capture/bind` 这条链在当前出厂 runtime 下没有生效 |
| `/dev/mem` 读 22 个 `kshim-firmware@…` 保留区 | `dd: Bad address` | ✗ —— 这些区全是 `no-map=yes`，且内核 `CONFIG_STRICT_DEVMEM=y` |
| **`/proc/device-tree/chosen/` 里的 `kshim,*` 属性** | 现成可读，出厂 runtime 已经在用（`kshim,boot-timing-ms`、`kshim,mmu-early`、`kshim,settings-build`、`kshim,last-boot-v1`、`kshim,next-action`、`kshim,edl-request-*`、`kshim,launcher-settings-version` …） | ✓ **唯一已验证的通道** |

**已按这条实现 R1a-obs**（`8740b61d`，修正 `bfc1aef1`）：`src/dt/touch_nvt.c` 的
`kshim_nvt_export()` 把探针事实写进载荷 Linux 的 `/chosen`，与解码器
`devices/lenovo-tb323fu/diagnostics/read_nvt_probe.py` 一一对应：

| 属性 | 内容 |
|---|---|
| `kshim,nvt-dt-v2` | 40 个大端 u32 cell = v1 的 29 格**顺序不动** + R1a-fix 追加 11 格：INT/reset 的 specifier flags、`hz_bus`/`hz_child`（速度到底声明在 SE 还是面板）、TLMM 基址(64 位)+脚数、`IC_X_CFG_SIZE`/`IC_Y_CFG_SIZE`/`X_Channel`/`Y_Channel`。64 位一律 HI 格在前、LO 格在后 |
| `kshim,nvt-dt-bus` | 总线节点第一个 compatible（本板固件是 `qcom,spi-geni`） |
| `kshim,nvt-dt-clock-<i>` | `id:name`（本板实测 `128:se-clk`）—— 补 SM8850P GCC 表只靠这些就够 |

版本号写在 `KSHIM_NVT_DT_EXPORT_VERSION`，属性名由它拼出来；解码器先试 v2 再退 v1，
所以旧 runtime + 新解码器、新 runtime + 旧解码器都不会把缺字段当成 0。

`status` 用 `-ENODATA` 表示"这份 runtime 没跑探针"，与 `-ENODEV`（设备树里没有
`novatek,NVT-ts-spi` 节点）分开，OS 侧不用猜。发布点在 `main.c` 里
`kshim_boot_metrics_export()` 之后、`fdt_pack()` 之前；装不下只算诊断，绝不挡 handoff。
仍不写任何 MMIO，GCC 只记录不解析。

**寄存器级的记录（R1c / 层6a / 层6b 追加，同一条通道）**

| 属性 | 内容 | 谁发布 |
|---|---|---|
| `kshim,nvt-mmio-v1` | 41 格 = **只读快照**：六个槽（rst/int/miso/mosi/clk/cs）各（CTL 地址 64 位 = HI/LO、pin、CTL、IO），再 GCC vote / branch halt / rcg 各（地址 + 值） | R1c（只 load，不 store） |
| `kshim,nvt-mux-v1` | 28 格 = refused / mismatches / unrestored 三个位图 + 每道（CTL 地址、pin、**asked / read-back / restored**） | 层6a（第一次写 TLMM） |
| `kshim,se-clk-v1` | 16 格 = version / flags（already_on·enabled_ack·ack_cleared·restored_ok·vote_mismatch·bad_addr）/ bit / polls + vote 地址与 before·asked·read-back + halt 地址与 at-enable·**seen（所有读到的或值）**·after-restore + rcg before·after | 层6b（第一次写 GCC） |
| `kshim,nvt-mmio-post-v1` | 41 格，与 `nvt-mmio-v1` **同一布局**：写轮全部跑完之后，用同一个 reader 把每一格**再读一遍** | 层6b |

最后那条是为"改完什么都没留下"这种承诺存在的：它由**两次独立测量**对出来，而不是让写
探针给自己的行为打分；解码器直接 diff 两份，并把仍然不同的格子点名列出。每个属性都带
自己的版本号，**属性不存在 = 那份 runtime 没有这一轮**（不是 0），所以旧 runtime + 新
解码器也不会误判。

另外记一条：bootargs 里现在是 `quiet loglevel=3`，而 `edl-devices.json` 的
`diagnosticMode=verbose` 对应**菜单里的 `Linux 诊断模式` 条目**（会补
`loglevel=8 ignore_loglevel printk.time=1 initcall_debug rd.debug`）。
诊断载荷内核侧的日志走这一条，但它看不到启动器自己的输出。

### R0.7b 的分层（写设备前要先定：写哪一层）

写 `boot_a` 是不可回避的（设备上唯一的启动器位置就是它），风险按"信息量/代价"分三层，
每层只动一个变量：

| 层 | 换进去的 runtime | 证明什么 | 风险 |
|---|---|---|---|
| 1 | **同一份**出厂 runtime（闸门产物 `ab258f99…`） | 我们的重打包链在真机能启动：gzip 重压 + `kernel_size` 改 + vbmeta/footer 摆放都对 | 最低 —— 解压后容器与板上正在跑的**逐字节相同**，唯一变量是外层框架 |
| 2 | R0 基线 `68da8b53…`（无触摸，我们的工具链产出） | 自研 runtime 是出厂 runtime 的**即插即用替身**（引导链、存储设置、触摸 4.8 MHz quirk 都没退化） | 中 —— 换了代码，可能引导异常 |
| 3 | R1a(+obs) `77b4f1db…` | 拿到 SM8850P 的 SE/clock/pin 事实，解锁 R1b | 同上 |

未验证的退路必须说清楚：`boot_b` 现在与 `boot_a` 同内容（安装器写了两槽），但
**XBL 在 A 槽失败时是否自动回退到 B 槽未实测**；9008 我们只做过**读**，
locked 机器上 firehose 是否允许 **写** 未验证。所以第一次写设备选哪一层，
是把"最坏情况要进 9008 且可能写不进去"这个风险摊开之后由用户拍板的决定。

### R0.7b 执行序（拿到写入许可后照这个跑，一次只动一个槽）

```sh
# 0) 设备在 ArmadaOS 侧，ssh 通，内存够（/tmp 是 tmpfs，只放要写的那一份）
ssh y700 'free -m; df -h /tmp'

# 1) 写前核对：板上 boot_a 仍是我们备份的那份，没有漂移
ssh y700 'echo armada | sudo -S -p "" dd if=/dev/disk/by-partlabel/boot_a bs=1M count=96 status=none | sha256sum'
#    期望 88bb20d165ddeac98511d2783af8df7c731f5f4e20015d96d8ef12e2fa3550a7

# 2) 送候选镜像进 /tmp 并在那里比 sha（传输与写入分离，比完再写）
scp /srv/y700/g5/artifacts/boot_a-identity.img y700:/tmp/
ssh y700 'sha256sum /tmp/boot_a-identity.img'      # 期望 ab258f99…

# 3) 写（只写 boot_a；boot_b 保持不动当活副本）
ssh y700 'echo armada | sudo -S -p "" sh -c \
  "dd if=/tmp/boot_a-identity.img of=/dev/disk/by-partlabel/boot_a bs=4M conv=fsync status=none; sync"'

# 4) 整分区读回比 sha（必须等于候选镜像的 sha，不是等于旧值）
ssh y700 'echo armada | sudo -S -p "" dd if=/dev/disk/by-partlabel/boot_a bs=1M count=96 status=none | sha256sum'

# 5) 重启，人要在机器旁边看三件事：
#    a. 启动器菜单还在不在（默认 8 秒后走 机身 Linux）
#    b. ArmadaOS 能不能进（进得来就再读一次 chosen 属性）
#    c. 回 Android 能不能进（菜单里选 原厂 Android）
ssh y700 'ls /proc/device-tree/chosen/ | grep -i nvt; python3 /tmp/read_nvt_probe.py'

# 退回已知良好（任一层失败）
ssh y700 'echo armada | sudo -S -p "" sh -c \
  "dd if=/tmp/boot_a-stock.img of=/dev/disk/by-partlabel/boot_a bs=4M conv=fsync status=none; sync"'
#    /tmp/boot_a-stock.img = 88bb20d1…（安装后那份），已预置在平板上
```

注意 `/dev/disk/by-partlabel/boot_a` 才是稳定名字，`sdXn` 会漂；写完必须 `conv=fsync` + `sync`
再读回；读回 sha 不等于候选 sha 就当场重写，不要先重启。

## 尚未确定的事实（需要实机或固件才能定）

1. 五代 NT36536 命中哪张 memory map（由 chip ver / trim 决定）→ 需要 R1 的 trim 读数。
2. 该控制器的超采样系数与 x_max/y_max（R2 读 FWINFO）。
3. SM8850P 上 GENI SE 的 DMA 路径是否可用。SM8475 上必须强制 PIO（单次写 63 KB > SE FIFO，
   `GENI_SE_DMA` 一启动就把 SoC 复位）；SM8850P **未验证**，所以驱动里要留 PIO/DMA 的构建开关，
   R3 先按 PIO 跑。
4. 轴向（R5）。
5. 4 MiB 槽位塞进 248 KB 固件后的余量。

## 轮次记录

见 [touch-menu-port-rounds.md](touch-menu-port-rounds.md)。每一轮一行：改了什么、刷的是哪个槽、
证据日志摘录、判定结果。**没有证据的行不算完成。**
