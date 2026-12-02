# V3s 壁纸上传服务（wallpaper_server + www/index.html）

纯 C、只依赖 libc 的静态服务器，板上无 Python，用它替代旧的
`server/upload_server.py`。协议与 Python 版逐字节一致。

## 构建（v2.1，旧工具链——板上内核 5.2.0，老 glibc）

```sh
~/workspace/toolchains/gcc-arm-8.3-2019.03/bin/arm-linux-gnueabihf-gcc \
  -O2 -static -o wallpaper_server wallpaper_server.c
~/workspace/toolchains/gcc-arm-8.3-2019.03/bin/arm-linux-gnueabihf-strip wallpaper_server
```

静态链接、无运行时 glibc 依赖；gcc 8.3 / glibc 2.28，不含 `clone3`
符号（`nm` / `strings` 验过为 0）。不要用新工具链编——新 glibc 的
`clone3` 调用在老内核上会 SIGSEGV。

x86 测试编法（只用于本机端点测试，不上板）：

```sh
gcc -O2 -o wallpaper_server_x86 wallpaper_server.c
```

## 运行

```sh
wallpaper_server [--port 8080] [--root ./www] [--data /data]
# 也接受裸端口号作第一个参数：wallpaper_server 8080
```

## 端点

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/`、`/index.html` | 上传页面 |
| GET | `/status` | `{"has_wallpaper":bool,"size":int,"mtime":int,"orient":"h"\|"v","has_h":bool,"has_v":bool}`（v2.3） |
| GET | `/wallpaper.png`、`/preview` | 当前壁纸预览 PNG（无壁纸时 404）；`?orient=v` 取竖屏预览 |
| POST | `/upload` | 见下（v2.3：`?orient=v` 上传竖屏） |
| POST | `/orient` | v2.3：body `orient=h` 或 `orient=v`，改板上方向（写 ui.conf） |
| GET | `/screenshots` | 截图列表（见下） |
| GET | `/screenshot?name=<name>` | 取一张截图 BMP |
| DELETE | `/screenshot?name=<name>` | 删一张截图（连同 .ppm） |

### POST /upload

multipart/form-data，字段：

- `wallpaper`：**必须恰好 1,536,000 字节**，800×480（横屏）或 480×800
  （竖屏）TRUE_COLOR 32bpp，每像素 B,G,R,A（A=0xFF）。大小不对返回 400。
- `preview`：可选 PNG（须以 PNG magic 开头，< 5 MB），存为预览图。

成功后原子写入 `<data>/wallpaper.truecolor`（横屏）或
`<data>/wallpaper_v.truecolor`（`?orient=v` 时，竖屏），先写 `.tmp`
再 rename，LVGL 程序每 2 秒看 mtime 自动重载；返回
`{"ok":true,"size":1536000,"orient":"h"|"v"}`。

### POST /orient（v2.3）

body `orient=h` 或 `orient=v`（表单或 JSON 都行），原子改写
`<data>/wallpaper/ui.conf` 里的 `orient=` 行（time_pos / shot_hide
原样保留）。板上程序每 200ms 看 ui.conf 的 mtime，方向变了就立即
旋转首页。成功返回 `{"ok":true,"orient":"h"|"v"}`，值非法返回 400。

### 截图端点

截图是板上程序写在 `<data>/screenshots/` 里的文件，
命名 `screenshot_YYYYMMDD_HHMMSS_h.bmp`（横屏）或 `_v.bmp`（竖屏，
v2.3：字母表示截图时屏幕的方向），24-bit BMP，约 1.15 MB，
旁边常有同名 `.ppm` 文件。**.ppm 从不列出、从不提供下载。**

- `GET /screenshots` → JSON 数组 `[{"name","size_bytes","mtime"}]`，
  仅 `.bmp` 文件，按 mtime 从新到旧排序；目录不存在时返回 `[]`。
- `GET /screenshot?name=<name>` → 该 BMP，`Content-Type: image/bmp`。
- `DELETE /screenshot?name=<name>` → 删 BMP，**同名 `.ppm` 有的话一起删**，
  成功返回 `{"ok":true}`。

名字校验（GET/DELETE 通用）：只允许 `[A-Za-z0-9._-]`，必须以 `.bmp`
结尾、不得含 `..`；`name` 缺失或非法 → 400，不存在 → 404。
该校验下名字只能是截图目录下的普通文件名，不存在路径穿越
（`../`、`/etc/passwd`、绝对路径一律 400）。

## 页面流程（www/index.html，全部在浏览器里算，板上不解码）

1. **选图**：`选择图片` → 加载后按旋转后的外接矩形 cover 铺满画布
   （横屏 800×480，竖屏 480×800）。
2. **方向**（v2.3）：页面顶部的 `横屏 / 竖屏` 按钮，与板上 toast 里
   的方向选择同步——这边改了就 POST `/orient` 写 ui.conf，板上
   200ms 内旋转；板上改了，页面每 ~3 秒轮询 `/status` 跟过去。
   切换方向保留图片/缩放/旋转角度，裁剪框重置为新方向的满幅，
   裁剪比跟着变（横屏 5:3，竖屏 3:5）。
3. **旋转**：`⟲ 90°` / `90° ⟳` 步进按钮，或 0–359° 任意角度滑块；
   两者同步，旋转后仍按外接矩形 cover，黑边可用缩放补。
4. **缩放 / 平移**：缩放滑块（100–300%，以画面中心为锚点）；
   在裁剪框外拖动平移图片（鼠标和触摸都支持，指针事件）。
5. **裁剪**：绿框是取景区，宽高比固定（横屏 5:3，竖屏 3:5）；框内拖动
   移动，拖左上 / 右下角手柄缩放（最小宽 80 画布像素），`满幅` 恢复
   全幅，`居中` 把图片移回中心。
6. **确认并上传**：`确认裁剪并上传` 把绿框区域缩放到当前方向的尺寸
   （800×480 或 480×800），打包成 1,536,000 字节 BGRA + PNG 预览
   POST 到 `/upload?orient=<h|v>`。
   **POST 格式与旧版完全一致**（字段名、字节数都不变，只多了方向
   查询串）。

页面其余行为不变：上传状态提示、`/status` 轮询当前壁纸、
`wallpaper.png` 预览（按方向取 `?orient=`）。

## 截图区（页面下方）

- 列表来自 `GET /screenshots`，按新到旧排列，`loading="lazy"` 懒加载。
- 缩略图就是原图 BMP 本身（`GET /screenshot?name=...`），
  **服务器不做缩小**：每张约 1.15 MB，列表长时流量较大，
  但省了板上实时转码的 CPU 和内存。
- 点缩略图在新标签页看全图；每条有 `删除` 按钮，
  先 `confirm()` 确认，再调 `DELETE /screenshot`，删完刷新列表。

## 已知限制

- 服务器一次只处理一个连接（手机上传、页面轮询交替进行，够用）。
- 截图缩略图无服务端下采样（见上），手机流量下打开长列表会慢。
- 任意角度旋转后，裁剪框仍在画布坐标系里选“眼睛看到的画面”，
  旋转角度本身不进裁剪框——所见即所得。
