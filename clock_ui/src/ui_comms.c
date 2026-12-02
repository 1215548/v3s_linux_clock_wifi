/* ui_comms.c -- v2.1: 系统说明 (renamed from 通讯调试, user 2026-12-01).
* A scrollable manual: one concise paragraph per function. NO reboot
* button in this build -- the reboot button + autostart are deferred
* by the user to a later version. */
#include "common.h"

static const char *manual_text =
"\n"
"开机自动连接已保存的 WiFi；成功直接进首页，失败 2 秒后也进首页，之后在“网络设置”里重连。\n"
"\n"
"显示时间与日期；从屏幕右边缘向左滑动进入菜单；点屏幕显示提示 3 秒（时间设为“不显示”时，点屏幕会临时显示时间）。\n"
"\n"
"从屏幕顶部向下滑动打开：截图、首页时间位置（不显示 / 居中 / 左下 / 右下 / 顶部）、网络状态、日期时间；上滑或点空白处收起。\n"
"\n"
"拖动圆环旋转，松手自动对齐到顶部；点卡片或中间圆盘进入对应功能。\n"
"\n"
"点“扫描热点”列出附近 WiFi，点一个输入密码连接；连不上时点“重启网络模块”；“网页上传”开热点，手机连 V3s-AP 后打开 http://192.168.10.1:8080 上传壁纸。\n"
"\n"
"来源选本地或网络；本地列表点一张预览，点“设为壁纸”应用；网络来源按间隔自动换壁纸；截图（BMP）也在列表里，可预览、可设为壁纸。\n"
"\n"
"点日历选日期，滚轮选小时/分钟，点“设置时间”应用（24 小时制）；本机无时钟芯片，断电后时间不保存；“强制 NTP 同步”联网对时。\n"
"\n"
"ROM 列表里选一个开始游戏；游戏进行中从顶部下滑退出。\n"
"\n"
"查看程序版本、进程与磁盘占用。\n"
"\n"
"快捷栏里的“截图”保存当前屏幕到 /data/screenshots（BMP 与 PPM 各一份，保留最新 20 张）。\n"
"\n"
"常见问题：\n"
"图片下载失败：先看有没有联网（热点本身要有外网）；cat /etc/resolv.conf 为空就是 DNS 没配；时间在 1970 年时 HTTPS 证书校验失败，连 WiFi 后会自动 NTP 对时（也可点时间设置里的“强制 NTP 同步”）；板上没有 /usr/bin/curl 也下不了。\n"
"\n"
"网页上传后屏幕不变：上传方向要和当前屏幕方向一致（横屏传了竖屏图会进竖屏那套）；板子时间在 1970 年时上传会被判过期，连 WiFi 自动 NTP 后重传；上传的必须是 800×480（横屏）或 480×800（竖屏）的成品图；wallpaper_server 没在跑也会没反应。\n"
"\n"
"串口日志关键词：curl failed（下载失败）、NTP 同步成功、web upload adopted（上传已采用）。\n";

void build_comms(void)
{
scr_comms = lv_obj_create(NULL);
lv_obj_set_style_bg_color(scr_comms, lv_color_hex(0x101418), 0);
mk_topbar(scr_comms, "系统说明");
/* scrollable text area under the topbar */
/* v2.4: height 412 -> 360 (ends y=420) -- the old bottom reached y=472
 * and covered the 返回菜单 button's new bottom-right spot (434..474);
 * the box is scrollable, so nothing is lost. */
lv_obj_t *box = lv_obj_create(scr_comms);
lv_obj_set_size(box, 760, 360);
lv_obj_align(box, LV_ALIGN_TOP_LEFT, 20, 60);
lv_obj_set_style_bg_color(box, lv_color_hex(0x101418), 0);
lv_obj_set_style_border_width(box, 0, 0);
lv_obj_set_style_radius(box, 0, 0);
lv_obj_set_style_pad_all(box, 0, 0);
/* v2.2: EVENT_BUBBLE -- the box top (y=60) is inside the range a
 * top-strip swipe crosses before dy >= 40, so without bubbling a
 * swipe that moves onto the manual stops reaching the screen's toast
 * handler (LVGL re-targets the press to the box, never back up).
 * Taps on the manual still scroll it; CLICKED is unaffected. */
lv_obj_add_flag(box, LV_OBJ_FLAG_EVENT_BUBBLE);
lv_obj_t *t = lv_label_create(box);
lv_label_set_text(t, manual_text);
lv_obj_set_style_text_font(t, FONT_CJK, 0);
lv_obj_set_style_text_color(t, lv_color_hex(0xdddddd), 0);
lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
lv_obj_set_width(t, 740);
lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
lv_obj_clear_flag(t, LV_OBJ_FLAG_CLICKABLE);   /* v2.2: display-only --
 * presses on the text fall through to the box (which bubbles them to
 * the screen), so tap-outside-hide works over the manual. */
}
