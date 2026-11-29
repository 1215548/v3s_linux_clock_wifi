#!/bin/bash
# v3s_enable_mmc1.sh — 在 Ubuntu 虚拟机上给 V3s 启动卡的设备树打补丁，开 MMC1
#
# 背景：Lichee Pi Zero 的 dtb 里 mmc@1c10000 是 disabled，TF-WiFi 8723BS
# 插在 Dock 的 MMC1 槽上永远认不到。Dock 版 dtb 和 Zero 版的区别只有三处：
#   1) mmc1: status="okay" + broken-cd + bus-width=<4> + vmmc-supply=<&reg_vcc3v3>
#   2) leds: status="disabled"（三颗灯占 PG0~2，和 MMC1 引脚冲突）
#   3) model 后面追加 " with Dock"（定制版原有的 800x480-lcd 字样保留）
# 本脚本不换整个 dtb（版本对不上内核有风险），而是在你现有 dtb 上原地改这三处，
# 其他内容（屏幕、触摸、串口）一个字不动。改之前先备份。
#
# 用法：
#   sudo ./v3s_enable_mmc1.sh /dev/sdX        # 整张 TF 卡，如 /dev/sdb
#   ./v3s_enable_mmc1.sh /path/to/card.img    # 或者一张卡的镜像文件（不用 sudo）
# 依赖：  sudo apt install device-tree-compiler mtools dosfstools
set -euo pipefail

DEV="${1:-}"
[ -n "$DEV" ] || { echo "用法: $0 /dev/sdX 或 /path/to/card.img"; exit 1; }
for t in dtc fdtput fdtget mdir mcopy; do command -v "$t" >/dev/null || { echo "缺工具 $t：sudo apt install device-tree-compiler mtools dosfstools"; exit 1; }; done

IMG=0
if [ -f "$DEV" ]; then
  IMG=1
  # 从 MBR 读分区 1 的起始 LBA，mtools 用 文件@@字节偏移 直接访问，不用挂载
  P1START="$(python3 -c "import struct,sys; d=open('$DEV','rb').read(512); print(struct.unpack_from('<I', d, 446+8)[0])")"
  P1="${DEV}@@$((P1START * 512))"
  echo "=== 镜像文件：$DEV（分区 1 起始扇区 $P1START）==="
elif [ -b "$DEV" ]; then
  case "$DEV" in /dev/sd[a-z]|/dev/mmcblk[0-9]|/dev/loop[0-9]*) ;; *) echo "错误：只接受整盘设备，如 /dev/sdb"; exit 1;; esac
  P1="${DEV}1"; [[ "$DEV" == /dev/mmcblk* || "$DEV" == /dev/loop* ]] && P1="${DEV}p1"
  [ -b "$P1" ] || { echo "错误：找不到 ${P1}，先确认分区表（sudo fdisk -l $DEV）"; exit 1; }
  echo "=== TF 卡 ==="; lsblk -f "$DEV"
else
  echo "错误：$DEV 既不是块设备也不是文件，先用 lsblk 确认 TF 卡盘符"; exit 1
fi
echo "确认：上面这块盘/镜像就是 V3s 的 TF 启动卡吗？数据会被改写，错盘会丢数据。"
read -r -p "输入 YES 继续，其他任意键退出： " yn; [ "$yn" = "YES" ] || { echo "已取消，未做任何改动。"; exit 0; }

WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"; [ "$IMG" = 0 ] && umount "$WORK/mnt" 2>/dev/null || true' EXIT
mkdir -p "$WORK/mnt"

# ---- 第 1 步：列出 p1（启动分区）里的文件，先回答“里面有什么” ----
echo; echo "=== p1 里的文件 ==="
if [ "$IMG" = 0 ] && mount -t vfat -o ro "$P1" "$WORK/mnt" 2>/dev/null; then
  ls -l "$WORK/mnt"; umount "$WORK/mnt"
else
  [ "$IMG" = 0 ] && echo "（mount 失败，改走 mtools 直接读分区，不用挂载）"
  mdir -i "$P1" ::
fi

# ---- 第 2 步：把 p1 里的 dtb 拷出来 ----
echo; echo "=== 找 dtb ==="
mapfile -t DTBS < <(mdir -b -i "$P1" :: 2>/dev/null | sed 's|^::/||' | grep -i '\.dtb$')
[ "${#DTBS[@]}" -gt 0 ] || { echo "错误：p1 里没有 .dtb 文件。"; echo "请先在编内核的目录里找："; echo "  find . -name '*.dtb'"; exit 1; }
if [ "${#DTBS[@]}" -eq 1 ]; then
  DTB_NAME="${DTBS[0]}"
else
  echo "p1 里有多个 dtb，选一个打补丁（U-Boot 加载的那个，一般是带 800x480-lcd 的定制版）："
  for i in "${!DTBS[@]}"; do echo "  $((i+1))) ${DTBS[$i]}"; done
  read -r -p "序号 [1]: " sel; sel="${sel:-1}"
  DTB_NAME="${DTBS[$((sel-1))]}"
