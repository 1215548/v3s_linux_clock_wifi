/*
 * v3s_chat LVGL 对话屏（ui_chat.h / ui_chat.c），800x480，LVGL 8.3。
 *
 * v2.7: 接进时钟主程序（见 ui_chat.c 头注）。屏在 main() 里预建
 * （ui_chat_build），toast_init 给它挂手势；菜单里是第 8 项“AI 对话”。
 *
 * 关键写法（按本项目已验证的坑）：
 *  - 事件回调里用 lv_event_get_current_target() 取对象，不用
 *    lv_event_get_target()（子控件冒泡上来会拿到 btnmatrix 之类，
 *    曾因此闪退，见 2026-12-01 记录）。
 *  - 网络请求绝不在 LVGL 线程里做：发在 worker pthread 里，拿到
 *    结果后用 lv_async_call() 回 LVGL 线程更新界面。
 *  - 键盘沿用 ui_net.c 的模式：lv_keyboard + lv_keyboard_set_textarea，
 *    发送后隐藏键盘；输入框是 lv_textarea。
 *  - 历史文本上限 8KB，超了丢最旧的一轮；回复默认 max_tokens 512。
 *
 * 本文件只做 LVGL 语法核对（宿主机 gcc -fsyntax-only），未在板上跑：
 * 板上实测是下一道关，先跑通本包的命令行版再接屏。
 */
#ifndef V3S_UI_CHAT_H
#define V3S_UI_CHAT_H

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 预建对话屏（只建一次，main() 里随其它屏一起调；toast_init 之前）。 */
void ui_chat_build(void);

/* 创建对话屏并切过去（内部建屏，只建一次，重复调用只切屏）。 */
void ui_chat_show(void);

/* 对话屏是否正在显示。 */
bool ui_chat_is_shown(void);

#ifdef __cplusplus
}
#endif
#endif /* V3S_UI_CHAT_H */
