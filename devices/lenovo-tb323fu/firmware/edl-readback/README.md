# TB323FU（联想拯救者 Y700 五代）9008/EDL 全分区回读备份

- 时间：2026-12-09 12:54–13:07 UTC（读取耗时约 13 分钟）
- 设备：Lenovo Legion Y700 Gen5，型号 **TB323FU**，SoC **SM8850P**（qcom,kaanapali / lenovo,baldur）
- 序列号：HA2PT55G（UFS 序列 0x4d53554e）
- 固件：`TB323FU_CN_OPEN_USER_Q00020.0_A16_ZUXOS_2.0.12.088_ST_260610`（build 2026-06-10）
- 存储：三星 **KLUFG8RHKF-F0H1** UFS，6 个 LUN，逻辑扇区 **4096 B**
- 主机：comfyui（192.168.31.3 / 100.82.52.26），工具 bkerler `edl` V3.62 + 高通工具箱自带 devprg
- **全程只读**：没有任何 write / erase / patch 命令，设备内容未被改动

## 引导（device programmer）

`/srv/y700/g5/devprg/devprg_legion-y700-5-2.0.11.043/qsahara_device_programmer.xml`
（来自 Windows 版高通工具箱 `bin/tool/qctool/lenovo/…`，含 xbl_sc / multi_image(_qti) /
signed_firmware_soc_view / sequencer_ram / tme_config / xbl_config_devprg / prog_firehose_ddr）

进 9008 的方式：`adb reboot edl`（3 秒后出现 `05c6:9008`），edl 直接走 Sahara 上传上面这组镜像进 firehose。

## 目录结构

```
images/lun{0..5}/<分区名>.bin   每个分区的完整原始转储（按 GPT 大小，未压缩）
orig/rawprogram{0..5}.xml      设备原始 GPT 生成的分区表 XML（QFIL/fh_loader 格式）
xml/partition.xml              同上，改成 <physical_partition>/<partition> 形式（ptool/GPT 编辑器风格）
xml/read{0..5}.xml read_all.xml 全部 <read> 指令，可复现本次回读（fh_loader --convertprogram2read 同源）
xml/partition_manifest.{csv,json} 140 个分区：lun / label / start_sector / sectors / bytes
gpt/gpt_geometry.tsv           各 LUN 的 GPT 几何（备用，见下方“待补”）
sha256sums.txt                 151 个文件的 SHA-256（在 images/ 下生成）
```

## 各 LUN 容量与内容

| LUN | 容量 | 分区数 | 关键内容 |
|---|---|---|---|
| 0 | 472.5 GiB | 14 | super(20 GiB)、userdata(450.9 GiB，未备份)、persist、metadata、misc、keystore、frp、oemowninfo、rawdump、dataext_a/b |
| 1 | 20 MiB | 9 | xbl_a / xbl_config_a / tme_* / multiimg{qti,oem}_a / apdp |
| 2 | 20 MiB | 9 | xbl_b 及 A 槽对应的 B 槽 |
| 3 | 32 MiB | 3 | cdt、ddr、ALIGN_TO_128K_1 |
| 4 | 4 GiB | 99 | 全部固件与系统：uefi/tz/hyp/aop/modem/dsp/bluetooth/abl/boot/init_boot/vendor_boot/dtbo/vbmeta/recovery/xbl_ramdump/vm-bootsys/pdp/dcp/pvmfw/… 以及 logfs、logdump、uefivarstore、secdata、spunvm、tzsc、efisp、devinfo、qmcs、dpm |
| 5 | 32 MiB | 6 | **modemst1/modemst2**（基带 NV/校准）、fsg、fsc、fs_bkup |

合计：140 个分区，其中 139 个已转储，共 26 GiB。

## GPT 原始转储（已补齐并校验）

`gpt/gpt_main{0..5}.bin`、`gpt/gpt_backup{0..5}.bin`，按各 LUN 的真实 GPT 区域读取
（LUN0/1/2/3/5 = 32×128 条目 → 主表 3 扇区 / 备表 5 扇区；LUN4 = 128×128 → 主 6 / 备 5）。
备份表的条目在 last_usable 之后、表头在 LUN 最末扇区，中间 3 个保留扇区——所以窗口必须按
备份表头自己的 partition_entry_lba 算，不能按 altlba-entries 猜。
校验结果：12 个文件 header CRC32 + 条目数组 CRC32 **全部 PASS**，主表条目合计 140（与分区清单一致），
几何参数见 `gpt/gpt_geometry.tsv`。

## 未备份

**userdata（450.9 GiB）** —— 主机空间不足；而且它是 dm-default-key（FBE，`ro.crypto.type=file`，
f2fs `inlinecrypt`）加密卷，密钥由 keymaster/TEE 包裹（备份里的 `metadata.bin` 含
`keymaster_key_blob`/`encrypted_key`），脱离这块主板解不开，dump 出来只是密文。
救砖不需要它：还原后 erase userdata + metadata，系统会重新生成密钥和 f2fs，等价恢复出厂。

## 镜像内容抽检（确认读取真实有效）

- `lun0/super.bin`：LP geometry 在 4096 与 8192（主+备），12544 起有 system_a / vendor_a /
  product_a / odm_a / system_ext_a 名字，1 MiB 处是 `odm` 的 ext4 超级块 → super 是完整可用的
- `lun4/boot_a`=`ANDROID!`、`lun4/vbmeta_a`=`AVB0`、`lun4/dtbo_a`=DTB、`lun4/recovery_a`=`ANDROID!`
- `lun5/modemst1/2.bin` 有真实 NV 数据；`lun0/oemowninfo.bin` 开头就是序列号 `HA2PT55G`
- `lun0/keystore.bin`、`lun3/cdt.bin` 为全零（这台没用）；`lun2/*` 与 `lun4/*_b` 基本全零——
  **本机只跑 A 槽**，B 槽是空的
- 139 个镜像里有 72 个前 64 MiB 全零（空分区/未启用特性，如 vm-bootsys、logdump、rawdump、modem_b 等）

## 还原（真要救砖时）

先确认要刷哪些分区：**基带 NV（modemst1/2）、persist、keystore、frp、oemowninfo、devinfo、
secdata、spunvm 属于唯一性数据**，只有在确认设备这些区域已损坏或与备份不是同一块板时才回写。

Linux（edl，在 comfyui 上）：

```bash
V=/srv/y700/g5/edlvenv/bin/python; E=/srv/y700/g5/edltool/edl.py
L=/srv/y700/g5/devprg/devprg_legion-y700-5-2.0.11.043/qsahara_device_programmer.xml
cd /srv/y700/g5/edl-backup/images
# 例：只恢复 A 槽系统相关（先跑单个分区验证，再批量）
$V $E --loader=$L --memory=ufs w boot_a  lun4/boot_a.bin
$V $E --loader=$L --memory=ufs wl lun4 --lun=4      # 整个 LUN4 按 GPT 对齐回写
```

Windows（高通工具箱）：用 `read.bat qcedlxml` / `write.bat` 或直接 fh_loader：

```
fh_loader.exe --port=\\.\COMx --memoryname=ufs --sendxml=rawprogram4.xml --skip --showpercentagecomplete
```

注意：AB 槽设备刷回时建议保持原槽位状态；`userdata`/`metadata` 若不匹配当前 FBE key，
可能需要 erase 才能开机（参考二代 TB320FC 的经验）。

## 复现本次回读

```bash
bash /srv/y700/g5/edl_backup/run_backup.sh      # 分 LUN 断点续做，日志在 /srv/y700/g5/edl_backup/logs
```