fi
echo "选中：$DTB_NAME"
mcopy -o -i "$P1" "::${DTB_NAME}" "$WORK/orig.dtb"
mkdir -p backup; cp "$WORK/orig.dtb" "backup/${DTB_NAME}.bak.$(date +%Y%m%d-%H%M%S)"
echo "已备份到 backup/"

# ---- 第 3 步：检查这个 dtb，确认能打补丁 ----
echo; echo "=== 检查 dtb ==="
MODEL="$(fdtget -t s "$WORK/orig.dtb" / model 2>/dev/null || true)"
echo "model: $MODEL"
MMC_NODE=""
for cand in /soc/mmc@1c10000 /soc/mmc@01c10000; do
  if fdtget -t s "$WORK/orig.dtb" "$cand" status >/dev/null 2>&1; then MMC_NODE="$cand"; break; fi
done
[ -n "$MMC_NODE" ] || { echo "错误：这个 dtb 里没有 mmc@1c10000 节点，补丁不适用。"; echo "请改用你内核源码编出的 sun8i-v3s-licheepi-zero-dock.dtb 整体替换。"; exit 1; }
echo "mmc1 节点：$MMC_NODE，当前 status：$(fdtget -t s "$WORK/orig.dtb" "$MMC_NODE" status)"
PH="$(fdtget -t i "$WORK/orig.dtb" /vcc3v3 phandle 2>/dev/null || true)"
[ -n "$PH" ] || { echo "错误：这个 dtb 里没有 vcc3v3 调节器节点，无法给 mmc1 供 vmmc-supply。"; exit 1; }
echo "vcc3v3 phandle：$PH"
HAS_LEDS=0; fdtget -t s "$WORK/orig.dtb" /leds compatible >/dev/null 2>&1 && HAS_LEDS=1
echo "leds 节点：$([ "$HAS_LEDS" = 1 ] && echo 有 || echo 无)（有才需要禁掉）"

# ---- 第 4 步：原地打补丁（fdtput，不反编译重编） ----
echo; echo "=== 打补丁 ==="
cp "$WORK/orig.dtb" "$WORK/patched.dtb"
fdtput -t s "$WORK/patched.dtb" "$MMC_NODE" status okay
fdtput    "$WORK/patched.dtb" "$MMC_NODE" broken-cd
fdtput -t i "$WORK/patched.dtb" "$MMC_NODE" bus-width 4
fdtput -t i "$WORK/patched.dtb" "$MMC_NODE" vmmc-supply "$PH"
[ "$HAS_LEDS" = 1 ] && fdtput -t s "$WORK/patched.dtb" /leds status disabled
case "$MODEL" in *Dock*) ;; *Lichee*) fdtput -t s "$WORK/patched.dtb" / model "$MODEL with Dock";; esac

# ---- 第 5 步：核对 ----
echo; echo "=== 核对打完补丁的 dtb ==="
dtc -I dtb -O dts "$WORK/patched.dtb" 2>/dev/null | grep -A12 "mmc@1c10000\|mmc@01c10000"
echo "model: $(fdtget -t s "$WORK/patched.dtb" / model)"
[ "$HAS_LEDS" = 1 ] && echo "leds status: $(fdtget -t s "$WORK/patched.dtb" /leds status)"
[ "$(fdtget -t s "$WORK/patched.dtb" "$MMC_NODE" status)" = "okay" ] || { echo "核对失败：status 不是 okay，未写回。"; exit 1; }

# ---- 第 6 步：写回 p1 ----
echo; echo "=== 写回 p1 ==="
if [ "$IMG" = 0 ] && mount -t vfat "$P1" "$WORK/mnt" 2>/dev/null; then
  cp "$WORK/patched.dtb" "$WORK/mnt/$DTB_NAME"; sync; umount "$WORK/mnt"
else
  [ "$IMG" = 0 ] && echo "（mount 不可用，改走 mcopy 写回）"
  mcopy -o -i "$P1" "$WORK/patched.dtb" "::${DTB_NAME}"
fi
echo "写回完成。"

echo; echo "=== 做完了，下一步 ==="
echo "1) 安全弹出 TF 卡，插回 V3s，断电重启。"
echo "2) 板上跑：cat /proc/device-tree/model"
echo "   应该带上 with Dock（定制版原有的 800x480-lcd 字样会保留）。"
echo "3) 再跑：dmesg | grep -i mmc"
echo "   应该出现 sunxi-mmc 1c10000.mmc 和 mmc1: new high speed SDIO card。"
echo "4) 再跑：ls /sys/class/net/，应该出现 wlan0，再按 8723BS 的驱动/固件步骤连 WiFi。"
echo "如果 model 里没有 with Dock，说明 U-Boot 没用 p1 里这个 dtb，"
echo "请检查 boot.scr / extlinux.conf 里加载的 dtb 文件名。"
