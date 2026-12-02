/* screenshot.h -- v3s_clock_ui v1.3: 截图功能（用户 2026-11-30 02:08 要求）。
 * v1.9: 下滑手势已停用（误触发太多）。改为各界面右上角一个“截图”
 * 按钮，点一下直接保存当前屏幕到 /data/screenshots/。
 * v1.5: 主文件是 24-bit BMP（Windows 自带照片查看器直接能打开）；
 * PPM 也存一份（旧格式保留）。PPM 是帧缓冲原始格式、无压缩，Windows
 * 照片查看器不支持，才有 2026-11-30 "本地电脑打不开" 的问题。
 * NES 游戏进行中不经过这里（游戏里顶部下滑 = 退出游戏，由 nes.c 处理）。 */
#ifndef SCREENSHOT_H
#define SCREENSHOT_H
#include "common.h"

#define SCREENSHOT_DIR "/data/screenshots"
/* v2.0.3: screenshot cap -- board 2026-12-01 00:24: deleting all saved
 * screenshots made the UI "somewhat better", and the dir grew without
 * bound (BMP 1,152,054 B + PPM 1,152,015 B per tap, ~2.3 MB each).
 * Keep only the newest SCREENSHOT_KEEP pairs; older ones are deleted
 * at the start of each save. No app code ever scans this dir per tick
 * (only the save path touches it), so the cap is a storage guard, not
 * a repaint fix -- see README v2.0.3. */
#define SCREENSHOT_KEEP 20

/* 把当前 /dev/fb0 存成 P6 PPM；成功返回 1 且 out_path 为完整路径，失败返回 0。 */
int save_screenshot_ppm(char *out_path, size_t n);
/* v1.5: 把当前 /dev/fb0 存成 24-bit BMP（Windows 直接打开）；同上。 */
int save_screenshot_bmp(char *out_path, size_t n);
/* v2.3: filename for a screenshot taken at ts in the given
 * orientation (screenshot_<ts>_h.bmp / _v.bmp). Pure formatting, so
 * host tests can check the letter without touching fb0. */
void screenshot_name_for(const char *ts, int portrait, const char *ext, char *out, size_t n);
/* 失败原因（save_screenshot_ppm 返回 0 时可读）。 */
const char *screenshot_last_error(void);
/* v1.9: 右上角“截图”按钮回调：直接保存 BMP+PPM，并在当前屏上
 * 显示一条 2.5 秒的提示后自动消失。挂在按钮上即可。 */
void screenshot_btn_cb(lv_event_t *e);
/* v2.0.3: delete screenshot pairs older than the newest SCREENSHOT_KEEP
 * (best effort, never fails a save). Runs at the start of each save. */
void screenshot_prune_old(void);
/* v2.0.3: log the screenshot dir file count + /data free space once at
 * startup, so the board log shows whether screenshots are piling up. */
void screenshot_startup_log(void);

#endif /* SCREENSHOT_H */
