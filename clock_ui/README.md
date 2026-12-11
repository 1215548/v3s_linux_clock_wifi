# V3s 时钟主程序 v2.21（老工具链版）

v2.20 的全部内容 + **本版新增（见“v2.21 新增”一节）**：修 MP3 列表进入慢（时长改文件头快速探测，不再全文件扫描）+ 修进游戏不停手动播放（游戏时音频设「游戏声音」时音乐还盖着游戏声）；`APP_VERSION` 改成 v2.21。其它文件不动，server/index/预置图与 v2.18 一字不差。

## v2.21 新增（MP3 列表提速 + 进游戏停手动播放，2026-12-11）

### 1. 背景

两个用户实测问题：(1) 点 MP3播放 进列表明显慢。查源码确认：列表算每个文件时长时逐帧扫完整文件（`audio_mp3_scan_file`），且扫描循环每帧在顶部 memmove 约 64KB 缓冲 + 小 fread，文件越大越慢；ADTS 时长同样逐帧 fseeko+fread 走完整文件。(2) 正在 MP3 屏听音乐时把「游戏时音频」设为「游戏声音」，进游戏后音乐还在放、游戏声出不来。根因：`launch_nes()` 从不停 MP3 屏手动播放子进程，它继续占着独占的 ALSA 声卡；设「音乐」时 shuffle 子进程还会叠上去成两个播放器。

### 2. 改动

- **MP3 时长快速探测**（`src/audio_mp3.c` 新增 `audio_mp3_probe_file`，列表显示与进度条总时长都用它）：只读文件头——ID3v2 标签 seek 跳过（封面图可达 MB 级，不再逐字节找同步），64KB 窗口内找首帧；首帧带 Xing/Info 头（VBR）或 VBRI 头时用总帧数算时长，精确；无头时用首帧码率 + 音频字节数（扣 ID3v2 头与 ID3v1 尾 128B）估算，CBR 精确、VBR 无 Xing 时有误差（只影响显示时长与进度条末端）。禁止全文件扫描进列表路径。
- **ADTS 时长估算**（`src/audio_m4a.c` `audio_adts_scan_duration` 改实现）：只走前 128 帧算平均字节/采样，再按文件大小缩放；CBR 与短文件精确。M4A 读 mdhd 本来就快，未动。
- **帧走查 refill 修复**：MP3 seek 跳帧、保留的精确全扫描（`audio_mp3_scan_file`，现仅供主机测试对照快速探测）、ADTS seek 走查，缓冲都改成只在接近末尾时 memmove+fread，不再每帧搬 64KB / 每帧 fseeko+fread(7)。seek 定位结果不变（测试逐帧偏移断言覆盖）。
- **进游戏停手动播放**（`src/ui_mp3.c/h` 新增 `mp3_stop_playback()`，`src/nes.c` `launch_nes()` 调用）：进游戏前无条件同步停掉 MP3 屏手动播放子进程（SIGTERM + 回收，声卡释放后再起 shuffle 子进程或 FCEUX，两者不重叠），不论 game_audio 是「游戏声音」还是「音乐」；设「音乐」时由 shuffle 子进程接管。出游戏不自动恢复手动播放，进度 UI 回到未播放状态。
- `APP_VERSION` 改 v2.21。`src/mode_sm.c`、`src/wifi.c` 未动。

### 3. 宿主机测试

`test/test_audio_rec_mp3.c` 新增：Xing 合成文件（10 帧在盘、头声明 1000 帧）时长精确 26s、ID3v2+Xing、Info 单声道（偏移 21）、MPEG-2 Xing（576 采样/帧）、VBRI、CBR 估算与全扫描对照（1000 帧：probe 26s/1149356 采样 vs 全扫描 26s/1152000，误差 0.2%）、ID3v1 尾扣除、垃圾/缺失文件 -1、约 14MB 合成文件新旧路径对比（probe 0.07ms vs 全扫描 3.08ms，主机实测；时长 886 vs 888s，误差内）、ADTS 1000 帧估算 23s 与深处 seek 帧偏移精确；14.mp3（AAC）时长仍约 800s（既有目录扫描断言）。`test/test_nes_launch.c` 新增：game_audio=游戏声音 时进游戏手动播放子进程被 SIGTERM 并回收、无 shuffle 启动、出游戏不恢复；game_audio=音乐 时手动播放先停、shuffle 后起（顺序标记断言，不重叠）、出游戏 shuffle 停、手动不恢复。

全套 `test/run_asan.sh`：**1816 PASS，0 FAIL**（v2.20 基线 1789 + 本版新增 27；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v221_asan_full.log`）。

### 4. 板上核对（只换 `v3s_clock_ui`，其余与 v2.18 相同）

1. **只换 `/usr/bin/v3s_clock_ui`**，重启应用。`wallpaper_server` / `index.html` / 预置图与 v2.18 一字不差，不用换。设备详情屏程序版本应显示 **v2.21**。
2. **进 MP3 列表速度**：music 里放大文件（十几 MB）多首，进 MP3播放屏应明显比 v2.20 快（接近秒开）；每首时长显示与 v2.20 对照应一致或差 1~2 秒内（VBR 无 Xing 的估算误差）。
3. **进游戏停手动播放**：MP3 屏播放中，把「游戏时音频」设「游戏声音」进游戏，应只有游戏声、音乐停；设「音乐」进游戏，应是随机音乐且不与手动播放重叠；出游戏后手动播放不自动恢复（MP3 屏显示未播放）。
4. **回归**：拖进度条 seek（MP3/AAC）、AAC 点播（14.mp3 约 13:20）、游戏随机播放、录音屏、音量/静音/DAC 照常。

## v2.20 新增（AAC/M4A 播放 + 进度条拖动 seek，2026-12-11）

### 1. 背景

用户的 `music/14.mp3` 实际是 M4A（AAC 编码改了 .mp3 后缀），板上播放器只解 MP3，点播没声音；用户问能不能在板上直接播这种 AAC，并要求 MP3 播放屏加可拖动的进度条。

### 2. 改动

- **AAC 解码**：开源 FAAD2 2.11.4 的 libfaad 核心 vendoring 到 `src/vendor/faad2/`（**GPL**，见该目录 `COPYING`；只编 libfaad，不带 frontend），与其它代码一起用 8.3 工具链静态链入（`Makefile` 加 `FAAD_SRCS` 与配置宏，替代上游 autotools 生成的 config.h）。
- **M4A 解复用**（`src/audio_m4a.c`，自写纯逻辑）：解析 MP4 box（ftyp/moov/trak/mdia/minf/stbl，含 64 位 box size 与 co64），选音频 track（hdlr `soun` + stsd `mp4a`），从 esds 取 AudioSpecificConfig 喂 `NeAACDecInit2`，stsz/stsc/stco/stts 建帧表（偏移/大小/起始时间）逐帧抽 AAC 裸帧解码。时长取 mdhd（只解析 box 不解码，列表保持快）。
- **格式按文件头嗅探，不看后缀**：偏移 4 处 `ftyp` → M4A/AAC 路径；ADTS 同步字 → 裸 AAC 流路径（.aac）；其它 → 原 MP3/minimp3 路径。改后缀的 M4A（如 14.mp3）直接能播。点播子进程 `--play-mp3` 与游戏随机播放 `--play-mp3-shuffle` 共用同一分发，两种格式都支持；SIGTERM 干净停、解不出跳过等行为与原 MP3 路径一致。
- **列表扫描**：`.mp3/.m4a/.aac` 后缀都列（大小写不敏感）；时长按嗅探结果算（MP3 帧头扫描 / M4A mdhd / ADTS 帧走查），改后缀的 AAC 显示正确时长。游戏时音乐的轻量计数同口径。
- **进度条 + 拖动 seek**（`src/ui_mp3.c`）：elapsed 标签下方加 lv_slider 进度条（0..总时长秒，旋钮加大触摸区，EVENT_BUBBLE），停止按钮移到其右侧，列表位置不变（内容仍止于 y=420）。250ms tick 在非拖动时更新滑杆与 elapsed（elapsed = seek 偏移 + 已播时长）；拖动中 elapsed 预览目标时间；松手触发 seek：杀播放子进程，以 `--play-mp3 <path> <start_sec>` 重启。子进程定位：MP3 按帧头扫描跳帧，M4A 按帧表，ADTS 按帧走查；seek 到结尾/超尾按播完处理（停子进程、进度归零），不崩。停止/播完滑杆回 0，与原有行为一致。shuffle 模式不加 seek。
- `APP_VERSION` 改 v2.20。`src/mode_sm.c`、`src/wifi.c` 未动。

### 3. 宿主机测试

`test/test_audio_rec_mp3.c` 新增：音乐后缀集与 seek clamp；MP3 seek 偏移（1000 帧构造文件，1s→帧 39、26s→帧 996、超尾→文件大小、垃圾文件→0）；M4A 解复用对真实素材 `~/workspace/user/files/14.mp3`（ftyp 嗅探、mdhd 时长约 800s、44100 立体声、帧表 17244 帧、ASC 提取、末帧恰止于 EOF、偏移/时间单调、按时间找帧）；FAAD2 解前 20 帧冒烟（Init2 成功、44100 立体声、采样数合理）；ADTS 头解析/时长/seek（构造帧）；目录扫描列 .aac/.m4a 且改后缀 AAC 显示约 800s。`test/run_asan.sh` 预编 FAAD2 对象并链入全部宿主机测试二进制。

全套 `test/run_asan.sh`：**1789 PASS，0 FAIL**（v2.19 基线 1750 + 本版新增 39；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v220_asan_full.log`）。

### 4. 板上核对（只换 `v3s_clock_ui`，其余与 v2.18 相同）

1. **只换 `/usr/bin/v3s_clock_ui`**，重启应用。`wallpaper_server` / `index.html` / 预置图与 v2.18 一字不差，不用换。设备详情屏程序版本应显示 **v2.20**。
2. **AAC 点播**：music 目录里放改后缀的 AAC（如原来的 14.mp3）和/或 .m4a、.aac 文件，进 MP3播放屏：都应列出且时长正确（14.mp3 约 13:20）；点播应有声，elapsed 正常走。
3. **拖进度条**：播放中拖动进度条到中间松手，应跳到该位置继续播，elapsed 与滑杆位置一致；拖到接近结尾松手，应很快播完并归零；拖到最末端松手应直接停止归零、不卡死。停止按钮照常。
4. **游戏随机播放含 AAC**：音频设置「游戏时音频」设「音乐」，music 里混放 MP3 与 AAC，进游戏应随机播到两种格式都有声、游戏无声，出游戏音乐停。
5. **MP3 回归**：真 MP3 点播、时长、拖动 seek、录音屏、音量/静音/DAC 照常。

## v2.19 新增（游戏时音频：游戏声音 / 音乐随机播放，2026-12-11）

### 1. 背景

用户问：打游戏时能不能不听游戏声、改听自己的音乐。板上 ALSA 默认设备是独占的（plug → hw，无 dmix），游戏声和音乐不能同时打开声卡，只能二选一。用户定：音频设置里加「游戏时音频」选项，音乐用随机播放。

### 2. 改动

- **设置**：音频设置屏新增「游戏时音频」下拉框（游戏声音 / 音乐），在咪头测试 / MP3播放 按钮行右侧；改动立即保存，与音量/静音/DAC 同款。所有中文标签 FONT_CJK，下拉框本体与列表都设 FONT_CJK，加 EVENT_BUBBLE。
- **配置**：`/data/audio.conf` 新增键 `game_audio=0/1`（0=游戏声音，默认；1=音乐）。原三键 `headphone_vol/muted/dac_on` 格式一字不动，FCEUX r10 忽略未知键，向后兼容；缺失/非法值回落 0。音量/静音/DAC 是混音器全局设置，对音乐同样生效。
- **随机播放子进程**：同二进制隐藏模式 `v3s_clock_ui --play-mp3-shuffle <dir>`（`main()` 开头判 argv，与 `--play-mp3` 同位置）。扫目录下 `*.mp3`（大小写不敏感，只认普通文件，复用 MP3 屏的扫描过滤；轻量扫描不算时长，启动快），Fisher-Yates 洗牌逐首播（复用 `--play-mp3` 的 minimp3+ALSA 解码路径），一轮播完重新洗牌循环；歌数 >1 时上一轮最后一首不会成为下一轮第一首。单首解不出（0 采样，如 M4A 改名 .mp3）跳过播下一首；整轮 0 首能播则退出（防忙循环）；目录不存在/无 mp3 立即非 0 退出。SIGTERM/SIGINT 干净停止。
- **游戏接线**（`src/nes.c` `launch_nes()`）：设为「音乐」且 `/usr/create_by_E/music` 至少有一首 .mp3 时，进游戏前先起随机播放子进程，FCEUX 带 `SDL_AUDIODRIVER=dummy` 启动（不抢声卡，游戏无声）；出游戏（下滑退出或游戏自己退出）先 SIGTERM 音乐子进程并回收，再停 nespad 回 UI。设为「音乐」但目录无歌：打日志，照常带游戏声音启动，不让用户听静音。音乐子进程起失败同样不挡游戏（退回游戏声音）。设为「游戏声音」时与 v2.18 完全一致。
- `APP_VERSION` 改 v2.19。`src/mode_sm.c`、`src/wifi.c` 未动。
- **附带修复（MP3/录音列表第一次进是空的）**：`src/ui_filelist.c` 的 `tracklist_refresh()` 用 `lv_obj_get_width(list)` 取列表宽度建行，但从未 load 过的屏子对象 coords 还是 0（`lv_obj_set_size` 只写 style、标 layout dirty，layout 要等活动屏刷新才跑），而进屏是先 refresh 再 show，第一次进时宽度读出 1，行全建成 1px 宽看不见；第二次进屏已 load 过才正常。修复：读宽度前先 `lv_obj_update_layout(list)`。一处同时治 MP3 和录音两个列表；调用顺序不变（refresh 在 show 前是为了不闪旧列表）。

### 3. 宿主机测试

`test/test_audio_config.c` 新增 game_audio 用例：默认/缺失/非法（2、-1）→ 0，1 读作 1，旧格式文件（无此键）→ 0，保存→读取往返，保存文件含 `game_audio=1` 行且原三行不变。`test/test_audio_rec_mp3.c` 新增：轻量计数（与全扫描同过滤）、洗牌纯函数（n=16 排列无重复且非恒等、avoid_first 在 200 个种子下恒成立且仍是排列、50 轮跨轮首尾不重复、n=1/n=2/n=0 边界）。

全套 `test/run_asan.sh`：**1750 PASS，0 FAIL**（v2.18 基线 1729 + 本版新增 21；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v219_asan_full.log`）。

### 4. 板上核对（只换 `v3s_clock_ui`，其余与 v2.18 相同）

1. **只换 `/usr/bin/v3s_clock_ui`**，重启应用。`wallpaper_server` / `index.html` / 预置图与 v2.18 一字不差，不用换。设备详情屏程序版本应显示 **v2.19**。
2. 菜单 → 音频设置：咪头测试 / MP3播放 按钮行右侧应有「游戏时音频」下拉框，默认「游戏声音」，汉字正常显示（不是空白/方框）。切到「音乐」，重启应用后应仍是「音乐」（已存 `/data/audio.conf` 的 `game_audio=1`，可 `cat` 核对）。
3. music 目录里放至少 2 首真 MP3，设「音乐」进游戏：应听到随机顺序的音乐、游戏本身无声；一首播完自动下一首；下滑退出游戏，音乐应立即停、回到时钟界面。
4. 设回「游戏声音」进游戏：游戏声音照常，无音乐。
5. 把 music 目录里的 mp3 全部移走（或改名），设「音乐」进游戏：应自动带游戏声音启动（不静音），日志 `/tmp/clockui.log` 里有 `game_audio=music but no mp3` 一行。
6. 回归：音量/静音/DAC 设置照常；音乐模式下调音量，音乐音量跟着变；MP3播放屏点播、录音屏录音不受影响。
7. **列表首进修复**：重启应用后第一次进 MP3播放，列表应直接看到歌（不用退出来再进第二次）；录音列表同理，第一次进就应看到已有录音。

## v2.18 新增（真录音 + 真 MP3，网络电台移除，2026-12-10）

### 1. 背景

v2.17 的音频设置只有音量/静音/DAC 是真的，咪头测试 / MP3播放 / 网络电台只是占位。2026-12-10 21:46 用户板测证实：混音开关打开（Mic1 cap on、Mic1 Boost 4、ADC Gain 4、DAC on、Headphone 63 on）后，`arecord -D hw:0,0 -r 48000 -f S16_LE -c 2` 能录到声音、`aplay` 能放出来——录音通路已通，只差界面。用户定：录音 + MP3 一起做；网络收音机先移除（实现起来麻烦）；录音存 `/usr/create_by_E/recoder/`（注意拼写 recoder，不是 recorder），MP3 在 `/usr/create_by_E/music/`。

### 2. 改动

- **网络电台移除**：音频屏的网络电台按钮 + 回调删除；src/、test/ 里无残留，二进制里 `strings` 核对为 0（本 README 只在 v2.18 说明与 v2.17 历史小节里提及移除一事）。
- **真录音**（新屏 `scr_rec`，`src/ui_rec.c` + 纯逻辑 `src/audio_rec.{h,c}`）：点 开始录制 先调 `audio_mixer_prepare_rec()`——先应用已存的音量/DAC 配置，再开 Mic1 捕获开关、Mic1 Boost 4、ADC Gain 4（带回读日志）；混音器不可用时拒绝开始、状态行显示“混音器：不可用”，绝不崩溃。录音是 fork/exec 的 arecord 子进程（与 nes.c 起 fceux 同款模式），`arecord -D hw:0,0 -r 48000 -f S16_LE -c 2 <文件>`，不带 `-d`（停止靠信号）；子进程环境里设好 `ALSA_CONFIG_PATH/DIR`（`/usr/share/alsa/`）。文件 `rec_YYYYMMDD_HHMMSS.wav`，同秒冲突加 `_2` 后缀。暂停 = SIGSTOP、继续 = SIGCONT；停止 = SIGTERM + 1 秒 + SIGKILL（arecord 收到 SIGTERM 自己写好 WAV 头）。大字时长标签（Montserrat 48，只显示数字）250ms 定时刷新，暂停时停住；离开本屏不停止录音。列表扫 `/usr/create_by_E/recoder/*.wav`（大小写不敏感后缀，只认普通文件，子目录/符号链接跳过），按名排序（rec_ 时间戳按名排即按时间排，最旧在前）；时长由文件大小算：`(size - 44) / 192000` 秒（48kHz 双声道 S16_LE = 192000 B/s），显示 mm:ss；每行点一下播放（aplay 子进程）、有 删除 按钮；最多 10 条，第 11 条保存时先删最旧的；空列表显示“暂无录音”。
- **真 MP3**（新屏 `scr_mp3`，`src/ui_mp3.c` + `src/audio_mp3.{h,c}`）：列表扫 `MP3_DIR`（`/usr/create_by_E/music/`，`audio_mp3.c` 顶部 `#define`，一行可改），`*.mp3` 大小写不敏感；目录不存在显示“目录不存在：/usr/create_by_E/music/”。时长由手写帧头扫描算（3 帧连续有效才锁定、跳过 ID3v2、1152 采样/帧 MPEG-1、576 MPEG-2/2.5），扫不出的文件时长记 0 但仍列出。播放是同二进制的隐藏子进程模式 `v3s_clock_ui --play-mp3 <文件>`（`main()` 开头先判 argv、再初始化 LVGL，`_exit` 返回播放码；UI 用 SIGTERM 停它——不用线程，是因为 UI 线程绝不能被解码/ALSA 阻塞，且 SIGTERM 停得干净、无共享状态要收尾）。子进程用 minimp3（单头文件公有领域解码器，`src/vendor/minimp3.h`，2026-12-10 自上游取回，`MINIMP3_IMPLEMENTATION` 只在 `audio_mp3.c` 里）解码、PCM 写 ALSA `"default"`；PCM 设备在首帧解出后按该帧的实际采样率/声道打开（通常 44100 双声道，48000/单声道也行）；自然播完 `snd_pcm_drain`、被 SIGTERM 则 `snd_pcm_drop`，都正常退出；欠载 EPIPE 用 `snd_pcm_prepare` 恢复。MP3 列表行只有播放（没有删除；删除只属于录音）。
- **共用列表组件**（`src/ui_filelist.{h,c}`）：两个屏共用——可滚动容器、行高 48px + 4px 间隔、“名字 mm:ss”、点行播放、可选每行 删除 按钮；长名字 `LV_LABEL_LONG_DOT` 截断；所有中文标签显式设 FONT_CJK；按钮加 EVENT_BUBBLE（v2.9 教训）。
- **接线**：`common.h/.c` 加 `scr_rec` / `scr_mp3` / `build_rec()` / `build_mp3()`；`main.c` 里 `build_audio()` 之后、`toast_init()` 之前预建两屏；`ui_toast.c` 的手势屏数组加两屏；`ui_audio.c` 的两个按钮改调 `rec_enter()` / `mp3_enter()`（进屏前先刷新列表）。
- **字库**：`test/audit_font16.py`——16px 缺 **0**；28px 缺 177（v2.17 是 172），新增的 5 个码点（多、盖、继、续、覆）全是 16px 渲染的标签（列表头“最多…覆盖最旧”、“继续”按钮），新屏里没有汉字用 28px 渲染（大字时长标签是 Montserrat 48、只显示数字/冒号/斜杠），不用补字。

### 3. 宿主机测试（新增 `test/test_audio_rec_mp3.c`，42 项，已在 `test/run_asan.sh` 登记；另更新 `test_toast_screens.c` 到 12 个屏）

WAV 时长数学（0/44/45 字节 → 0 秒、192044 → 1 秒、截断、10 分钟）；mm:ss（0、5、65、3907、负数）；.wav/.mp3 后缀（大小写不敏感真后缀，`.bak`/错后缀拒掉）；录音扫描（只认 *.wav 普通文件，txt/子目录/符号链接跳过，按名排即按时间排，时长由大小算，缺目录 → -1）；裁剪（14 条 → 留 10 条，删最旧 4 条）；新文件名（目录自动建、`rec_YYYYMMDD_HHMMSS.wav`、同秒冲突 → `_2`）；MP3 帧头扫描（手工做的有效帧：128kbps/44100Hz MPEG-1 Layer III，100 帧 → 115200 采样、44100Hz、双声道、2 秒；ID3v2 跳过；垃圾/2 帧文件 → -1）；minimp3 真解码手工帧（每帧 1152 采样、44100Hz、双声道——证明夹具是真能解的，不只是帧头长得像）；MP3 目录扫描（*.mp3 + *.MP3 列出、.txt 跳过、排序、50 帧 → 1 秒）。

全套 `test/run_asan.sh`：**1729 PASS，0 FAIL**（v2.17 日志 1675 + 本版新增 54：新测试 42 + toast 屏测试新增 2 屏×6 项；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v218_asan_full.log`）。

### 4. 板上核对（只换 `v3s_clock_ui`，其余与 v2.17 相同）

1. **只换 `/usr/bin/v3s_clock_ui`**，重启应用。`wallpaper_server` / `index.html` / 预置图与 v2.17 一字不差，不用换。
2. 菜单 → 音频设置：网络电台按钮已不在，只剩“咪头测试 / MP3播放”。
3. 点 咪头测试：首次列表显示“暂无录音”。点 开始录制，录 5 秒，中间点 暂停 等 2 秒，再点 继续，录满后点 停止；时长标签应实时走字、暂停时停住。
4. 列表出现新文件 `rec_YYYYMMDD_HHMMSS.wav`，带时长（如 00:05）。点它播放，应听到刚才的录音；点 停止 停下。
5. 点该行的 删除，文件从列表消失。
6. 连续录 11 条（可短录），第 11 条保存后最旧的一条应自动消失（列表始终 ≤10 条）。
7. 放一个 MP3 到 `/usr/create_by_E/music/`（如 `test.mp3`），进 MP3播放：列表出现该文件带时长；点它播放，应出声；顶部显示文件名与已播时间；点 停止 停下。
8. 把 `/usr/create_by_E/music/` 整个移走再进 MP3播放：应显示“目录不存在：/usr/create_by_E/music/”。
9. **关键验证项（暂停）**：第 3 步那条含一次暂停/继续的录音，回放时应完整无断、无杂音、无截断。暂停用的是 SIGSTOP/SIGCONT（arecord 能否在板上干净地挺过这两个信号 + 随后的 SIGTERM，只能板上验证）。若暂停后录音损坏或停止后文件无法播放，记下现象——fallback 是暂停时停掉当前段、继续时开新段、停止时拼接，不要自己改代码。
10. 回归：`/data/audio.conf` 不变（音量/静音/DAC 不受录音影响）；重启后音量恢复仍正常；设备详情屏程序版本应显示 **v2.18**。

## v2.17 新增（音频设置，2026-12-10）

### 1. 背景

板上混音开关默认全关（耳机 0/off、DAC off），之前每次放音都要手动 amixer。用户定：先做音量/静音菜单；咪头测试、MP3、网络电台只做占位（录音仍是 EIO、未调通，不做假功能）。

### 2. 改动

- 菜单 10 → 11 项：“音频设置”插在“返回首页”之前，环间距 360/11 度、半径仍 175；初始选中仍是 AI 对话（初始旋转 54 → 74 度）。相邻卡片中心距约 98.6px，卡片宽 100px——相邻卡片在顶部附近缩放约 93%（有效宽约 93px），不重叠。
- 新增 `src/audio_config.{h,c}`：`/data/audio.conf` 的读/写/限幅（纯逻辑，宿主机可测）。格式是与 FCEUX r10 共用的约定：`headphone_vol=N`（0–63）、`muted=0/1`、`dac_on=0/1`；缺文件/非法值回落到 63/0/1；保存用 tmp+rename 原子写。
- 新增 `src/audio_mixer.{h,c}`：ALSA mixer API（静态 alsa-lib，调用序列与 FCEUX r7 `v3s_audio_setup.cpp` 相同）——先设 `ALSA_CONFIG_PATH/DIR` 到 `/usr/share/alsa/`（仅当文件存在、环境未设时），再把 'Headphone Source' 枚举设为 DAC、'Headphone' 音量设为配置值、开关按 muted 开/关、'DAC' 开关按 dac_on 开/关；失败只打 `[audio] warning` 到 stderr、返回 -1，绝不阻塞启动。
- 新增 `src/ui_audio.{h,c}`：音频设置屏（`mk_topbar` 默认返回按钮 (662,434) 130×40）。音量滑杆 + 数值 + −/+ 步进（改动立即应用并保存）；静音/DAC 各一个开关；耳机声源只读 “DAC”；三个占位按钮点一下只显示一条 2.5 秒提示（咪头测试待录音调通后启用 / MP3播放待接入 / 网络电台待接入），不做任何其它事；底部状态行显示混音器可用/不可用。所有中文标签显式设 FONT_CJK；滑杆/开关/按钮都加了 EVENT_BUBBLE（v2.9 教训）。
- 新增 `toast_msg()`（`src/ui_toast.c`）：2.5 秒自动消失的消息提示（复用截图提示的 label+timer 模式，放在 `lv_layer_top()` 上）。注意：之前没有消息 toast API——`toast_show()` 只是打开快捷设置面板，没有文字参数；`toast_msg()` 是本版新增的。
- 28px 字体补了两个字形：音 U+97F3、频 U+9891（`test/gen_audio_glyphs.py` 生成、`test/patch_audio_glyphs.py` 打补丁，ids 441–442，cmap_num 12 → 14；金色文件 `test/audio_glyph_*_golden.txt`，`test_font_menu.c` 用真实 LVGL 解码器核对）。之前 audit 显示这两个字在 28px 字体里缺失（sparse miss），“音频设置”在菜单中心圆盘会显示成“  设置”。
- `main.c`：启动时 `ui_config_load()` 之后读 `/data/audio.conf` 并应用到混音器（失败只记日志，启动不阻塞）；`build_audio()` 在 `build_clock()` 之后、`ui_chat_build()` 之前（toast 才能给它挂手势）。
- `Makefile`：ARM 链 `~/workspace/build/fceux_r5/alsa_install/lib/libasound.a`，HOST 链系统 `-lasound`；`test/run_asan.sh` 里 `-lasound` 跟 `-lz` 一样随 `CURL_LIB` 走（每个宿主机链接都编 `src/*.c`）。

### 3. 宿主机测试（新增 `test/test_audio_config.c`，已在 `test/run_asan.sh` 登记；另更新 `test_ring.c` / `test_chat_menu.c` / `test_font_menu.c` / `test_toast_screens.c` / `test_games.c` 到 11 项环）

15 项，全部内容：缺文件回落默认值（63/0/1）；音量 99 → 63、−5 → 0 双向限幅；muted/dac_on 只接受 0/1、其它值回落默认；未知键与畸形行忽略、有效行照常读；保存→读取往返三字段不变；保存文件确为 `headphone_vol=` / `muted=` / `dac_on=` 三行（FCEUX r10 共用的格式）；保存时也限幅（99 不会落盘）。

全套 `test/run_asan.sh`：**1675 PASS，0 FAIL**（v2.16.2 日志 1639 + 本版新增 36；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v217_asan_full2.log`）。第一轮曾有 1 个 FAIL（`test_games.c` 里漏改的“10 张环卡片”断言），修测试后重跑全套归零——该 FAIL 是测试本身没跟上 11 项环，不是程序问题。

### 4. 板上核对（只换 `v3s_clock_ui`，其余与 v2.16.2 相同）

1. **只换 `/usr/bin/v3s_clock_ui`**，重启应用。`wallpaper_server` / `index.html` / 预置图与 v2.16.2 一字不差，不用换。
2. 从右边缘左滑进菜单，转动圆环——“音频设置”出现在“益智游戏”和“返回首页”之间；点进去。
3. 拖音量滑杆（放着游戏/音乐时音量应立即跟随），旁边数字一致；−/+ 每次改 1。
4. 静音开 → 耳机静音、滑杆数值不变；关 → 同音量恢复。DAC 关 → 无声；开 → 恢复。
5. 耳机声源显示 “DAC”（不可改）。点“咪头测试 / MP3播放 / 网络电台”：只出现一条短提示、2.5 秒消失，不跳屏、不出声。
6. 右下角“返回菜单”回圆环菜单。设备详情屏程序版本应显示 **v2.17**。
7. 持久化：设音量 30、静音开，重启应用后仍是 30 且静音；`/data/audio.conf` 应为 `headphone_vol=30`、`muted=1`、`dac_on=1`。
8. 串口启动日志不应有 `[audio] warning`；若混音器失败，音频屏底部状态行显示“混音器：不可用”。

## v2.16.2 新增（NES 游戏列表递归扫描 + 大小写不敏感后缀，2026-12-10）

### 1. 背景（用户 2026-12-10 板测）

v2.16.1 修好中文字体后，用户的中文 ROM 还是没出现在列表里。原因不在字体也不在传输（SFTP 传上去的字节已核对是正确 UTF-8）：`build_nes()` 只扫 `ROM_DIR`（`/usr/create_by_E/rom`）顶层，且用大小写敏感的 `strstr(e->d_name, ".nes")` 匹配。用户的中文 ROM 放在子目录 `rom/hz/` 里，另有一些文件是大写 `.NES` 结尾——两类都扫不到。

### 2. 改动（只动 `src/ui_nes.c` 一处 + 版本号）

- 新增 `nes_scan_dir()`：递归扫描 `ROM_DIR`，最多 4 层子目录；用 `lstat` 判断类型，**符号链接一律不跟**（链出 ROM 树或成环的链接不会被扫描），跳过 `.` / `..`。
- 新增 `nes_has_nes_ext()`：真后缀匹配、大小写不敏感——`.nes` / `.NES` / `.Nes` 都算，`x.nes.bak` 不算（旧的 `strstr(".nes")` 会把它误算进来）。
- 列表按钮的 label 改为相对 `ROM_DIR` 的路径（如 `hz/[002] 桌面类 - 中国象棋.nes`，顶层仍是 `foo.nes`）；`nes_list_btn_cb()` 仍按 `ROM_DIR + "/" + label` 拼启动路径，所以子目录 ROM 启动时路径里带子目录。**每**个按钮 label 仍设 `FONT_CJK`（v2.16.1 的修法原样保留）。
- `APP_VERSION` → `"v2.16.2"`。

### 3. 宿主机测试（新增 `test/test_nes_list_subdir.c`，已在 `test/run_asan.sh` 登记）

9 项，全部内容：假 ROM 目录里放一个顶层 `.nes`、一个子目录中文名 `.NES`（大写后缀）、一个两层嵌套的 `.Nes`、一个子目录 `x.nes.bak`、一个顶层 `top2.nes.bak`、一个子目录 `.txt`；列表恰好 3 个按钮；顶层 `.nes` 仍在；子目录 `.NES` 以相对路径 label `hz/[002] 桌面类 - 中国象棋.NES` 出现；嵌套 `.Nes` 以 `deep/deep.Nes` 出现；两个 `.nes.bak` 都不出现；每个按钮 label 的字体仍是 FONT_CJK（v2.16.1 不回归）；点子目录按钮时假 fceux 收到的参数是带子目录的完整路径 `/usr/create_by_E/rom/hz/[002] 桌面类 - 中国象棋.NES`。反向验证：对未修复的 `ui_nes.c` 跑此测试，6 项 FAIL（按钮数、两个子目录项、`.bak` 项、字体计数、点击项），证明测试能抓住这个 bug。

全套 `test/run_asan.sh`：**1639 PASS，0 FAIL**（v2.16.1 日志 1630 + 本版新增 9；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v2162_asan_full.log`）。

### 4. 板上核对（只换 `v3s_clock_ui`，其余与 v2.16.1 相同）

1. **只换 `/usr/bin/v3s_clock_ui`**，重启应用。`wallpaper_server` / `index.html` / 预置图与 v2.16.1 一字不差，不用换。
2. ROM 不用动：`rom/hz/` 里的中文 ROM 就放在原地，`.NES` 大写后缀也不用改名。进“Nes游戏”列表应看到 `hz/[002] 桌面类 - 中国象棋.nes` 这样的条目（带子目录名前缀），点进去游戏能玩、下滑能退出。
3. 设备详情屏程序版本应显示 **v2.16.2**。

## v2.16.1 新增（NES 游戏列表中文 ROM 名显示，2026-12-10）

### 1. 背景

v2.16 的 `build_nes()` 把 ROM 文件名直接传给 `lv_list_add_btn()` 当按钮文字，却没给按钮的 label 设字体。LVGL 默认字体是 Montserrat 14、没有中文，所以中文 ROM 名在列表里显示为空白——和 v2.8 对话屏汉字不显示是同一个坑（ui_chat.c 里写明了：新控件必须显式设 FONT_CJK）。`ls` 显示 `??` 只是串口终端没有 UTF-8 语言环境，文件本身的字节是好的，不用管。

### 2. 改动（只动 `src/ui_nes.c` 一处 + 版本号）

- `build_nes()` 里 `lv_list_add_btn` 返回按钮后，取它的第 0 个子控件（就是 label，`nes_list_btn_cb` 里已经是这么取的），设 `lv_obj_set_style_text_font(l, FONT_CJK, 0)`。
- `APP_VERSION` → `"v2.16.1"`。

### 3. 宿主机测试（新增 `test/test_nes_list_font.c`，已在 `test/run_asan.sh` 登记）

5 项，全部内容：假 ROM 目录（`/usr/create_by_E/rom`）里放一个 ASCII 名 `.nes`、一个中文名 `.nes`（UTF-8）、一个非 `.nes` 文件；列表恰好 2 个按钮（非 `.nes` 被跳过）；每个按钮 label 的字体都是 FONT_CJK；两个名字都原样出现在 label 文字里（顺序无关）。反向验证：对未修复的 `ui_nes.c` 跑此测试，恰好只在字体断言上 FAIL（其余 4 项 PASS），证明测试能抓住这个 bug。

全套 `test/run_asan.sh`：**1630 PASS，0 FAIL**（v2.16 日志 1625 + 本版新增 5；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v2161_asan_full.log`）。

### 4. 板上核对（只换 `v3s_clock_ui`，其余与 v2.16 相同）

1. 传一个中文名 ROM（如 `超级马里奥.nes`）到 `/usr/create_by_E/rom/`，进“Nes游戏”列表，中文名应正常显示；点进去游戏能玩、下滑能退出。
2. **传输编码提醒**：LVGL 按 UTF-8 解码文件名。如果 SecureCRT 传的是 GBK 字节，修好字体后中文名会显示为错字（不是空白，是错字），那就说明传输编码不对——到时再定是改 SecureCRT 的文件名编码还是别的办法。这一步只解决字体问题。
3. 触屏已于 2026-12-10 14:55 恢复正常（用户判断可能是排线松动），evtest 与 nespad 都能实时反应触摸/按键状态——v2.16 的下滑退出板测现在就可以做了，不用等新 NS2009 芯片（已下单的那颗当备件）。

## v2.16 新增（FCEUX 整合替代 InfoNES，2026-12-10）

### 1. 背景（用户 2026-12-04 定、2026-12-09 板测验证）

InfoNES 核心是上世纪 90 年代的代码，mapper 支持不全、PPU 时序不准，部分游戏画面错误；换核心才能修。FCEUX 2.6.6 是最后一个带独立 SDL 前端的版本，mapper 覆盖与精度远超 InfoNES；fbdev 补丁让它直接画 `/dev/fb0`（SDL 只负责输入）。r4 已在板上实测：游戏画面出、按键能控制游戏（r4 修的是 FCEUX 自身的 bug：无 GTK 构建里 `FCEUD_UpdateInput()` 在运行中一次都没被调用，核心每帧读的 `JSreturn` 永远是 0；r4 在 `FCEUD_Update()` 末尾恢复了每帧轮询）。音频已搁置（2026-12-09 用户决定），所以整合用无音频的 r4，不用 r5。

### 2. 改动（只动 `src/nes.{h,c}` + `src/common.h` + `src/ui_toast.c` 一行注释 + 版本号）

- `launch_nes()` 改 exec `/usr/bin/fceux`（argv `"fceux" + ROM 路径`），子进程 exec 前 `setenv("SDL_VIDEODRIVER", "evdev", 1)`。**不设 `SDL_EVDEV_DEVICES`**：nespad 的 uinput 节点号每次启动都变（event3、event6……），硬编码必错；单机测试已验证自动扫描能自己找到手柄键盘。
- 进游戏前起 nespad：`nes_start_pad()` fork/exec `/usr/bin/nespad`，**不带任何参数**（生产形态：默认 500ms 闪灯，不要 `-v`）。出游戏后 `nes_stop_pad()` 停掉它：SIGTERM，等 1 秒，还在则 SIGKILL——与下滑退出的杀游戏模式完全一致（抽成共用的 `nes_kill_child()`，下滑退出那处原来内联的循环也改调它）。
- 手柄就绪等待：SDL 只在 `SDL_Init` 时扫描一次输入设备，fceux 起早了会整局没按键（r2 单机测试吃过的亏）。`nes_wait_for_pad()` 在起 nespad 后等它的 uinput 键盘以新 `/dev/input/event*` 节点出现（50ms 一探，最多 1 秒）；超时也不拦游戏（直接起，记一行日志）。
- uinput 模块：nespad 要 `/dev/uinput`，而 `uinput.ko` 重启后会丢。`nes_ensure_uinput()` 在进游戏前检查：设备在就直接用；不在就试 `insmod /ko_path/uinput.ko`，成功后再验一次设备；**模块找不到也不拒绝启动游戏**（只记日志，手柄不能用而已，下滑退出仍可用）。
- 不动的：下滑退出状态机（v2.2，`nes_swipe_exit_fd` 只把杀子进程抽成共用函数，判定逻辑一字不动）、ROM 扫描（`ui_nes.c`）、`mode_sm.c`/`wifi.c` 切换代码。`APP_VERSION` → `"v2.16"`。
- 旧的 `INFONES_PATH`（`/usr/create_by_E/InfoNES`）已删；新路径 `FCEUX_PATH`（`/usr/bin/fceux`）、`NESPAD_PATH`（`/usr/bin/nespad`）、`UINPUT_DEV`（`/dev/uinput`）、`UINPUT_KO_PATH`（`/ko_path/uinput.ko`）都在 `common.h`。

### 3. 未确认点（板测时核对，见第 5 节）

- **uinput.ko 的板上真实路径未确认**。任务只让先试 `/ko_path/uinput.ko`（cfg80211/r8723bs 住的地方）。用户 2026-12-09 在 VM 上编出模块并 insmod 成功，但没说拷到板上哪个目录了。如果 `/ko_path/uinput.ko` 不存在，日志会明写 `uinput module not found at /ko_path/uinput.ko`，游戏照常启动、手柄不能用；到时按日志里的实际路径改 `UINPUT_KO_PATH` 重新编（改一行 `#define` 即可）。也可以考虑把 insmod 写进启动脚本（S99clockui）做成开机自动加载，省得每次进游戏都补——等板测确认路径后再定。
- **触屏下滑退出暂时无法板测**。NS2009 被 4.3V 过压打伤（2026-12-10 判别：V3s 的 I2C 是好的，坏的就是 NS2009），新芯片已下单、过几天才到。下滑退出逻辑本身一字没动，主机测试也过了；等新芯片换好后再按第 5 节第 3 条实测。

### 4. 宿主机测试（新增 `test/test_nes_launch.c`，已在 `test/run_asan.sh` 登记）

21 项，全部内容：(a) uinput 设备在 → ensure 返回 1、不发 insmod；(b) 设备缺 + .ko 在 → 恰好一次 `insmod <ko>`（命令字符串逐字核对），设备仍缺时返回 0；(c) 设备缺 + .ko 缺 → 不发 insmod、返回 0；(d) 完整启动：假 fceux 收到 ROM 路径（$1）且恰好一个参数，子进程环境里 `SDL_VIDEODRIVER=evdev`，假 nespad 收到 0 个参数（无 `-v`），手柄就绪等待在事件节点出现后提前返回（<800ms，没等满 1 秒超时），出游戏后 nespad 收到 SIGTERM 且被 reap（`kill(pid,0)` 报 ESRCH，无僵尸）；(e) fceux 不存在 → 立即返回、nespad 一次都没起；(f) nespad 不存在 → 游戏照常启动；(g) kill helper：已死/非法 pid 立即返回、活的 sleeper 被 SIGTERM 后 900ms 内死透并被 reap。假 fceux/nespad 是 shell 脚本（env 覆盖 `NES_TEST_FCEUX_PATH` / `NES_TEST_NESPAD_PATH` / `NES_TEST_UINPUT_DEV` / `NES_TEST_UINPUT_KO` / `NES_TEST_INPUT_DIR` / `NES_TEST_PAD_WAIT_MS`），insmod 经 `nes_set_shell` 注入的 recorder 观测（mode_sm 同款做法）。注：#! 脚本里看不到 execl 的 argv[0]——实测 `execl("fceux", rom)` 进脚本后 `$@` 只有 `"<rom>"`（nargs 1），argv[0] 被脚本路径顶掉了；所以 fceux 的断言是 ROM 路径 + nargs 1，不是字面 "fceux"。

全套 `test/run_asan.sh`：**1625 PASS，0 FAIL**（v2.15 日志 1604 + 本版新增 21；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v216_asan_full.log`）。

## v2.16 板上核对清单（新增）

1. 安装：**只换 `v3s_clock_ui`**（→ `/usr/bin/`，重启应用）。`wallpaper_server` / `index.html` / 预置图与 v2.15 一字不差，不用换。另需板上已有：FCEUX r4 的 `/usr/bin/fceux`（`fceux_fbdev_v3s_r4.zip`，已装）、nespad v2.2 的 `/usr/bin/nespad`（`v3s_nespad_v2_2.zip`，方向映射已修正为上左下右）、`uinput.ko`（见第 3 条核对路径）。
2. 进“Nes游戏”点一个 ROM：串口应依次出现 `uinput device ... present`（或 insmod 行）、`nespad started`、`pad device appeared after ...ms`、fceux 启动行；游戏画面出，方向/AB/Start/Select 都能控制游戏（nespad v2.2 方向验证：KEY2→左、KEY3→下）。
3. 下滑退出：屏幕顶部向下滑动，游戏退出、回游戏列表，串口有 `swipe top-down detected, game killed` + `stopping nespad`；退出后 nespad 进程不在了（`ps | grep nespad` 为空），再进游戏手柄仍可用。**本条等 NS2009 新芯片换好、触屏恢复后再测**（见第 3 条）。
4. uinput 路径核对：`ls /ko_path/uinput.ko`——在就不用管；不在就把真实路径告诉我（或直接把模块拷到 `/ko_path/uinput.ko`），日志里的 `uinput module not found` 行会确认。
5. 断电重启后再进游戏：手柄仍可用（insmod 补加载生效）；若提示模块找不到，按第 4 条处理。
6. 设备详情屏程序版本应显示 **v2.16**。
7. 回归：其它屏与 AI 对话、天气、壁纸、网络都不变；网络切换仍按 v2.0.3 回退（本版没动）。

## v2.15 新增（NTP 更新间隔 + 定期同步，2026-12-07）

### 1. 板上现象（用户 2026-12-07，v2.14）

早上发现时钟秒数比实际快走了几秒，怀疑 NTP 没进行间隔修正。

### 2. 核实结论

v2.14 的 NTP 只有三个一次性触发点，全是一次性的，没有任何间隔/定时调用：开机状态机一次（`wifi.c` 的 `WIFI_SM_NTP`）、WiFi 连上时 `g_wifi_ok` 0→1 一次（`ui_poll.c:92` 的 `ntp_try_once_async()`）、时间设置页手动“强制 NTP 同步”按钮一次（`ui_clock.c:121`）。`ntp_try_once_async()` 本身只是一次性 guarded 启动，不排任何后续任务。板无 RTC，对准后时钟靠内核自由走，整夜攒下几秒误差。2026-11-30 定的“联网每 30 分钟同步”只落了连上那一下，间隔那半截从未实现。

### 3. 改动

- 时间设置屏（`scr_clock`，`ui_clock.c`）在“强制 NTP 同步”按钮下方加“NTP 更新间隔”下拉框：选项关闭/15分钟/30分钟/1小时/2小时，默认 30 分钟；写法照壁纸页 `wp_auto_dd`（`FONT_CJK` 本体+列表都要设；`y=348` 不在顶部滑动条带内，不加 `EVENT_BUBBLE`；LVGL 列表空间不足时自动向上展开）；选中后保存并立即重置计时（`g_ntp_last = now`，下次自动同步顺延一整个间隔），状态写进已有的 `g_ntp_label`。
- 持久化：新建 `/data/ntp.conf`（一行 `interval_min=N`），`net.c` 的 `ntp_config_load/save` 照 `wallpaper.c` 的 `wp_config_load/save` 写；只接受 0/15/30/60/120，文件缺失保持默认 30，非法数值回落到 30；`build_clock()` 开头加载一次。
- 定期同步：在 `ui_poll_cb` 每 tick 都跑的公共段（v2.14 壁纸自动更新判断之后、屏幕分发之前）加判断：间隔 > 0 且未在同步中（`g_ntp_running == 0`）且 `now - g_ntp_last >= 间隔*60` → 在线检查（先读缓存 `g_wifi_ok`，为 0 再探一次 `wifi_live_connected()`）→ 在线则打时间戳、记日志 `"ntp: periodic sync (interval %dm)"`（与连上那次的 `"ntp: auto sync on connect"` 区分开）、`ntp_try_once_async()`；离线同样打时间戳、下个间隔再试（与壁纸离线重试一致）。
- 计时联动（与天气自动刷新同款语义）：手动“强制 NTP 同步”按钮和连上自动同步触发时也打 `g_ntp_last = now`；`g_ntp_last` 初始为 0，从未同步过时第一次在线 tick 即触发一次（补开机状态机之后可能错过的那次）。同步线程本来就不设 `g_worker_busy`（不动）；`mode_sm.c`/`wifi.c` 切换代码、壁纸自动更新、天气自动刷新一律不动。

### 4. 宿主机测试（新增 `test/test_ntp_auto.c`，已在 `test/run_asan.sh` 登记）

37 项，全部内容：(a) prime：0→1 跃变打时间戳、记连上同步行；(b) 到期+在线+空闲：触发——定期日志行+1（带 30m 间隔字样）、`g_ntp_last` 打到现在、NTP 尝试真启动（`ntp: trying` 计数增长）；(c) 间隔内（10 分钟前）：不触发，`g_ntp_last` 不变、无新尝试；(d) 离线：不触发、无尝试，但 `g_ntp_last` 被推到现在（下个间隔再试），`g_wifi_ok` 保持 0；(e) 间隔=0：不触发，`g_ntp_last` 不变；(f) 手动按钮：打时间戳、标签“正在同步 NTP ...”，紧接着的一次 poll 不触发定期同步；(g) 连上跃变：连上日志行+1、`g_ntp_last` 打时间戳、定期行不增加；(h) 下拉框改选项：初始选中 30 分钟，选关闭→值 0、打时间戳、配置文件 `interval_min=0`、标签“已关闭”，选回 30 分钟→值 30、配置文件 `interval_min=30`；(i) 配置往返：`interval_min=15` 接受、`interval_min=999` 回落 30、保存写回 `interval_min=30`。fake `wpa_cli`/`ip`（state 文件驱动，test_wifi_gate.c 同款）+ fake shell（`mode_sm_set_shell`，STA server 确保直接返回）+ fake /data；NTP 线程跑真实 DNS（硬编码 114.114.114.114:53，沙箱内快速失败，与 test_ntp_on_connect 同款）。

全套 `test/run_asan.sh`：**1604 PASS，0 FAIL**（v2.14 日志 1567 + 本版新增 37；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v215_asan_full.log`）。

## v2.15 板上核对清单（新增）

1. 间隔设 30 分钟停首页，`/tmp/clockui.log` 里应周期性出现定期同步行（`ntp: periodic sync (interval 30m)`），时钟过夜不再快几秒。
2. 间隔改关闭后停同步。
3. 手动点一次同步后下次自动同步顺延 30 分钟。
4. 断网时不触发、联网后恢复。
5. 设备详情屏程序版本应显示 **v2.15**（v2.14 漏改版本号的坑本版已修）。
6. 安装：**只换 `v3s_clock_ui`**（→ `/usr/bin/`，重启应用）。`wallpaper_server` / `index.html` / 预置图与 v2.14 一字不差，不用换。

## v2.14 新增（壁纸网络自动更新后台触发，2026-12-06）

### 1. 板上现象（用户 2026-12-06，v2.13）

网络已连、来源=网络、间隔=5 分钟，壁纸不会在后台自动换；只有手动进壁纸设置页，才会下载一张并设为系统壁纸。

### 2. 根因

`src/ui_poll.c` 的 `ui_poll_cb` 里，自动更新判断（`g_wp_source_net && g_wp_auto_min > 0 && !busy`，`now - g_wp_auto_last >= 间隔`，到时 `run_thread(random_wallpaper_thread)`）包在 `if (lv_scr_act() == scr_wp)` 分支里。`ui_poll_cb` 按当前界面分发，每个分支末尾 `return`，所以只有壁纸设置页是当前屏时才执行这段；首页 `scr_time` 或别的屏时根本不走。`g_wp_auto_last` 开机时在 `build_wp()` 里记一次，之后只在改间隔、切来源、触发下载时刷新，所以开机 5 分钟后一进设置页判断立刻成立、马上下载——看起来就是“进了才动”。同类老问题：网页上传自动采用（v2.0.4）、工作线程交接（v2.3）、天气自动刷新（v2.11）都已挪到每 tick 都跑的公共段；壁纸自动更新是剩下的唯一一个还困在界面分支里的。

### 3. 改动（只动 `src/ui_poll.c` + 测试）

把判断从 `scr_wp` 分支里挪出来，放到 `ui_poll_cb` 每 tick 都跑的公共段，紧挨 `if (wx_auto_due()) wx_refresh_async();` 之后、屏幕分发之前。守卫一个不减：来源=网络 + 间隔已设 + worker 空闲（`busy` 在新位置自己从 `g_lock` 下读一份 `g_worker_busy`）+ WiFi 通（先读缓存的 `g_wifi_ok`，为 0 再探一次 `wifi_live_connected()`；离线则 `g_wp_auto_last = now`，下个间隔再试，不往断掉的链路里发下载）；触发时 `g_wp_random_apply = 1`、`g_wp_dl_orient = g_orient_portrait`、`g_wp_auto_last = now`、状态文本、`run_thread(random_wallpaper_thread)`。状态文本继续走 `wp_set_status_guarded`（不在壁纸页时它提前返回，是安全的）。`scr_wp` 分支其余内容原样不动，只改了分支头注释。`wp_src_dd_cb` 切到网络时立即下载、`wp_auto_dd_cb` 改间隔时打时间戳、`build_wp` 开机打时间戳、下载线程、每 tick 的 worker 交接、天气自动刷新、NTP、`mode_sm.c`/`wifi.c` 切换代码一律不动。

### 4. 宿主机测试（新增 `test/test_wp_auto.c`，已在 `test/run_asan.sh` 登记）

30 项，全部内容：(a) 到期+在线+在首页（`scr_time`）：触发——`g_wp_random_apply==1`、`g_wp_auto_last` 打到现在、`g_worker_busy==1`、fake curl 真跑了、状态行“自动更新：正在下载随机壁纸...”；(b) 间隔内（4 分钟前）：不触发，`auto_last` 不变；(c) 离线：不触发，但 `auto_last` 被推到现在（下个间隔再试），`g_wifi_ok` 保持 0；(d) 来源=本地：不触发；(e) 间隔=关闭：不触发；(f) 到期+在线+在壁纸页：仍触发（挪动没弄坏原来能走的路）。fake `wpa_cli`/`ip`/`curl`（state 文件驱动，test_wifi_gate.c 同款）+ fake shell（`mode_sm_set_shell`，STA server 确保直接返回）+ fake /data。反向验证：同一份测试在 v2.13 树上编，case 1 五项全 FAIL、case 3 计时推送 FAIL、case 6 仍 PASS——测试确实能抓住这个 bug。

全套 `test/run_asan.sh`：**1567 PASS，0 FAIL**（v2.13 日志 1537 + 本版新增 30；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v214_asan_full.log`）。

## v2.14 板上核对清单（新增）

1. 开机联网，来源=网络，间隔=5 分钟，停在首页不动；5 分钟后首页背景应自己换掉（不用进壁纸设置页）。
2. `/tmp/clockui.log` 里应有“自动更新：正在下载随机壁纸...”。
3. 来源改回本地 → 停在首页 5 分钟以上，背景不再自己换。
4. 间隔改回关闭 → 同上，不再自己换。
5. 断网时不下载，下个间隔联网后恢复自动换。
6. 进壁纸设置页仍正常（列表、预览、设为壁纸、切到网络立即下第一张）。
7. 安装：**只换 `v3s_clock_ui`**（→ `/usr/bin/`，重启应用）。`wallpaper_server` / `index.html` / 预置图与 v2.13 一字不差，不用换。

## v2.13 新增（STA 网页上传 + IP 提示行，2026-12-03）

### 1. STA 模式也能网页上传（用户 2026-12-03 13:56 确认）

以前只有进 AP 上传模式（V3s-AP 热点）才能打开网页上传页：`wallpaper_server` 只在 AP 切换的 MS_AP_SERVICES 第 3 步才启动，退出 AP 时还会被 kill 掉，STA 连上 WiFi 后它根本没在跑。本版改动：`ui_poll.c` 的 `g_wifi_ok` 0→1 跃变处（v2.5 NTP 自动同步的同一位置），NTP 触发之后调新增的 `mode_sm_ensure_wallpaper_server()`（`src/mode_sm.c`）：先 `pidof` 查 server 在不在跑，不在才用 AP 切换完全相同的命令起它（`mkdir -p /data /www; wallpaper_server --root /www --port 8080 & sleep 1`），验活后记一行日志（`sta: wallpaper_server started, alive=1`，失败记 `alive=0`）。

- 只在跃变时触发一次：已在跑就不重复起；离线（无跃变）绝不起；每 tick 不调。
- AP 流程一律不动：进 AP 仍先 kill 再起；出 AP 回 STA 后靠下一次 0→1 跃变重新起。
- server 本身不用改：它绑 `INADDR_ANY`（`web_src/wallpaper_server.c:976`），监听所有网卡，STA 下热点分配的 IP 一样能接；上传采纳（`wp_upload_watch_tick`）不分模式；页面用相对路径（`/status`、`/upload`），换 IP 照常打开，不需要 captive portal，手机直接输地址就行。

### 2. 壁纸屏 IP 提示行

壁纸设置屏新增一行 `g_wp_ip_label`（`src/ui_wp.c`），内容取自现成的 `wp_ap_url()`（`wallpaper.c:1172`，getifaddrs 实时读 wlan0 的 IPv4，不写死）：

- 有 IP：`本机 IP：<ip>`（第一行）+ `访问 http://<ip>:8080 上传壁纸`（第二行）
- 无 IP：`未联网，无 IP`

两行是故意的：完整 URL 放 360px 宽的一行里会在地址中间断开，所以 IP 和 URL 各占一行。位置在状态行（y=180）与左侧列表之间：IP 行 y=224，列表相应下移至 (20,268) 360×146（原 (20,224) 360×190），状态行 / IP 行 / 列表三者不重叠（状态行换两行时底边正好到 224，IP 行顶边 224；列表底边 414，底部提示行 y=428 不动；预览框 x≥420，IP 行宽 360 不碰它）。刷新时机：`ui_poll` 每 tick（与“手动连接”同 tick）+ `wp_show_mode()`（模式切换后立即变）；文本不变时不重写（与 v2.0.3 状态行同款防刷逻辑）。字体 FONT_CJK（16px），颜色与状态行同色 0x00ff88。

### 3. 字库审计

新字符串只引入一个新字“访”：`test/audit_font16.py`——16px 缺 **0**（556 个 UI 字符全过，v2.12.1 的 555 + 访；`test/ui_chars_audit.h` 已同步到 556）；28px 缺 163（v2.12.1 基线 162 + 访——访只在 16px 的 IP 行里出现，28px 的全局检查本来就是过近似的，见 v2.11 README 第 6 点）。

### 4. 宿主机测试（新增 `test/test_sta_upload.c`，已在 `test/run_asan.sh` 登记）

26 项，全部内容：(a) 离线时不起 server、无 sta 日志；(b) 0→1 跃变且 server 未在跑时恰好起一次，日志有 `sta: wallpaper_server started, alive=1`；(c) 在线后继续 tick 不重复起，已在跑时直接调 ensure 返回 1 且不发启动命令；(d) 启动失败（server 始终不 alive）时 ensure 返回 0、日志 `alive=0`、恰好一次启动尝试；(e) 模拟 AP 退出 kill 后，下一次 0→1 跃变重新起；(f) IP 行：无地址显示“未联网，无 IP”，fake getifaddrs 给 wlan0 配 172.20.10.5 后显示本机 IP 与 `http://172.20.10.5:8080`；(g) ui_poll tick 路径：进壁纸屏后改 fake 地址，一个 tick 即跟变；(h) 几何：状态行底 ≤ IP 行顶 ≤ IP 行底 ≤ 列表顶、列表底 ≤ 428、列表确在 (20,268) 360×146、IP 行确在 y=224，状态行换两行后仍不重叠。fake shell 经 `mode_sm_set_shell` 注入（test_mode_sm.c 同款），fake getifaddrs 只拦截 `wp_ap_url` 的调用（全树只有这一处用它）。

全套 `test/run_asan.sh`：**1537 PASS，0 FAIL**（v2.12.1 日志 1506 + 本版新增 26；另有 5 项是 v2.12.1 树里已有的网页 pan/zoom 检查——那次日志是 12-02 14:34 生成的，pan/zoom 修复当晚 23:36 才进树，所以旧日志没计入，本次一起计入；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v213_asan_full.log`）。

### 5. iPhone 热点说明（先实测）

iPhone 个人热点是否允许两个客户端互访，说法不一：有人实测能 ping 通、设备间能直连，也有人说 iOS 默认开了网络隔离、设备间互相看不到。先用 iPhone 热点测（板测第 2 条）；若手机打不开 V3s 的 IP，改用 ChinaNet 这类普通路由器再测一次（一般没开客户端隔离）。

## v2.13 板上核对清单（新增）

1. 设备屏版本号显示 **v2.13**；连手机热点，串口见 NTP 成功 + `sta: wallpaper_server started, alive=1`。
2. 手机浏览器开 `http://<STA IP>:8080`，上传页能打开；上传一张图，屏幕换壁纸。
3. 壁纸屏 IP 行显示 STA 的 IP 与 `http://<ip>:8080`；断开 WiFi 后变“未联网，无 IP”。
4. 进一次 AP 上传模式再退出：IP 行变 192.168.10.1，手机连 V3s-AP 仍能上传（回归）。
5. 若 iPhone 热点下手机打不开 V3s 的 IP，改 ChinaNet 路由器再测一次（隔离问题）。
6. 安装：**只换 `v3s_clock_ui`**（→ `/usr/bin/`，重启应用）。`wallpaper_server` / `index.html` / 预置图与 v2.12.1 一字不差，不用换。

## v2.12.1 修复（益智游戏格线缺失，2026-12-02）

### 1. 板上现象（v2.12 装机后用户截图 2026-12-02 21:51）
- 五子棋：只有棋盘外框、星位点、棋子，15×15 的格线一条都没有。
- 数独：数字都在，但细的单元格线和粗的 3×3 宫线一条都没有，只剩最外面的框。

### 2. 根因（三个，都在宿主机上复现确认过，不是猜的）
- **主因——`lv_line` 悬空指针。** LVGL 8.3 的 `lv_line_set_points()` 只存指针、不拷贝点数组（`lvgl/src/widgets/lv_line.c`：`line->point_array = points`；画线时 `DRAW_MAIN` 才读 `point_array[i]`）。v2.12 的 `gm_build_board()` / `sd_build_board()` 传的是栈上局部数组 `pts[2]`：30 条五子棋线共用同一个、4 条数独宫线共用同一个；函数返回后栈被复用，画线时读到的全是垃圾坐标，线画到屏外 / 退化成零长线。星位点、棋子、边框、数字都把几何存在对象自己身上，所以不受影响——这正是“线全没了、别的都正常”的原因。`lv_line` 本身没坏，错在传了个活不过函数返回的数组。
- **数独细线——根本没画线。** 细格线是拿每个格子按钮的边框冒充的，但边框颜色设成了和格子底色一样的 `0x1a2733`——等于没画，和 `lv_line` 无关。
- **五子棋第 15 条横线——被棋盘容器裁掉。** LVGL 子对象相对父容器的**内容区原点**定位（父坐标 + 内边距 + 边框宽）；棋盘边框 2px，所以格线实际落在 (26,58) 原点（名义 (24,56)，已用帧缓冲扫描实测确认：竖线在 x=26+i*30、横线在 y=58+r*30）。第 15 条横线在 y=478，超出了 428 高的容器底边（475），被裁掉——只剩 14 条横线。星位点、棋子也都在 (26,58) 原点上，三者互相一致；点按吸附半径 15px，2px 偏移不影响落子。

### 3. 修复（只改 `src/ui_games.c` + 版本号，最小 diff）
- 每条线独占一个静态常驻点数组（`gm_line_pts[30][2]`、`sd_box_pts[4][2]`），`lv_line` 的画法、颜色、线宽、创建顺序全不变。
- 数独细线边框色改 `0x4a5d75`（新建 `SD_CELL_LINE`；与底色 `0x1a2733`、白字、灰色给定字都分得清），创建处与 `sd_repaint()` 里非选中格两处都改；选中格的 `0x00d4ff`/2px 强调边框不变。
- 棋盘容器高 428→432：底边到 479，底边框（478–479）正好落在最后一根横线上（同色），15 条横线全可见。
- 不动的部分：游戏逻辑、存档格式、菜单、toast、难度/AI、提示/悔棋、星位点、棋子、数字。

### 4. 像素级测试（新增 `test/test_games_grid.c`，已在 `test/run_asan.sh` 登记）
- 旧测试只查对象在不在、按钮能不能点，没有一项查像素，所以 v2.12 的 1496 PASS 漏掉了这个问题。新测试不用 dummy flush：flush 回调把每次刷出的区域真的写进一块 800×480 帧缓冲，然后采样断言：五子棋竖线/横线 `0x8a7a5a`（各 10 点）、星位点中心 (236,268)、棋盘顶边框、格子正中阴性对照（应是底色 `0x1f1a14`）；数独细线 `0x4a5d75`（竖/横各 6 点）、粗宫线 `0x8a97a8`（竖/横各 6 点，x=156/288、y=188/320）、格子内阴性对照（应是底色 `0x1a2733`）。采样点都离星位点、数字字形 10px 以上。
- 验收：本测试在 **v2.12 代码上 6 FAIL**（先在未改的 v2.12 树上跑过：五子棋竖/横线、数独细线竖/横、粗宫线竖/横全 FAIL，采样像素全是底色——与板上截图一致；星位点、边框、两个阴性对照 PASS），在 **v2.12.1 上 10 PASS**。
- 全套 `test/run_asan.sh`：**1506 PASS，0 FAIL**（v2.12 基线 1496 + 新增 10；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v2121_asan_full.log`）。

### 5. 已知限制（不是本版引入的，原版布局就这样）
- 30px 格 + 顶栏在 480 高屏上放不下：底行棋子中心在 y=478，棋子（26px）底部会被棋盘边框裁去约 12px；右列棋子右部约裁 8px。落子判定与点按吸附（15px）不受影响，棋子中心仍在格点上；要根治得改格距或顶栏高度，不在本版做。

## v2.12.1 板上核对清单（新增）
1. 设备屏版本号显示 **v2.12.1**。
2. 五子棋：15×15 格线全可见（横竖各 15 条，含最底下一条），星位点、棋子正常；点棋盘落子、悔棋、重开、保存→断电→载入都正常。
3. 数独：细格线与粗 3×3 宫线都可见，选中格仍是青色强调框；换难度、提示、保存→断电→载入都正常。
4. 回归：其它屏（AI 对话、天气、壁纸、网络）与 toast、竖屏都不变；网络切换仍按 v2.0.3 回退（本版没动）。
5. 安装：**只换 `v3s_clock_ui`**（→ `/usr/bin/`，重启应用）。`wallpaper_server` / `index.html` / 预置图与 v2.12 一字不差，不用换。

## v2.12 新增（益智游戏：五子棋 + 数独，2026-12-02）

### 1. 菜单第 10 项“益智游戏”（用户 2026-12-02 20:01 确认）
- 顺序：网络设置、壁纸设置、系统说明、Nes游戏、设备详情、时间设置、AI 对话、天气、**益智游戏**、返回首页。圆环 10 项，间距 40°→**36°**，R=175、卡片 100×52、中心圆盘 160×90 不变；相邻卡片中心约 108px，卡片宽 100px，仍有 8px 间隙、不重叠。
- 初始旋转 **+54°**：第 6 项 AI 对话（6×36+54 = 270°）仍正好在顶部，初始选中仍是 AI 对话；点“益智游戏”卡片进选择屏（两个大卡片：五子棋 / 数独），再点卡片进各自的棋盘屏。三个游戏屏都固定横屏 800×480（AI 对话/天气先例），竖屏下也不转；toast 已挂到三个屏上（顶部 48px 下滑可开）。

### 2. 五子棋（`src/games.{h,c}` 规则 + `src/ui_games.{h,c}` 界面）
- 棋盘 15×15，左区格点原点 (24,56)、30px 一格、吸附半径 15px（点在格点附近即落子）；黑先。点已占的点拒绝；横/竖/斜/反斜四向五连判胜，满盘无五连判和；胜/和后不再落子，状态行显示“黑方胜！”“白方胜！”或“和棋！”。
- 单人/双人：模式下拉（单人/双人）+ 难度下拉（简单/中等/困难）+ 先后手下拉（执黑先行/执白后行）+ “开始对局”按钮。单人执白后行时电脑先在天元 (7,7) 落子；双人时两人轮流点。
- AI 是同一套打分函数 + 强度旋钮，三档确实能分开（宿主机测试逐档验证，见第 5 点）：简单 = 有五连就取、对手四连就堵、其余在打分前 3 名里随机挑；中等 = 有五连就取、对手四连就堵、其余取打分最高；困难 = 先判即胜/必堵，再对打分前 10 名做 2 层 alpha-beta 搜索（对手每步只看前 8 个候选）。打分：五连 1,000,000、活四 100,000、四连 10,000、活三 5,000、三连 500、活二 500、二连 100、中心加分。
- 悔棋：双人撤 1 手，单人撤一整轮（人 + 电脑）；重开按当前模式/难度/先后手重开一局。保存进度写 `/data/games/gomoku_save.json`（棋盘 15×15、轮到谁、模式/难度/先后手、上一步位置）；载入进度恢复全部状态；无存档时“载入进度”按钮置灰（进屏时 + 保存后刷新）。

### 3. 数独（同上两个文件）
- 9×9 棋盘，左区原点 (24,56)、44px 一格、3×3 宫线加粗（x=156/288、y=188/320 处 3px 白线）。首次进屏才生成题目（回溯法随机满盘 → 按难度挖洞，每挖一格验证解唯一，上限 2 个解），不占开机时间。
- 难度下拉（简单/中等/困难）切换立即换新题：提示数目标 40/32/26（实测生成值落在 ±4 内：简单 40、中等 32、困难 26，均唯一解）。点格子选中（已给数字锁定、点不动），按 1–9 数字键填入，擦除清空；同行/列/宫里出现相同数字标红冲突（填入时即标，擦除后恢复）；提示按钮按解填一个空格子（不限次数，永远填解里的正确值）；全部填满且无冲突判胜（状态行“完成！”）。
- 换难度立即换题（不保留当前进度）；“新题目”同难度换一题；保存进度写 `/data/games/sudoku_save.json`（原题 81 格、已填 81 格、解 81 格、难度）；载入进度恢复；无存档时“载入进度”置灰。

### 4. 字库（28px 补 5 个字，16px 零缺口）
- 选择屏卡片名“五子棋 / 数独”和菜单中心圆盘“益智游戏”用 28px：新补 **益 U+76CA（id 436）、智 U+667A（id 437）、棋 U+68CB（id 438）、数 U+6570（id 439）、独 U+72EC（id 440）**，做法和 v2.6 说 / v2.7 话 / v2.8 · / v2.11 天/气完全一样（Noto Sans CJK SC 28px 渲染 → 4-bit 量化 → RLE 编码；单字 cmap 放在 sparse cmap 前面——sparse 的范围盖住了这五个码点，放后面就永远匹配不到；`cmap_num` 7→12；kern 映射各补 5 个 0；五个字 `adv_w` 都是 448）。游/戏/五/子 28px 已有。
- 审计：`test/audit_font16.py`——16px 缺 **0**（555 个 UI 字符全过，v2.11 的 537 + 本版新增 18 个游戏字；`test/ui_chars_audit.h` 已同步到 555）；28px 缺 162（v2.11 基线 150 + 本版新增的 17 个只在 16px 渲染的游戏字 − 新补的 5 个；28px 全局检查本来就是过近似的，项目只强制 16px 门 + 28px 定向检查，见 v2.11 README 第 6 点）。
- 生成器 `test/gen_games_glyphs.py`（含 Python 解码器自检 + 五个 golden 文件 `test/games_glyph_{76CA,667A,68CB,6570,72EC}_golden.txt`，宿主机测试用真实 LVGL 解码器逐像素核对；打补丁的脚本 `test/patch_games_glyphs.py`）。

### 5. 版本号 v2.12 + 宿主机测试
`APP_VERSION` → `"v2.12"`，设备屏显示。`src/mode_sm.c`、`src/wifi.c`、`src/net.c`、`src/wallpaper.c`、`src/chat.c`、`src/weather.c` 与 v2.11.1 的 md5 完全一致（本版没动它们）；两张预置壁纸与 `index.html` 与 v2.11.1 zip 里的文件一字不差。**`wallpaper_server` 例外（见下）：本版随包发出的是 `web_src/` 源码重编的正确版（sha256 `c1434757…0a12b9`，含 `/apikey` + `/weatherkey`），不要拿 v2.11.1 zip 里的那个。**
`test/run_asan.sh` 全套 **1496 PASS，0 FAIL**（v2.11.1 基线 1335 + 新增 161：`test_games.c` 140 项——菜单（10 卡片、36° 间距、初始顶部 AI 对话、点“益智游戏”进选择屏、两个卡片、返回菜单在右下角 (662,434)）、字体（益智游戏/五子棋/数独 28px 全有、五个新字 golden 逐像素核对）、五子棋规则（落子/占点拒绝/四向五连胜/和棋/双人悔棋 1 手/单人悔棋一轮/保存载入往返）、五子棋 AI（三档都取即胜五连、三档都堵对手四连、白后手电脑天元开局、困难搜索把活三延成活四且棋盘完好）、五子棋界面（点棋盘落子 + 电脑应招、占点拒绝、悔棋、模式下拉 + 开始对局切双人、保存/载入按钮往返）、数独规则（三档提示数在范围内且解唯一、已给格锁定、填入/擦除、行冲突标红、提示填解值、填满判胜、新题不同、保存载入往返）、数独界面（点格 + 数字键填入、擦除、提示、难度下拉切换换题且提示数进困难区间）；`test_ring.c`（10 卡片、36° 间距、拖 270→234°、中心“益智游戏”逐项核对）、`test_chat_menu.c`（10 卡片、角度 `i*36+54`）、`test_font_menu.c`（10 个菜单名）、`test_toast_screens.c`（三个游戏屏都加进 toast 屏：顶部下滑开 toast、点返回菜单回菜单且不开 toast）；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v212_asan_full.log`）。
**测试抓到的真问题（已修，都在 shipped 的二进制里）**：(a) 模式枚举颠倒——`games.h` 里 `GM_MODE_TWO=0 / GM_MODE_SINGLE=1`，而模式下拉框是“单人=0、双人=1”，选“双人”实际进的是单人（电脑会应招），选“单人”实际是双人；已把枚举换成 `GM_MODE_SINGLE=0 / GM_MODE_TWO=1`（全部引用都走宏名，`games.c` / `ui_games.c` 不用改；v2.12 未发布、无旧存档兼容问题）。(b) 测试的数字键查找器撞上了给定格——数独界面测试里 `find_btn_on("5")` 先命中了一个显示 5 的给定格（格子比数字键先创建），点下去什么都没发生；测试改按坐标找数字键（数字 5 在 (534,214)），app 代码没动。(c) toast 在两个棋盘屏上打不开——顶部下滑到 y=70 时指针进入了棋盘容器/数独格子，它们可点击但没有 `EVENT_BUBBLE`，后续 PRESSING 事件到不了挂在屏幕上的 toast 处理器；已给五子棋棋盘容器和 81 个数独格子加 `EVENT_BUBBLE`（v2.2 的同款修法），`test_toast_screens` 首轮 2 FAIL、修复后重跑 0 FAIL。
**v2.11.1 zip 的遗留问题（本版顺带修复）**：核对交付物时发现 v2.11.1 zip 里的 `wallpaper_server`（sha256 `03a0247c…ceb7`）是 v2.3 时代的旧版，只有 `/status` + `/orient`，**没有 `/apikey` 和 `/weatherkey`**——网页上保存对话 Key / 天气 Key 用的正是这两个接口。v2.11 zip 里的 server 是对的（`c1434757…0a12b9`），v2.11.1 打包时混进了旧版（v2.11.1 README 说“只换 `v3s_clock_ui`”，按此操作的用户不受影响——板上的 server 仍是 v2.11 的正确版；只有按 zip 全量替换 server 的用户会中招）。v2.12 zip 里的 server 是 `web_src/wallpaper_server.c`（与 v2.11.1 源码 md5 一致）用 8.3 工具链重编的正确版，sha256 `c1434757…0a12b9`，与 v2.11 zip 里的完全一致；**这次请把 server 一起换掉**（→ `/usr/bin/`，与 v3s_clock_ui 同目录）。

## v2.12 板上核对清单（新增）
1. 设备屏版本号显示 **v2.12**。
2. 菜单有 10 项，“益智游戏”在“天气”和“返回首页”之间；圆环拖动、点卡片、中心圆盘选中都正常（第 6 项 AI 对话仍在顶部）。
3. 点“益智游戏”进选择屏：两个大卡片“五子棋”“数独”，点卡片进对应棋盘屏；三个屏的返回菜单都在右下角。
4. 五子棋：单人简单/中等/困难各下一局（难度切换后点“开始对局”生效），执黑先行和执白后行都试（执白时电脑先落天元）；点棋盘落子、悔棋、重开、保存进度后关机再开、载入进度恢复；双人模式两人轮流落子、电脑不应招；五连判胜、满盘判和。
5. 数独：三个难度各一题（提示数简单多、困难少），点格填数字、擦除、提示填一个正确数字、同行重复数字标红、填满判胜；换难度立即换题；保存进度后关机再开、载入进度恢复。
6. 回归：其它屏（AI 对话、天气、壁纸、网络）与 toast、竖屏都不变；网络切换仍按 v2.0.3 回退（本版没动）。
7. **这次请把 `wallpaper_server` 也一起换掉**（→ `/usr/bin/`，不要只换 `v3s_clock_ui`）：v2.11.1 zip 里的 server 是 v2.3 旧版，网页上保存对话 Key / 天气 Key 会失败；本包里的 server 是正确的（含 `/apikey` + `/weatherkey`）。换完后在网页上分别保存一次对话 Key 和天气 Key，状态行应显示“已保存（板上有 Key）”。

## v2.11 新增（和风天气屏，2026-12-02）

### 1. 菜单第 9 项“天气”（用户 2026-12-02 15:00 确认）
- 顺序：网络设置、壁纸设置、系统说明、Nes游戏、设备详情、时间设置、AI 对话、**天气**、返回首页。圆环 9 项，间距 45°→**40°**，R=175、卡片 100×52、中心圆盘 160×90 不变；相邻卡片中心约 120px，不重叠。
- 初始旋转 **+30°**：第 6 项 AI 对话（6×40+30 = 270°）仍正好在顶部，初始选中仍是 AI 对话；点“天气”卡片进天气屏（独立屏，像 AI 对话一样固定横屏 800×480，竖屏下也不转）。

### 2. 天气屏（`src/ui_weather.{h,c}` + `src/weather.{h,c}`，新文件）
- 布局（内容到 y=418）：省份下拉 (60,56) 150×40、城市下拉 (270,56) 150×40、刷新按钮 (432,56) 100×40；当前温度大字 (12,100) 28px + 天气状况 (150,108) 16px + 体感/风向/湿度 (300,112) + 更新时间右对齐 (620,112)；24 小时气温折线 (12,170) 378×120、7 日最高/最低双折线 (410,170) 378×120、24 小时降水量柱状图 (12,320) 776×70；状态行 (12,398)。返回菜单仍在右下角 **(662,434)**。
- 状况文字用 16px 字体（`FONT_CJK`）：状况是接口返回的任意文本（多云/小雨/雷阵雨/冻雨……），28px 字库是精选子集、没见过的状况会显示空白；只有固定的温度数字 + °C 用 28px。降水量存的是 0.1mm 整数（0.5mm→5），因为 `lv_chart` 的点只能是整数；气温 Y 轴按数据 ±2° 自适应。
- 数据：每次刷新 = 3 个 GET（`https://<专属 Host>/v7/weather/now|24h|7d?location=<id>&key=<key>`），复用 v2.7 的 8.3 curl 栈（OpenSSL 3.4.0 + c-ares），worker 线程 + `lv_async_call` 回主线程（v2.7 对话模式）。JSON 用 vendored jsmn 单头文件（`src/jsmn.h`，MIT；实现只在一个 `src/jsmn_impl.c` 里编译）。无 Key 时本地拒绝、不跑 curl（v2.7/v2.8 教训）。Key 不进固件：网页填（见第 5 点）或手写 `/data/weather.conf`；每次刷新前重读配置，换 Key 不用重启。配额用完（code 402）直接显示在状态行。

### 3. 城市可切换（换省/换市都立即查一次）
- 省份下拉 34 个省（直辖市/自治区/特别行政区都在内）；城市下拉按省重建，每省省会 + 2–4 个主要城市，共 **96 个城市**，Location ID 逐个用和风 `lookup` 接口实测过（`src/wx_cities.h`），没验过的城市不进表。注意 4 个名字以接口为准：喀什 = 喀什市 101130913（喀什地区 101130901 是地级行政区）、台北 = 臺北 101340101、台中 = 臺中 101340401、澳门 = 澳門 101330101。
- 换省：城市下拉重建、自动选省会（第 0 项）、保存配置、立即查一次；换市：保存 `location_id`、立即查一次；图表 + toast 天气行一起更新。默认福建/福州（101230101）。
- 刷新时机：进屏时（无数据、或数据比自动间隔旧）、每 **30 分钟**在线自动（`auto_min` 默认 30，`/data/weather.conf` 可改，0 = 关）、点“刷新”按钮。成功后写缓存 `/data/weather/cache.json`；离线/启动时先读缓存，标“离线，显示上次更新 HH:MM”。
- **测试抓到的两个真问题（已修，都在 shipped 的二进制里）**：(a) 缓存从来没写进去——worker 只置了 `r->ok = 1`，没置 `r->data.valid = 1`，而 `wx_cache_save()` 一开头就因 `!d->valid` 直接返回；离线缓存是摆设；(b) 缓存里的温度/体感/湿度读出来全是 0——`wx_cache_save` 用 `%d` 写裸数字（`"temp":28`），而 `js_get_int`/`js_get_double` 委托给只认 `JSMN_STRING` 的 `js_get_str`，裸数字直接失败；现在两个函数同时接受字符串（接口形状 `"28"`）和裸数字（缓存形状 `28`），数组本来就直接读 token 文本、不受影响。

### 4. toast 也显示天气
- toast 的网络行（原来是“已连接 `<ssid>`”）在有天气数据时追加一段：“已连接 `<ssid>` · 福州 28°C 多云”；没数据时什么都不加。每次刷新成功后更新，进 toast 时读当前值。面板仍是 96px，不加新行。

### 5. 网页填天气 Key（`www/index.html` + `web_src/wallpaper_server.c`）
- 网页新增“天气 Key（和风天气）”卡片：密码型输入框 + 保存（Key 来自 dev.qweather.com 控制台），保存后输入框清空、状态行只显示“已保存（板上有 Key）/未设置”，Key 从不回显、不记日志。
- 服务端新增 `POST /weatherkey`（空 Key 或超 256 字符 → 400；原子 tmp+rename 写 `/data/weather.conf`，其它行原样保留）和 `GET /status` 里的 `"has_weatherkey"` 布尔值（v2.6 `/apikey` 的同款做法）。**打包注意**：本版 `wallpaper_server` 和 `index.html` 都变了；树根的 `wallpaper_server` 仍是陈旧的 v2.4 二进制，打包必须用 `web_src/` 编出来的；树根 `www/index.html` 才是当前版。
- 本版不做：拼音打字搜城市（下拉切换已满足“城市可切换”，打字搜是后续；GeoAPI 城市搜索接口是 `/geo/v2/city/lookup`，裸 `/v2/city/lookup` 会 404）。

### 6. 字库（28px 补 3 个字，16px 零缺口）
- 菜单中心圆盘“天气”和大温度“28°C”用 28px：新补 **天 U+5929（id 433）、气 U+6C14（id 434）、° U+00B0（id 435）**，做法和 v2.6 说 / v2.7 话 / v2.8 · 完全一样（Noto Sans CJK SC 28px 渲染 → 4-bit 量化 → RLE 编码；单字 cmap 放在“话”后面、sparse cmap 前面——sparse 的范围盖住了这三个码点，放后面就永远匹配不到；`cmap_num` 4→7；kern 映射各补 3 个 0）。° 的 `adv_w` 是 166（10.36px），不是 448。
- 审计：`test/audit_font16.py`——16px 缺 **0**（537 个 UI 字符全过，含 96 个城市名）；28px 缺 150（v2.10 基线 124 + 本版新增的 26 个只在 16px 渲染的天气/城市字 − 新补的 3 个；28px 全局检查本来就是过近似的，项目只强制 16px 门 + 28px 定向检查）。城市名只在 16px 下拉里出现，`audit_font16.py` 里有 `FONT16_ONLY = {"wx_cities.h"}` 豁免，28px 不查它们。
- 生成器 `test/gen_weather_glyphs.py`（含 Python 解码器自检 + 三个 golden 文件 `test/tian_golden.txt` / `test/qi_golden.txt` / `test/deg_golden.txt`，宿主机测试用真实 LVGL 解码器逐像素核对）。

### 7. 版本号 v2.11 + 宿主机测试
`APP_VERSION` → `"v2.11"`，设备屏显示。`src/mode_sm.c`、`src/wifi.c`、`src/net.c`、`src/wallpaper.c` 与 v2.10 的 md5 完全一致（本版没动它们）；两张预置壁纸与 v2.10 的文件一字不差（只换了 `v3s_clock_ui` + `wallpaper_server` + `index.html` + README）。
`test/run_asan.sh` 全套 **1258 PASS，0 FAIL**（v2.10 基线 1139 + 新增：`test_weather.c` 三种模式——nokey（无 Key 不刷新、状态提示）、mock（mock 和风服务器：进屏恰好 3 个 GET、图表点位逐项核对、换省/换市/手动刷新各 +3 GET、30 分钟自动刷新、缓存写盘、配置保存、`°` 解码器核对）、offline（预置缓存 + 断网：显示缓存 25°C、标“离线，显示上次更新 11:00”、不刷新）；`test_ring.c`（9 卡片、40° 间距、拖 270→230°、中心“天气”）、`test_chat_menu.c`（9 卡片、角度 `i*40+30`）、`test_font_menu.c`（9 个菜单名 + 天/气 golden）、`test_toast.c`（网络行追加“· 福州 25°C 多云”）、`test_page.js`（POST /weatherkey 全流程）；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v211_asan_full.log`）。**测试抓到的其它问题（已修）**：mock 服务器一开始用 `json.dumps` 默认的 `\uXXXX` 转义出中文，app 的 jsmn 不解转义、标签上会显示字面 `\u591a\u4e91`——mock 改成 `ensure_ascii=False`（和真实接口一样的原始 UTF-8）；7 日图的 max/min 系列在测试里读反了——`lv_chart_add_series` 是插链表头，后加的 min 系列在前，测试按 min=0、max=1 读（app 自己拿的是建系列时返回的指针，不受影响）；`test_font_menu.c` 里 `adv_w` 的单位搞错过——`lv_font_get_glyph_dsc` 返回的是像素（raw+8)>>4，天/气应断言 28 不是 448，° 是 10 不是 166；ASan 主二进制链接一度失败——`test/run_asan.sh` 的 ASan 循环是显式文件列表，`src/weather.c` + `src/jsmn_impl.c` 不在 `src/ui_*.c` 里，要显式加上（Makefile 是 `$(wildcard src/*.c)`，ARM 构建不受影响）。
**已知限制（不是 bug）**：拼音打字搜城市不在本版；`auto_min=0` 时进屏仍会在数据超过 1 小时后刷新一次（`ui_weather_on_enter` 的兜底）；城市下拉只含 96 个主要城市，不在表里的城市要改 `/data/weather.conf` 的 `location_id` 手动加（下次启动按配置显示，但下拉里没有它）。

## v2.11 板上核对清单（新增）
1. 设备屏版本号显示 **v2.11**。
2. 菜单有 9 项，“天气”在“AI 对话”和“返回首页”之间；圆环拖动、点卡片、中心圆盘选中都正常。
3. 网页上填天气 Key（和风天气控制台申请的 Key）保存后，进“天气”屏：显示福州实时温度/状况/体感/风向/湿度，24 小时气温曲线、7 日最高/最低两条线、24 小时降水量柱状图都有数据；状态行显示“更新于 HH:MM · 每30分钟自动更新”。
4. 换省（例如广东省）：城市下拉变成广州/深圳/佛山/东莞/珠海，自动选中广州，图表立刻变成广州的数据；再换市到深圳，图表立刻变成深圳的数据。
5. 下拉 toast 看网络行：带“· 福州 28°C 多云”（温度随当前城市变）。
6. 断网（或关热点）再进天气屏：显示上次缓存的数据，状态行是“离线，显示上次更新 HH:MM”，不报错。
7. 30 分钟后（或等够间隔）：自动刷新一次（状态行时间变新）；点“刷新”按钮立即刷新一次。
8. 回归：其它屏的返回菜单仍在右下角（天气屏自己也是）；AI 对话屏、拼音输入法、toast 下拉、竖屏行为都不变；网络切换仍按 v2.0.3 回退（本版没动）。

## v2.11.1 新增（修和风天气 gzip 解析失败，2026-12-02）

### 根因（已实测，不是猜测）
- 用户 2026-12-02 16:48 报天气屏“实时天气解析失败”，16:50 确认是和风天气、不是硅基流动。
- 和风天气的边缘节点**无条件返回 gzip**：本机 curl 实测，不带 Accept-Encoding 返回 `content-encoding: gzip`；显式带 `Accept-Encoding: identity` 照样返回 `content-encoding: gzip`。客户端靠请求头躲不掉压缩。
- `src/weather.c` 的 `wx_http_get` 不设 `CURLOPT_ACCEPT_ENCODING`、也不解压，拿到 gzip 二进制直接喂 jsmn → `jsmn_parse` 失败 → `wx_parse_now` 返回 -1 → 屏上“实时天气解析失败”。网络、DNS、TLS、Key 都没问题（Key 错会走 HTTP 401 分支，文案是另一句）。
- 为什么宿主机测试没抓到：mock 服务器返回的是明文 JSON，gzip 路径从没被测过（v2.11 的 1258 PASS 一个没抓到）。教训：联网功能的 mock 必须按真实响应的线上传输格式来（gzip、HTTP 状态、错误体），mock 只返明文 JSON 会漏掉整条解压路径；交付前必须拿真实接口的响应头/体逐项核对 mock 的保真度。
- 为什么 `CURLOPT_ACCEPT_ENCODING` 救不了：v2.7 的静态 libcurl 编译时**没带 zlib**（prefix 里无 libz，libcurl.a 里无 zlib/inflate 引用），libcurl 自己解不了压。

### 修法（只动天气，chat.c 不动）
- 用 8.3 工具链编了一份 **zlib 1.3.1** 静态库（源码 GitHub madler/zlib v1.3.1 tag，sha256 `17e88863f3600672ab49182f217281b6fc4d3c762bde361935e436a95214d05c`，`zlib.h` 里 `ZLIB_VERSION "1.3.1"`；zlib.net 的 tarball 当时 404，改走 GitHub），prefix `~/workspace/build/v2_11_1_zlib/`（`lib/libz.a` + `include/`），构建脚本 + 日志 `~/workspace/build/v2_11_1_zlib_build.sh` / `~/workspace/build/v2_11_1_zlib_build.log`。Makefile ARM 与 host 构建都链 `-lz`（ARM 链 prefix 的 libz.a，host 用系统 zlib）。
- `wx_http_get` 里 `curl_easy_perform` 成功、HTTP 200 之后：先看响应头两字节是否为 gzip 魔数 `1f 8b`，是则用 zlib `inflateInit2(47)`（自动识别 gzip/zlib 包）解压到新缓冲（上限同 WX_RESP_CAP 256KB），再交给 jsmn；解压失败走独立报错文案“**天气数据解压失败**”，不复用“解析失败”。不是 gzip 的明文响应保持原样。now/24h/7d 三路共用 `wx_http_get`，一次修全覆盖。
- **待查（不在本版）**：SiliconFlow（AI 对话）是否同样无条件 gzip 未验证，用户已确认本次故障不是硅基流动，所以 chat.c 没动；等对话屏板上实测有 Key 的真请求时再看，若同样 gzip 再按同款修法补。

### 宿主机测试（新增）
- mock 服务器加两种模式：`WX_MOCK_GZIP=1`（三路返回真实 gzip 压缩的 JSON，`Content-Encoding: gzip`）与 `WX_MOCK_CORRUPT=1`（now 路返回 gzip 魔数 + 垃圾字节）。
- gzip 轮：整套 mock 流程重跑一遍（进屏 3 GET、图表点位、换省/换市/手动刷新/30 分钟自动刷新、缓存写盘、配置保存），数值与明文 mock 一致，请求计数仍是福州 3 / 广州 3 / 深圳 9。
- corrupt 轮：新模式 `corrupt`，刷新干净失败（无数据、状态行“更新失败：天气数据解压失败”、worker 正常返回），不闪退、不卡死。
- 明文 mock 回归仍过；全套 **1335 PASS，0 FAIL**（v2.11 基线 1258 + 本版新增 77：gzip 轮 65 项、corrupt 轮 12 项；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v211_1_asan_full.log`，`run_asan.sh` 退出码 0，末尾 `ALL HOST TESTS PASSED`）。
- `test/run_asan.sh` 里所有 host 链接都经 `$CURL_LIB` 挂 `-lz`（`src/*.c` 都含 weather.c，不加会 undefined reference 到 inflate）。

## v2.11.1 板上核对清单（新增）
1. 设备屏版本号显示 **v2.11.1**。
2. 进“天气”屏：福州实时温度/状况/体感/风向/湿度，24 小时气温曲线、7 日最高/最低两条线、24 小时降水量柱状图都有数据；状态行“更新于 HH:MM · 每30分钟自动更新”。
3. 断网再进天气屏：显示上次缓存，状态行“离线，显示上次更新 HH:MM”，不报错。
4. 回归：其它屏与 AI 对话屏不变；网络切换仍按 v2.0.3 回退（本版没动）。

## v2.10 新增（AI 对话键盘加高 + 三按钮对齐 + 历史滚动修复，2026-12-02）

### 1. 键盘加高到 160（用户 2026-12-02 13:36 板上截屏反馈：输入法太小）
- 键盘 `800×160`，贴底 y=320..480。按键实测 **约 35px 高**（内容高 152、行间距 4，(152−3×4)/4 = 35；v2.9 的 96 高键盘按键只有约 15px）。**注意**：160/4 = 40 只是名义值——默认主题的行间距 11px + 上下内边距约 10px，第一版只量出 26px 按键；本版把键盘的 `pad_top`/`pad_bottom`/`pad_row` 都收紧到 4，高度才真正变成按键尺寸（`src/ui_chat.c` 键盘创建处）。
- 其余控件按新布局重排（480 高）：历史区 (12,60) **508×144**（60..204）；状态行 (12,210)；输入行 y=232——输入框 (12,232) **581×44**（右沿 592，与发送左沿留 14px）、发送 (607,232) 130×44；候选栏 (12,282) 776×36（输入框实际底 279，留约 3px 缝；键盘顶 320，留约 2px 缝）。键盘打开时输入框 + 发送全程可见可点（v2.9 不变量保留）。

### 2. 三个按钮同一 x（用户同轮反馈：返回菜单/清空/发送 x 各不相同）
- 左沿全部 **x=607**、宽全部 **130**，竖着一列：返回菜单 (607,122) 130×40（不变）；**清空 (607,168) 130×40**（v2.9 是 90×36 在 (596,258)，改显式 TOP_LEFT 定位，不再用 TOP_RIGHT −114）；**发送 (607,232) 130×44**（v2.9 是 (646,298)）。

### 3. 历史区不能滚动（用户同轮反馈；根因已定位，见下）
- 现象：历史区是只读 textarea，注释写“可滚”，但板上拖动翻不动。
- 根因：v2.8 为防弹键盘给它加了 `LV_STATE_DISABLED`；LVGL 8.3 的 `lv_obj_hit_test` 对 DISABLED 控件永远返回 false（`lvgl/src/core/lv_obj_pos.c:949`），按压落到 scr_chat（不可滚）上，所以拖动永远滚不动——不是 textarea 本身不能滚。
- 修法：去掉 DISABLED；改用 `lv_obj_clear_flag(ta_hist, LV_OBJ_FLAG_CLICK_FOCUSABLE)` 让它永不抢焦点，`lv_textarea_set_cursor_click_pos(ta_hist, false)` 让点按不跳光标。核对过：键盘只在 `input_ta_cb`（只挂在 ta_input 上）里 `lv_keyboard_set_textarea(kb, ta)`，没有任何路径把键盘绑到 ta_hist——去 DISABLED 不会让点历史弹出键盘。`hist_view_rebuild()` 每次仍把光标置 LAST（新消息自动到底）；v2.8 的 FONT_CJK、配置重读、copy-before-clear 发送修复全部保留。

### 4. 版本号 v2.10 + 宿主机测试
`APP_VERSION` → `"v2.10"`，设备屏显示。`src/mode_sm.c`、`src/wifi.c`、`src/net.c`、`src/wallpaper.c` 与 v2.9 的 md5 完全一致（本版没动它们）；`wallpaper_server`、`index.html`、两张预置壁纸与 v2.9 的文件一字不差（只换了 `v3s_clock_ui` + README；**注意**：树根的 `wallpaper_server` 是陈旧的 v2.4 二进制，打包用的是 `web_src/wallpaper_server`；树根 `www/index.html` 才是当前版，`web_src/www/index.html` 是陈旧 v2.1 副本）。
`test/run_asan.sh` 全套 **1139 PASS，0 FAIL**（v2.9 基线 1127 + 12 个新检查：`test_chat_ime.c`——三按钮同 x/同宽、输入框右沿 592、键盘行高约 35px、历史区拖动上下滚动、点历史不聚焦不弹键盘、历史区未禁用；计数以日志 `^FAIL` 行数为准，不看脚本退出码；日志 `~/workspace/build/v210_asan_full.log`）。旧测试跟随 v2.10 更新：`test_chat_ime.c`（全部新坐标 + 滚动测试 + 拖动 helper）、`test_chat_menu.c` / `test_chat_reload.c`（输入框宽度查找 620→581、点按坐标 (322,320)→(302,254)、发送 (711,320)→(672,254)）、`test_font16.c`（输入框宽度查找 620→581）。
**测试抓到的两个真问题（已修，都在 shipped 的二进制里）**：(a) 键盘行高：160/4 = 40 只是名义值，默认主题 padding 下第一版只量出 26px 按键——把键盘的 pad_top/pad_bottom/pad_row 收紧到 4 后按键 35px（本节第 1 点）；(b) 拖动回滚的断言：LVGL 松手后有 throw 动量，scroll_y 不会精确回到 0（实测 170→−3），断言改成“回来一大半”（y2 < y1−50 且 y2 < 30），不要断言精确 0。另：全套中途遇到一次服务重启，/tmp 被清空、第一轮日志丢失（当时已跑到 650 PASS、0 FAIL）；重跑时日志改放 `~/workspace/build/v210_asan_full.log`（持久目录），第二轮 1139/0。

## v2.10 板上核对清单（新增）
1. 设备屏版本号显示 **v2.10**。
2. AI 对话键盘明显变高：4 行按键都点得到；打 `ni`，候选栏、输入框、发送都不被键盘盖住。
3. 返回菜单/清空/发送竖着对齐在同一 x（左沿都在 607）；输入框右沿与发送留一小段空。
4. 历史区上下拖动能翻看旧消息；点历史区不弹键盘、不跳光标。
5. 回归：其它屏的返回菜单仍在右下角；竖屏下对话屏仍是横屏显示（v2.7 起就这样，本版没改），返回菜单仍在 (607,122)。
6. 拼音输入法其余行为不变：`ni`→你、`zhong`→中、`hao`→好、`lv` 绿在同页第 4 个；空格/标点/数字提交首选。

## v2.9 新增（AI 对话布局 + 拼音输入法 + 首页时间颜色 + 网络设置返回菜单，2026-12-02）

### 1. AI 对话布局（用户 2026-12-02 00:51 标注截图，红框实测值）
- 历史区缩到 **(12,60) 508×196**（红框 1 实测 x 11–520、y 62–256 → 508×194，取整到 12px 边距）；历史行前缀区分发送方：**`> ` = 我发的，`< ` = AI 回的**（原来是“你： ”/“AI： ”）。
- **返回菜单移到 (607,122) 130×40**（红框 2 实测 x 607–738、y 118–167），在历史框右侧。这是 v2.4 右下角规则的两个例外之一（另一个见第 4 点）。
- 清空/发送随输入区上移：输入框 (12,298) 620×44、发送 (646,298) 130×44、清空 (596,258) 90×36、状态行 (12,264)。输入框点开后键盘（y 384 起）盖不住输入框和发送键——输入框底 344、候选栏底 381，都在键盘顶 384 之上。**注意：输入框实际高 47px 不是 44px**（`lv_textarea_set_one_line` 会按字体把高度重算成一行 + 内边距，`set_size` 的 44 不生效；v2.7/v2.8 的输入框同样是 47px，只是当时 y=352、底 398，被键盘盖了 14px 没人发现）。
- v2.8 的修法原样保留：对话屏所有控件显式设 `FONT_CJK`（新加的候选栏按钮也是）、进屏重读配置、先拷后清的发送。

### 2. 拼音输入法（GB2312 一二级全量，`src/pinyin.{h,c}` + `src/pinyin_data.c`）
LVGL 自带键盘只有拉丁字母，本版加了一个拼音输入法：输入框里光标前的连续拉丁字母就是拼音，候选栏（输入框与键盘之间，(12,346) 776×36）出候选字点选。
- **字库不用补**：16px 字库已含全部 6763 个 GB2312 一二级字（v2.8 的方法核过），候选字永不空白。测试 `test_pinyin.c` 用真实 LVGL 解码器逐字核过全部 9185 个候选。
- **数据**：413 个无声调音节、9185 个（音节，字）对，约 23KB 闪存表（音节 4956B + 字 18370B），不占 RAM。生成器 `test/gen_pinyin_data.py`（读音来自 pinyin-data 0.16.1，`test/pinyin.txt`），数据文件 `src/pinyin_data.c` 是生成的、不要手改。
- **候选按字频排（Jun Da 现代汉语字频表，`test/junda_freq.txt`，5223 字；表外字按 GB2312 码排最后）**，不是 GB2312 顺序——GB2312 顺序是按声调/笔画排的，会把“呢”排在“ni”首位、“艾”排在“yi”首位，空格键就打错字。字频顺序下“ni”首选是你、“yi”首选是一、“zhong”首选是中、“hao”首选是好。个别字按原字字频排在前面是正常的（如“lv”首选是率——效率/概率里的率比绿常用，绿排第 4，同页一点就到）。
- **用法**：打拼音出候选，点候选字上屏；**空格/标点提交首选**（标点提交时转全角，如 `ni,` → `你，`；空格和数字保持原样）；**数字键 1–8 选当页第 N 个候选**（数字本身不进文本；9/0 按提交首选处理）；**键盘 ✓ 键提交首选**（无拼音时收起键盘）；退格自然缩短拼音；翻页 `<` `>` 每页 8 个。点候选字时键盘保持打开（v2.2 的 DEFOCUSED 逻辑：点按候选栏时输入框失焦会藏键盘，本版在失焦处理里认出按的是候选栏就不藏）。
- **已知限制（不是 bug）**：无声调（`zhong` 出 中/种/重，要自己挑）；**单音节**（`nihao` 不认，要打 `ni` 选你、再打 `hao` 选好，中间不用空格）；ü 打 `v`（`lv` 出绿，`lu` 还是鲁/陆/路）；`n`、`m` 本身也是合法音节（感叹词 嗯/唔的读音，打 `n` 会出 哽/嗯/唔/哏）；多音字在每个读音下都出现（行在 `xing` 和 `hang` 下都有）。

### 3. 首页日期时间：背景透明 + “时间颜色”（`src/ui_time.c`、`src/ui_toast.c`）
- **底衬透明**：v2.1 的半透明深色圆角底衬（`g_time_scrim`）改成全透明（`bg_opa` 0）。底衬对象本身保留（几何和 不显示/点按临时显示 的逻辑都不变），只是不再压暗壁纸；文字阴影保留（浅色字靠它从壁纸上浮出来）。
- **toast 新增“时间颜色”下拉**：选项 白 / 浅灰 / 灰 / 深灰 / 黑 / 红 / 黄 / 绿 / 蓝，默认 **灰**；只改首页日期和时间两个 label 的颜色，横屏竖屏都生效，保存在 `/data/wallpaper/ui.conf` 的 `time_color=`（0–8）里，断电不丢。toast 第一行现在是 5 个控件（截图下拉、截图、时间位置、横竖屏、时间颜色），网络状态行移到第二行（限宽 260px、超长 SSID 显示省略号，不再顶出右边缘）。**注意**：新下拉框一度把 toast 的上滑收起弄坏了（(650,50) 正好落在它上面，按压被下拉框吞掉、到不了面板手势处理）——四个 toast 下拉框和截图按钮现在都带 `EVENT_BUBBLE`，从面板任何位置上滑都能收起 toast；松手时下拉框类处理器会把列表再打开一次，`toast_dd_release_cb` 会把它关回去；从截图按钮起滑也不会误拍一张截图。详见 `src/ui_toast.c` 文件头 v2.9 段。
- **返回菜单位置例外**：AI 对话 (607,122) 和网络设置 (662,100) 是唯二不在右下角的返回菜单；其它屏仍是 (662,434)。

### 4. 网络设置返回菜单移到“扫描热点”同一行（`src/ui_net.c`）
返回菜单从右下角 (662,434) 移到 **(662,100) 130×44**，和“扫描热点”“重启网络模块”同一行。v2.4 的已知问题（密码键盘 y 300–480 打开时盖住右下角的返回菜单）在这屏上彻底没了：按钮底 143，键盘顶 300，互不重叠；键盘打开时点 (727,122) 照样回菜单。顶栏 48px 的 toast 触发区不受影响（按钮在 y=100）。这屏是 v2.4 右下角规则的正式例外，`test_backbtn.c` 已按此改。

### 5. 版本号 v2.9 + 宿主机测试
`APP_VERSION` → `"v2.9"`，设备屏显示。`src/mode_sm.c`、`src/wifi.c` 与 v2.8 的 md5 完全一致（本版没动它们）；`wallpaper_server`、`index.html`、两张预置壁纸与 v2.8 的文件一字不差（只换了 `v3s_clock_ui` + README）。
`test/run_asan.sh` 全套 **1127 PASS，0 FAIL**（v2.8 基线 993 + 新测试：`test_pinyin.c`（查找 + 全量候选解码 + UTF-8 编码）、`test_chat_ime.c`（对话布局 + 输入法端到端）、`test_home_color.c`（时间颜色 + 透明底衬）、`test_net_backbtn.c`（网络返回菜单行 + 键盘不遮挡）；计数以日志 `^FAIL` 行数为准，不看脚本退出码）。旧测试跟随 v2.9 改了 8 处（只改测试，不改程序）：`test_chat_menu.c`（历史区 508、返回菜单 (607,122)、输入/发送 y=298、`> ` 前缀、AI 回复 `< ` 前缀；`hist_text()` 的宽度查找 776→508）、`test_chat_reload.c`（同上两处点按坐标；`hist_text()` 的宽度查找 776→508）、`test_backbtn.c`（网络设置例外 (662,100)）、`test_toast_screens.c`（网络设置返回菜单中心改 (727,122)）、`test_font16.c`（对话屏字符串表加 `> `/`< `；历史框宽度查找 776→508）、`test_toast.c`（toast 四个下拉框 + 颜色下拉回归检查）、`test_orient.c`（竖屏 toast 下拉框个数 3→4）。
**测试抓到的四个真问题（已修，都在 shipped 的二进制里）**：(a) 第一版候选按 GB2312 顺序排，“ni”首选是呢、“yi”首选是艾——空格键会打错字，改成 Jun Da 字频顺序（本节第 2 点）；(b) 候选栏的子按钮整体偏移 (+21,+21)——普通 `lv_obj` 会继承约 20px 的主题内边距，子按钮按对齐位置算却落在内边距之后，修法是候选栏显式 `pad_all=0`；(c) 输入框实际高 47px（一点就多 3px），候选栏原定 y=344 正好贴在输入框底边上，改到 y=346 留 2px 缝；(d) 颜色下拉框加进来后 toast 上滑收起失效（全套首跑 21 FAIL，13 个是它连锁出来的）——根因是 toast 下拉框没有 `EVENT_BUBBLE`，修法见本节第 3 点“注意”。另：编译循环里不要把 `gcc` 管道给 `head -20`——输出超 20 行时 head 关管道、SIGPIPE 会把正在链接的 gcc 杀掉，二进制没生成还报 rc=0（本版踩过一次，三个测试二进制没生成）。

## v2.9 板上核对清单（新增）
1. 设备屏版本号显示 **v2.9**。
2. AI 对话：历史区是窄的（508×196，右侧留空给返回菜单）；发一句，历史行以 `> ` 开头；AI 回一句，行以 `< ` 开头；返回菜单在历史框右侧 (607,122)，不在右下角。
3. AI 对话拼音输入：点输入框出键盘，打 `ni`，候选栏出 你/呢/尼…，点“你”上屏；再打 `ni` + 空格，直接出“你 ”；打 `zhong`，首选是中；打 `hao`，首选是好；打 `lv`，绿在同页第 4 个。输入框和发送键在键盘打开时全程可见、可点。
4. Toast 里新增“时间颜色”下拉：选红，首页日期时间变红；退回菜单再进、断电重启后还是红；改回灰，恢复默认。首页时间后面的深色底衬没了（壁纸直接透出来）。
5. 网络设置：返回菜单和“扫描热点”在同一行；点密码框出键盘时，返回菜单不被盖住，点它照样回菜单。
6. 回归：其它屏的返回菜单仍在右下角；竖屏下对话屏仍是横屏显示（v2.7 起就这样，本版没改），返回菜单仍在 (607,122)。
7. Toast 上滑收起：从 toast 面板任意位置上滑（包括四个下拉框和“截图”按钮上）都能收起 toast；收起后不留悬浮的下拉列表，也不误拍一张截图；点按下拉框仍能正常打开选单。


## v2.8 新增（AI 对话屏中文空白修复 + 16px 字库补“·”+ Key 免重启，2026-12-02）

### 1. AI 对话屏中文全空白的真根因：对话屏没设字体（`src/ui_chat.c`）
用户 2026-12-02 00:22 板上反馈：对话屏上“发送”“清空”按钮是空白蓝条、输入框占位看不见、状态行只剩拉丁字母。第一版判断是“16px 字库缺 43 个字”，**核对后是错的**：16px 字库（`lv_font_gb2312_16.c`）里那 43 个字一个不少，`test/audit_font16.py` 按 LVGL 8.3 的 cmap 查找语义（先匹配的 cmap 赢，稀疏表查不到即缺字）逐字核过，全在。真根因是 `ui_chat.c` 建屏时**一个字体都没设**——历史区、输入框、状态行、两个按钮标签全落在 `LV_FONT_DEFAULT`（`lv_conf.h` 里的 `lv_font_montserrat_14`，没有中文），中文自然全空白；只有顶栏标题“AI 对话”正常，因为 `mk_topbar` 内部设了 `FONT_CJK`。修法：对话屏的 5 处文字（历史 textarea、输入 textarea、状态 label、“清空”“发送”按钮标签）全部显式设 `FONT_CJK`（输入框的占位文字跟输入框走同一个字体，`draw_placeholder` 用 `LV_PART_TEXTAREA_PLACEHOLDER` 回落到 MAIN 字体）。键盘还是默认字体（只有拉丁字母，不用改）。宿主机新测试 `test/test_font16.c` 第 (d) 组直接断言这 5 处用的就是 `FONT_CJK`，防止以后再犯。

### 2. 全量审计 + 16px 字库补“·”（`lv_font_gb2312_16.c`，`test/audit_font16.py`）
为防其它屏也有同类空白，本版把 `src/*.c` / `src/*.h` 里所有字符串字面量（只算真正的字面量，注释不算）的 359 个非 ASCII 字符逐一核对两个字库：
- **16px 字库只缺 1 个：U+00B7（·）**，出现在两处显示文字里：菜单提示“拖动旋转 · 点卡片或中间进入”、toast 提示“上滑或点空白处收起 · 下拉可改截图与时间位置”——现在都是个看不见的空缺。已补：Noto Sans CJK SC 16px 渲染，4-bit 预滤波 RLE 编码；字形 4×4、偏移 (6,4)（中线位置，和“…”同一条中线带，圆点中心正好是汉字竖直中心）、advance 256；`glyph_bitmap` 末尾追加 11 字节（bitmap_index=707642），`glyph_dsc` 追加 1 条（id 7541），cmap 追加 1 条 `{0xB7, 长度 1, id 7541}`——**必须插在第 2 位、ASCII cmap 之后、range_start=164 的稀疏 cmap 之前**（164 的稀疏表范围已含 183，cmap 先匹配者赢，放后面永远查不到；和 v2.6“说”第一次踩的坑同类），`cmap_num` 55→56。生成脚本 `test/gen_middot_glyph.py`，金标准 `test/middot_golden.txt`。
- **28px 字库不用补**：表面缺 115 个，但逐个核对后全是日志串、注释或 16px 渲染的文字；真正走 28px（FONT_MID）显示的——“V3s 时钟”“正在联网”、8 个菜单名、首页日期“年月日星期一二三四五六”——一个不少。
- 28px 的 kern 不用动；16px 用 kern_pairs（`kern_classes = 0`），新 id 和其它所有中文 id 一样不参与 kern。

### 3. 填 Key 后不用重启程序（`src/ui_chat.c`，配置不再锁死）
旧逻辑：配置只在第一次点“发送”时读一次（`g_cfg_loaded` 锁死），Key 是之后才填的（比如网页上刚保存），对话屏永远认不到，非重启程序不可。改法：`ui_chat_show()` 每次进屏重读配置并刷新状态行；`send_question()` 里没 Key 时再重读一次（只在没 Key 时重读，有 Key 后不再读）；状态行进屏即反映有没有 Key。`send_btn_cb` 先拷输入框文本再清空的修法（v2.7）原样保留。

### 4. 版本号 v2.8
`APP_VERSION` → `"v2.8"`，设备屏显示。`src/mode_sm.c`、`src/wifi.c`、`src/net.c`、`src/wallpaper.c` 与 v2.7 的 md5 完全一致（本版没动它们）。

### 5. 宿主机测试
`test/run_asan.sh` 全套 **993 PASS，0 FAIL**（v2.7 基线 956 + 新测试 `test_font16.c` 26 项 + `test_chat_reload.c` 11 项；计数以日志 `^FAIL` 行数为准，不看脚本退出码）。顺带修了两个旧测试的时序竞态（只改测试，不改程序）：`test_wifi_gate.c` 的“curl 真跑了”断言在分离线程还没起 fake curl 时就查标记文件（2/3 次 standalone 失败，改成 2 秒内轮询）；`test_ntp_on_connect.c` 的“尝试进行中”断言在沙箱里 DNS 瞬间失败、尝试已结束时不成立（改成等 settled + 用模拟状态测 guard）。

**已知限制（不是 bug）**：AI 回复是模型自由生成的中文，可能含 16px 字库没有的生僻字——那种字在回复里会显示为空缺。字库只覆盖常用字 + 历次补字，不是全量 CJK；界面本身的文字（本版审计过的 359 个字符）已全部覆盖。

## v2.8 板上核对清单（新增）
1. 设备屏版本号显示 **v2.8**。
2. 点“AI 对话”进对话屏：“发送”“清空”按钮上有中文，输入框占位“输入问题…”看得见；没 Key 时状态行显示全句“未设 API Key：先在 /data/chat.conf 填 api_key”。
3. 没 Key 时先发一句（状态显示未设 Key），然后去网页“对话 Key”区保存 Key，**不用重启程序**：回对话屏直接再发一句就能收到回复（不退出重进、直接在屏里再发也行）。
4. 有 Key 时进对话屏：状态直接是“就绪”。
5. 回归：菜单提示“拖动旋转 · 点卡片或中间进入”中间的“·”看得见；toast 提示里的“·”也看得见；其它屏不变。

## v2.7 板上核对清单（新增）

### 1. 菜单第 8 项“AI 对话”（`src/ui_menu.c` + `src/ui_chat.c` + `src/chat.c`）
用户 2026-12-01 22:29 确认：把硅基流动聊天整合进来，加一个菜单项。菜单现在 8 项：网络设置、壁纸设置、系统说明、Nes游戏、设备详情、时间设置、**AI 对话**、返回首页（“AI 对话”插在“返回首页”之前）。环形菜单间距 45°（原来 7 项 51.4°）；半径仍 175、卡片仍 100×52——相邻卡片中心约 134px，卡片宽 100px，不重叠。初始选中项变成“AI 对话”（它正好在顶部 270°）。
- “AI 对话”不是普通的 `scr_*` 目标：点它调 `ui_chat_show()`，对话屏自己建屏/切屏。中心盘标签、选中逻辑、拖拽/吸附都不变。
- 对话屏来自 `v3s_chat` v1（`ui_chat.c` / `chat.c`，未改传输与 API）：800×480 固定屏，输入框 + 800×96 屏幕键盘（聚焦弹出、发送后隐藏），历史最近 3 轮（6 条，超了丢最旧一轮），屏上文本上限 8KB，网络在 worker 线程里跑、结果用 `lv_async_call` 回 LVGL 线程（绝不在 LVGL 线程里做网络）。配置读 `/data/chat.conf`（v2.6 网页已能写 Key），环境变量 `CHAT_API_KEY` 优先；默认模型 Qwen/Qwen2.5-7B-Instruct，`chat_ask_multi`，max_tokens 512，超时 30 秒，CA 束 `/etc/ssl/certs/cacert.pem`，不用 `-k` 绕过。
- 接进主程序的改动（只改外围，不动聊天逻辑）：顶栏改走标准 `mk_topbar(scr_chat, "AI 对话")`——标题居中、返回按钮在右下角（662,434），顶部 48px 不再放按钮（那是 toast 手势区，v2.2 教训）；返回直接回菜单（对话屏只从菜单进）。屏在 `main()` 里随其它屏一起预建（`ui_chat_build()`，在 `toast_init()` 之前），toast 也挂到它上面；键盘弹出时 toast 按其它屏的规矩被屏蔽（`toast_blocked()` 扫整个活动屏）。竖屏下对话屏仍是 800×480 横屏（旋转在显示层处理，竖屏表现是板上核对项，不是编译阻塞项）。
- **修了一个 v3s_chat v1 就有的真 bug**（`src/ui_chat.c` `send_btn_cb`）：原来先 `lv_textarea_set_text(ta, "")` 清空输入框、再把 `lv_textarea_get_text(ta)` 得到的指针传给 `send_question`——那个指针指向输入框内部缓冲，清空后它就是空串，`send_question` 见空串直接返回，**对话屏永远发不出去**。v1 只过语法、从没真跑过发送，所以没发现；v2.7 的宿主机 mock 测试抓住了它。修法：先把文本拷到栈上缓冲再清空、再发。`chat.c` 的传输与 API 未动。
- **字库又补了一个字**：28px 字库里也没有“话”（U+8BDD），不补的话中心盘“AI 对话”会显示成“AI 对”——和 v2.6 的“系统明”是同一类问题。按 v2.6 的办法补：Noto Sans CJK SC 28px 渲染，4-bit 预滤波 RLE 编码，字形 26×28、偏移 (1,-4)、advance 28；`glyph_bitmap` 末尾追加 177 字节（bitmap_index=73069），`glyph_dsc` 追加 1 条（id 432），cmap 追加 1 条 `{0x8BDD, 长度 1, id 432}`（插在“说”的 cmap 之后、稀疏 cmap 之前，`cmap_num` 3→4），kern 左右映射各补 1 个 0。生成脚本 `test/gen_hua_glyph.py`，金标准 `test/hua_golden.txt`；`test/test_font_menu.c` 补了 8 个菜单名的字形核对 + “话”的真实解码器比对；`test/test_ring.c` 改成 8 项循环；新测试 `test/test_chat_menu.c` 覆盖：8 项顺序、点“AI 对话”进对话屏、中心盘显示、返回菜单、键盘弹出/隐藏、无 Key 显示“未设 API Key”、4 轮后历史只剩后 3 轮（mock 服务器，不走真 API）。

### 2. curl 静态栈在老工具链下重编（`~/workspace/build/v2_7_curl/`，不进 zip）
这是本版最大的改动。`v3s_chat` v1 用的 curl 8.11.1 + OpenSSL 3.4.0 + c-ares 1.34.4 是在 Ubuntu 13.3 工具链下编的，**13.3 编的静态库不能给 8.3 链接**：`libcares.a` 引用 `__isoc23_strtol` / `arc4random_buf` 等新 glibc 符号，8.3 的链接器直接报错；就算链上，13.3 的 glibc 也会把 `clone3` 带回板上（v1.6 的闪退根因）。所以整套栈在 **8.3 工具链（gcc 8.3.0 / glibc 2.28）** 下从源码重编了一遍，装进 v2.7 专用的 `~/workspace/build/v2_7_curl/`：
- OpenSSL 3.4.0（`./Configure linux-armv4 --prefix=... --openssldir=/etc/ssl no-shared no-tests`）：libcrypto.a 6,421,660 B、libssl.a 1,289,800 B。
- c-ares 1.34.4（`--host=arm-none-linux-gnueabihf --disable-shared --enable-static --disable-tests`）：libcares.a 341,850 B。**c-ares 保住了**：静态 glibc 的 `getaddrinfo` 运行时加载不了 NSS 模块，DNS 会失败；curl 走 c-ares 用原始 DNS（读 `/etc/resolv.conf`），这个问题不存在。构建脚本 `~/workspace/build/v2_7_curl_build.sh`（日志 `~/workspace/build/v2_7_curl_build.log`）。
- curl 8.11.1（`--host=arm-none-linux-gnueabihf --with-openssl=... --enable-ares=... --disable-shared --enable-static --without-libpsl --without-libidn2 --without-brotli --without-zstd --without-nghttp2 --disable-ldap --disable-ldaps --disable-dict --disable-gopher --disable-imap --disable-pop3 --disable-smtp --disable-rtsp --disable-tftp --disable-ftp --disable-file --disable-telnet --disable-mqtt --disable-manual --with-ca-bundle=/etc/ssl/certs/cacert.pem`，`LDFLAGS="-static"`）：libcurl.a 832,012 B。
- 验证：四个 `.a` 经 `nm` 检查，**零 `__isoc23` / `arc4random` 引用**；最终程序 `strings` + `nm` 检查**零 `clone3`**，`__clone` 反汇编是 `mov r7, #120` + `svc`（系统调用 120，clone），不是 435（clone3）。`Makefile` 用 `-DCURL_STATICLIB` 链接这套 8.3 静态库；`build.sh` 改成只认 8.3 工具链，找不到就报错退出，**不再回退到 13.3**。宿主机测试用系统 `libcurl.so.4` + 同一套 curl 头文件（`run_asan.sh` 的 `CURL_INC` / `CURL_LIB`）。
- 链接时会出现几条 glibc 静态链接警告（`dlopen` / `getpwuid_r` / `getaddrinfo` / `gethostbyname` / `getservbyname` 需要运行时共享库）：是静态链接的常规警告，聊天走 c-ares 做 DNS，不走这些路径；v2.6 之前就有同类警告，无影响。

### 3. 版本号 v2.7
`APP_VERSION` → `"v2.7"`，设备屏显示。`src/mode_sm.c`、`src/wifi.c`、`src/net.c`、`src/wallpaper.c` 与 v2.6 的 md5 完全一致（本版没动它们）。

## v2.7 板上核对清单（新增）
1. 设备屏版本号显示 **v2.7**。
2. 菜单页有 8 项，顺序是 网络设置、壁纸设置、系统说明、Nes游戏、设备详情、时间设置、**AI 对话**、返回首页；初始选中（顶部）是“AI 对话”，中心盘显示完整四个字；拖到“系统说明”，中心盘显示完整“系统说明”（v2.6 的字还在）。
3. 点“AI 对话”进对话屏：顶栏标题“AI 对话”，右下角有“返回菜单”按钮；点输入框弹出屏幕键盘；点“返回菜单”回菜单。
4. 没设 Key 时：在输入框里打一句点“发送”，状态显示“未设 API Key”，键盘收起。
5. 有 Key 时（v2.6 网页“对话 Key”区保存，或手动写 `/data/chat.conf` 一行 `api_key=<redacted> 键）：打一句点“发送”，几秒后收到中文回复；多问几轮，历史只留最近 3 轮。
6. **时间必须是对的**：聊天走 HTTPS，板子时间 1970 会让证书校验失败、收不到回复。连 WiFi 后 v2.5 起自动 NTP 对时；若仍失败，先看串口有没有 `NTP 同步成功`，再在时间设置里点“强制 NTP 同步”。
7. 回归：v2.6 的上传页、系统说明、NTP 自动同步、预热下载、竖屏/横屏、裁剪上传、截图列表都不变。

## v2.6 新增（菜单缺字修复 + 上传页 + 系统说明 + 对话 Key，2026-12-01）

本包内容：`v3s_clock_ui`（ARM 静态版，老工具链 gcc 8.3.0 / glibc 2.28，
无 `clone3`）+ `wallpaper_server`（ARM 静态版，同工具链，零 clone3）
+ `www/index.html`（网页上传页）+ 预置壁纸 `preset_h.jpg` /
`preset_v.jpg` + 本 README。**`dhcp_server` 不在本包**——v2（单播回复 +
静态 ARP）与 v2.0.3 的相同，已随 v2.0.3 发过，不用重装。

安装（板上）：
```
cp v3s_clock_ui /usr/bin/v3s_clock_ui
chmod +x /usr/bin/v3s_clock_ui
cp wallpaper_server /usr/bin/wallpaper_server
chmod +x /usr/bin/wallpaper_server
cp www/index.html /www/index.html
cp preset_h.jpg preset_v.jpg /data/wallpaper/
```
（`wallpaper_server` 仍由原有启动方式拉起，`/www/index.html` 是它
serve 的上传页；只换这几个文件即可，不用改启动脚本。预置图是
竖屏/横屏各一张的兜底壁纸——开机联网后若横竖缓存都还没下载到，
切屏时先用预置图顶上；已有 CURRENT 或 B 缓存时不会用到它。）

## v2.6 新增（菜单缺字修复 + 上传页 + 系统说明 + 对话 Key，2026-12-01）

### 1. 菜单中心盘“系统说明”缺字（`lv_font_gb2312_28.c`）
用户 2026-12-01 21:30 反馈：菜单选中系统说明时，中间圆盘只显示“系统明”。根因在字库，不在菜单代码：中心盘用的 28px 中文字库（`FONT_MID`，430 字）里**没有“说”字**（U+8BF4）——生成字库的字符表从 0x8BE6 直接跳到 0x8BF7，把它漏了；LVGL 找不到字形就零宽度跳过，所以“系统说明”少了一个字。其余 6 个菜单名的字都在 28px 字库里（已逐字核对）。
修复：用宿主机 Noto Sans CJK SC（与原字库同一字体）28px 渲染“说”，按 LVGL 8.3 的 4-bit 预滤波 RLE 格式编码后补进字库：字形 26×28、偏移 (1,-4)、advance 28（与其他汉字一致），`glyph_bitmap` 末尾追加 228 字节（新字形 bitmap_index=72841），`glyph_dsc` 追加 1 条（共 432 字），cmap 追加 1 条 `{0x8BF4, 长度 1, id 431}` 并把 `cmap_num` 从 2 改成 3。**注意**：新 cmap 必须插在 ASCII cmap 和稀疏 cmap 之间——LVGL 查字是按顺序返回第一个包含该码点的 cmap，稀疏 cmap 的范围（8220..65308）也包含 0x8BF4，插在它后面永远查不到（第一次尝试就是这么失败的）。生成脚本在 `test/gen_shuo_glyph.py`，金标准在 `test/shuo_golden.txt`；新测试 `test/test_font_menu.c` 逐字核对 7 个菜单名在 28px 字库里都有字形，并用真实 LVGL 解码器比对“说”的位图与金标准逐 nibble 一致；`test/test_ring.c` 补了 7 项全循环（每项拖到顶部，中心标签文字等于完整名字）。

### 2. 网页上传页不再显空 + 方向说明不再被挤（`www/index.html`）
用户 2026-12-01 21:30 反馈（截图 IMG_4445，iPhone 登录页）：没选图时舞台是一块大黑空地；方向行里的说明文字被挤到右边缘成了一字一列的竖条。两个改动：
- **舞台默认显示板上当前壁纸**：没选图时，舞台背景是一张 `/wallpaper.png`（当前方向的壁纸），透明度 0.35 变暗，上面仍叠着“先选一张图”提示；选了图以后背景隐藏，舞台显示用户选的图。板上还没壁纸时舞台还是黑的（无图可显），提示文字不变。
- **方向说明挪出 flex 行**：“与板上 toast 里的方向选择同步，上传立即生效”原来和两个方向按钮挤在同一行，窄屏上被挤到只有一字宽；现在它单独成行，另加 `flex-wrap: wrap` + `.row .note { min-width: 0 }` 兜底——行内实在放不下时换行，绝不横向溢出。
- 另：**“板上当前壁纸”预览默认可见**（有壁纸时显示图 + 大小/时间，没壁纸时说明文字会提示“另一方向有壁纸，切过去看看”）。裁剪 5:3/3:5、旋转按钮 + 角度滑杆、上传、截图列表、方向与 toast 同步都不变。

### 3. 系统说明加“常见问题”（`src/ui_comms.c`）
用户 2026-12-01 21:30 要求：把图片下载失败 / 网页上传后屏幕不变的原因写进系统说明。新增一节（在原有使用说明后面，滚动态可看）：
- **图片下载失败**：没联网 / 热点本身没外网；`cat /etc/resolv.conf` 为空就是没 DNS；板子时间 1970 会让 HTTPS 证书校验失败（连 WiFi 后 v2.5 起自动 NTP 对时，也可点时间设置里的“强制 NTP 同步”）；板上缺 `/usr/bin/curl`。
- **网页上传后屏幕不变**：上传方向与当前屏幕方向不一致（横屏传了竖屏图会进另一套，竖屏同理）；板子时间 1970 导致上传被判过期（连 WiFi 自动 NTP 后重传）；上传的不是 800×480 / 480×800 成品；`wallpaper_server` 没在跑。
- **串口看日志关键词**：`curl failed` / `NTP 同步成功` / `web upload adopted`。

### 4. 网页加对话 Key 输入框（`www/index.html` + `web_src/wallpaper_server.c`）
用户 2026-12-01 21:30 要求：网页上能随时换硅基流动的对话 Key（第 4 点的聊天走 `v3s_chat`，已在 v1 交过，本版只加换 Key 的入口）。上传页最下面新增“对话 Key（硅基流动）”区：密码型输入框（不回显）+ 保存按钮；提示写明 Key 在 `cloud.siliconflow.cn/account/ak` 申请、默认模型 Qwen/Qwen2.5-7B-Instruct 免费、保存在板上 `/data/chat.conf`。
- 服务器新增 `POST /apikey`：body 可以是表单 `api_key=...` 或 JSON `{"api_key":"..."}`；空 Key 或超 256 字符返回 400；写入 `/data/chat.conf` 时**保留其他所有行**（base_url、model、max_tokens 等照原样抄，只替换 `api_key=` 那一行，没有就追加），原子写（临时文件 + rename）。响应只有 `{"ok":true}`，**Key 值永不回显、永不记日志**。
- `GET /status` 新增 `"has_apikey": true/false`（只看 `/data/chat.conf` 里有没有非空 `api_key=` 行）；页面据此显示“已保存（板上有 Key）”或“未设置”，保存成功后清空输入框。
- **安全注意**：热点 V3s-Open 是开放的，同一个热点里的任何人都能打开这个页面改 Key——输入框是密码型、服务器从不回显 Key，但如果热点给过别人用，建议去硅基流动轮换 Key。`v3s_chat` 本身没改（它本来就读 `/data/chat.conf`，环境变量 `CHAT_API_KEY` 优先）。

### 5. 版本号 v2.6
`APP_VERSION` → `"v2.6"`，设备屏显示。

## v2.6 板上核对清单（新增）
1. 设备屏版本号显示 **v2.6**。
2. 菜单页：选中系统说明，中心盘显示完整“系统说明”四个字；其余 6 个名字（网络设置/壁纸设置/Nes游戏/设备详情/时间设置/返回首页）也都完整。
3. 手机连 V3s-Open 打开上传页：没选图时舞台显示板上当前壁纸（变暗），不是大黑空地；方向行下面的说明文字是正常的一行，不是一字一列的竖条；“板上当前壁纸”预览默认可见。
4. 选一张图后舞台显示选的图（背景隐藏），裁剪/上传照常。
5. 系统说明屏最下面有“常见问题”三条（下载失败 / 上传后屏幕不变 / 串口关键词）。
6. 上传页最下面有“对话 Key”区：没保存过显示“未设置”；输 Key 点保存，显示“已保存（板上有 Key）”，输入框清空；刷新页面后仍显示“已保存”；板上 `cat /data/chat.conf` 应有一行 `api_key=`，且 base_url/model 等其他行都在。
7. 回归：v2.5 的 NTP 自动同步、预热下载、竖屏/横屏、裁剪上传、截图列表都不变。

## v2.5 新增（联网后自动 NTP 同步，2026-12-01）

### 1. 根因（板上实测）
2026-12-01 21:19，用户板上日志：`mode switch verdict: target=CLIENT ok=1`（WiFi 已连上），随后预热下载两路都报 `random wallpaper: curl failed`。板子无 RTC，断电重启后系统时钟停在 1970 年；此前 NTP 只在时间设置屏点“强制 NTP 同步”时才跑，联网流程里从不自动对时。curl 下 `https://picsum.photos/...` 要验服务器证书，1970 年的时钟不在证书有效期内，TLS 握手直接失败——WiFi 通、DNS 通也照样下不了。不是网络问题，是时钟问题。

### 2. 联网后自动试一次 NTP（`src/ui_poll.c` + `src/net.c`）
- `ui_poll_cb` 每 tick 跟踪 `g_wifi_ok`：0→1 跃变时调一次 `ntp_try_once_async()`，再往下走预热逻辑。跃变覆盖两条路：网络设置里连 WiFi（`wifi.c` 的 connect 线程置 1）和模式切换回 CLIENT（`mode_sm.c` 的 verdict 置 1，切换先把标志清 0）；从 AP 切回来再连上也会重新触发（切换清过标志）。
- `ntp_try_once_async()`（`src/net.c`）：带守卫的一次性启动——同一时间最多一个 NTP 尝试在跑，第二次调用直接返回 0（不重复起线程）。`g_ntp_running` 是守卫，`g_ntp_settled` 在**最近一次**尝试结束时（成功、设置失败、三站全失败）置 1；新尝试开始时先清 0，免得等的人把旧的“已结束”当成新尝试的。`pthread_create` 本身失败时也立即把 settled 置 1，不让等的人永远等下去。NTP 线程**不**走 `run_thread()`（不置 `g_worker_busy`）：同步进行中不能让预热线程把它当成“有 worker 在忙”而跳过下载。
- 串口会先看到 `ntp: auto sync on connect`，随后 `ntp: trying ntp.aliyun.com` / `ntp: sync ok`（或三站都失败）。时间设置屏的 NTP 状态行同样会更新；同步成功时日历/滚轮照 v2.2 规则跟随新时间。

### 3. 预热下载等 NTP 最多 10 秒（`src/wallpaper.c`）
`wp_warm_both_thread` 开头：时钟还在 2024-01-01 之前（`time(NULL) < 1704067200L`）时，先等 `g_ntp_settled`，每 100ms 查一次，最多 10 秒；等到就记 `warm: NTP settled, downloading`，10 秒没等到就记 `warm: NTP wait timeout, downloading anyway`，然后照常下载——NTP 失败绝不能把预热永远堵住。时钟已经对上的直接跳过等待，行为与以前完全一样。

### 4. 手动按钮走同一入口（`src/ui_clock.c`）
时间设置屏“强制 NTP 同步”原来是裸 `pthread_create`（连点两下起两个线程）；现在也走 `ntp_try_once_async()`，同步进行中再点是不做的，标签照样显示“正在同步 NTP ...”。

### 5. 版本号 v2.5
`APP_VERSION` → `"v2.5"`，设备屏显示。

## v2.5 板上核对清单（新增）
1. 设备屏版本号显示 **v2.5**。
2. 断电重启 → 连上 WiFi（开机自动连或网络设置里连都行）：串口应先出现 `ntp: auto sync on connect`，随后 `NTP 同步成功`；时间屏时钟应跳到现在的时间，不再是 1970 年。
3. 预热下载成功：接第 2 条，串口应有 `warm: NTP settled, downloading`，随后 `warm: B_h ready` / `warm: B_v ready`（两路都就绪），不再报 `curl failed`。
4. 切到 AP（网页上传）再切回联网：重新连上后应**再次**出现 `ntp: auto sync on connect` 并重新对时。
5. 若 NTP 三站都失败（比如热点本身没外网）：串口应有 `warm: NTP wait timeout, downloading anyway`，预热仍会尝试下载（下载本身会失败，但程序不卡住）；时间屏仍显示 1970 年是正常的——先修热点外网。

## v2.4 新增（网页上传裁剪修复 + 返回菜单移到底角，2026-12-01）

### 1. 上传不再把锚点打进壁纸（根因已实测确认）
旧代码 `draw()` 把图片 + 遮罩 + 四个 28px 锚点全画在同一张
显示画布 `cv` 上，上传又直接从 `cv` 里按裁剪框抠图；满幅裁剪
时锚点正好在图片四角，于是板上屏幕四角出现锚点。服务端只是
原样存文件，不参与合成，问题全在网页端。修复：图片渲染抽成
`drawImageOnly(targetCtx)`（只画图片，不含裁剪框/锚点），显示
用它 + 叠加裁剪框，上传先用它画一张干净的临时画布、再从临时
画布上抠裁剪区——导出绝不再读 `cv`。同时上传成功后收起裁剪框
（舞台只留干净的图片），下一次拖动/缩放/旋转/换图/切方向会
重新显示；裁剪框本身的状态（位置/大小）上传后保留。

### 2. 裁剪框不再“过几秒变回去”（根因已实测确认）
`setOrient()` 每次调用都把裁剪框重置为满幅，而 `/status` 每 3
秒轮询都会调它一次——即使方向根本没变。于是调好裁剪框后约 3
秒就被轮询打回满幅。修复：方向没变时 `setOrient()` 只同步两个
方向按钮的高亮（幂等），其余一律不做；只有真正切方向时才重置
裁剪框（这时重置是对的，旧框在新尺寸下无意义）。

### 3. “返回菜单”移到右下角
六个功能屏（网络设置 / 壁纸设置 / 系统说明 / Nes游戏 /
设备详情 / 时间设置）的按钮从左上角 (8,6) 移到右下角
(662,434)-(791,473)，130×40 不变，8px 右边距 / 6px 下边距，
彻底离开顶部 48px 的 Toast 触发带——顶部下滑再也不会从按钮
上起滑。顶部栏本身保留（只剩居中标题，不可点）。v2.2 的
`EVENT_BUBBLE` 与 `toast_consume_swipe_open()` 保留作安全网，
但从按钮上起滑已不可能触发它们。Toast 的 48px 触发带、原点
锁存、返回按钮滑动抑制等 v2.2 规则全部保留并重测通过。

### 4. 移到底角后的堆叠处理（逐屏核对）
- **系统说明**：滚动框高 412→360（底边 y=472→420），文本可滚
  动，内容不少。
- **设备详情**：文本区高 340→300（底边 y=460→420），可滚动，
  内容不少。
- **Nes游戏**：列表高 360→320（底边 y=460→420），可滚动，
  内容不少。
- **网络设置**：右下角本来就是空的，无改动；只有一点要注意：
  密码键盘打开时（y 300..480）按钮被键盘盖住——和其它所有
  底部控件一样，输完密码先点键盘的 ✓ 收起键盘，再点返回。
- **壁纸设置 / 时间设置**：右下角本来就是空的，无改动
  （壁纸屏的“保存网络壁纸”在 x 420..600，预览框底边 y=414，
  都碰不到按钮；时间屏的“强制 NTP 同步”右缘 x=660，离按钮
  2px）。

### 5. 版本号 v2.4
`APP_VERSION` → `"v2.4"`，设备屏显示。

## v2.4 板上核对清单（新增）
1. 设备屏版本号显示 **v2.4**。
2. 网页上传裁剪：手机上裁一张图上传，板上首屏四角**没有
   锚点**；上传成功后网页舞台上的裁剪框/锚点收起，只留干净
   的图片；再拖一下图片，裁剪框重新出现。
3. 裁剪框保持：手机上把裁剪框调小，等 30 秒以上（期间不要
   动方向），裁剪框应原样不动、不变回满幅。
4. 返回菜单位置：六个功能屏右下角都有“返回菜单”，点它回菜
   单；左上角原来按钮的位置现在是标题栏空白，点它不回菜单。
5. 无堆叠：系统说明滑到底、设备详情输出很长、Nes游戏列表
   很长时，右下角按钮始终可见、可点，不被内容盖住。
6. Toast 仍正常：六个功能屏顶部下滑都能呼出 Toast；点返回
   菜单不呼出 Toast；键盘打开（网络设置输密码）与下拉框打
   开（壁纸设置）时顶部下滑仍被挡住。
7. 网络设置输密码时键盘盖住返回按钮是已知现象（见上节第 4
   条）：点键盘 ✓ 收起后按钮恢复可点。

## v2.3 新增（竖屏/横屏首屏，2026-12-01）

用户 2026-12-01 17:44 确认开工（“理解对了，开始做竖屏版”），
以 v2.2 为底。七条定稿逐条实现如下。

### 1. 方向定义：竖屏 = 横屏画面逆时针转 90°，LV_DISP_ROT_90
横屏就是现在这样（800×480）。竖屏是把当前横屏画面逆时针转
90°——现在的**右边缘变成竖屏的顶边缘**；用户把设备**顺时针
转 90°**来看（**左边缘朝上**，不是右边缘——此前复述里写过的
“（右边缘朝上）”是错的，以这里为准：顺时针转，左边缘朝上）。
映射到 LVGL 常量不是按名字猜的，是从 `draw_buf_rotate`
（`lvgl/src/core/lv_refr.c:1178`）正反两路推导的：
ROT_90 的区域变换（`area->y2 = ver_res - area->x1 - 1`）与
`draw_buf_rotate_90` 的像素走查（2×3 区域）都给出同一映射——
逻辑点 (lx,ly) → 物理点 (ly, 479-lx)；逻辑顶边缘就是物理左
边缘（x=0）。ROT_270 会把逻辑顶边缘放到物理右边缘（设备要
逆时针转），与定稿不符。实现：`main.c` 里
`disp_drv.sw_rotate = 1`（没有它 `draw_buf_rotate` 根本不跑，
`lv_refr.c:1294` 的门）；`show()`（`src/common.c`）是唯一旋转
切换点——进 `scr_time` 且竖屏选中时先
`lv_disp_set_rotation(ROT_90)` 再 `lv_scr_load`，进菜单及其
他屏时先回 `ROT_NONE`（联网屏自动跳首屏也走 `show()`，同样
覆盖）。`ORIENT_ROT`（`LV_DISP_ROT_90`）+ 完整推导写在
`src/common.h` 的注释里。
**板上确认方法：**竖屏后把设备左边缘朝上立起来，画面应正着
显示、无镜像；串口触摸日志（见第 3 条）点的逻辑坐标应与手指
点的控件一致。

### 2. 开关在 Toast 里，存 ui.conf，与网页同步
Toast 第一行在时间位置下拉框旁加方向下拉框（`横屏\n竖屏`），
`ui.conf` 里 `orient=0/1`（与 `time_pos` / `shot_hide` 同一
文件，原子写、断电不丢）。切换立即生效——首屏当场旋转，
同时保证新方向有壁纸可显示（CURRENT → B 缓存 → 预置图，
见第 6 条），有网时立即下载一张新方向壁纸并应用
（`ui_apply_orientation()`，`src/ui_toast.c`）。
网页改动方向时 Toast 的下拉框选中值由配置监视
`ui_config_watch_tick()`（每 tick 读 `ui.conf` mtime）同步，
反过来网页也每 3 秒轮询 `/status` 跟随 Toast——两边是同一份
状态，改哪边另一边都跟上。
**注意：**`ui_apply_orientation()` 本身不改下拉框选中值
（用户从下拉框切时它本来就是对的；从网页切时靠监视同步），
这是有意的分工，不是遗漏。

### 3. 触摸：LVGL 自己旋转输入，App 不再映射（纠正可行性文档）
可行性评估里写的“App 在 `touch_read_cb` 里把物理点换算成
逻辑点”是**错的**——LVGL 8.3 的 `indev_pointer_proc`
（`lvgl/src/core/lv_indev.c:346-354`）已经按 `rotated` 自己
换算了（ROT_90：逻辑 = (479-py, px)，恰好是显示映射的逆）。
App 再换算一次就是双重旋转，竖屏触摸全错。实测做法：
`touch_read_cb`（`src/touch_cal.c`）继续原样上报**物理点**
（校准仍在物理空间，不变）；只加一个纯函数
`touch_phys_to_logical()`（与 LVGL 同一套数学），专供串口
日志行与主机测试用。板上日志格式：
`touch: phys x=%d y=%d -> log x=%d y=%d`——点一下已知的
控件，核对 log 坐标是不是该控件的逻辑位置，即可验证映射。
`EVDEV_SWAP_AXES` 不是答案（它只换轴，不做 479- 偏移）。
主机测试（`test/test_orient.c`）用真 LVGL indev 路径证明：
假 indev 喂物理点 + ROT_90 → `lv_indev_get_point` 得逻辑点，
与 helper 一致；显示映射 ∘ 输入映射 = 恒等。

### 4. 两套壁纸：文件名加一个字母 `_h` / `_v`
横屏与竖屏各有自己的 CURRENT、B 缓存（网络图）、F 本地库：
`current_h.truecolor` / `current_v.truecolor`、
`net/current_h.jpg` / `net/current_v.jpg`、预览快照
`preview_snapshot_h.*` / `preview_snapshot_v.*`。旧的无字母
名（`current.truecolor`、`net/current.jpg`、`preview_snapshot.*`）
现在就是横屏文件——`wp_migrate_stale_cache()` 开机一次把它们
改名成 `_h`（目标已存在时删旧的，不覆盖）。`.truecolor` 没有
文件头、480×800 与 800×480 字节数相同（都是 1,536,000），所以
文件形状**只由路径字母定**，加载器按字母解码
（`load_truecolor_wh` / `jpg_to_truecolor_wh` /
`bmp_to_truecolor_wh`，目标尺寸当参数传）；描述符与当前方向
不符时记一行调试日志，但仍加载（不静默错显示）。
下载 URL 按方向选（`picsum.photos/800/480` 与
`picsum.photos/480/800`，`wp_dl_url_for()`）；F 保存名带字母
（`saved_<ts>_h.jpg` / `upload_<ts>_v.truecolor`）；
`wp_is_f_member()` 排除两套 CURRENT、两套快照与两张预置图，
F 上限 50 永远淘汰不到它们。

### 5. 预览框按文件名自动旋转 + 设壁纸守卫
壁纸屏右侧预览框跟文件字母走：`_v` 显示**竖框 114×190**
（位于 543,224），`_h` 显示**横框 317×190**（位于 441,224，
与原来一致）；竖屏截图（物理 800×480 的 fb0 转储）预览时
用 transpose 解码回逻辑方向（`bmp_to_truecolor_wh(..., 1)`），
JPG 与 .truecolor 不用转（竖屏 picsum 图本身就是 480×800）。
**设壁纸守卫（`wp_apply_btn_cb`）：**快照的字母与当前屏幕
方向不一致时拒绝应用，状态行提示
“这张是竖屏壁纸，请先把屏幕切到竖屏，再点‘设为壁纸’”
（横屏文件在竖屏上反过来提示）；只有方向一致才能设为壁纸。
无字母的旧文件按横屏算。

### 6. 网页上传页：方向选择器与 Toast 同步，上传按方向存、立即生效
上传卡顶部加横屏/竖屏选择器（`横屏 800×480` /
`竖屏 480×800`，默认横屏选中）。状态同步两条路：本页点的
方向立即 `POST /orient`（`orient=h|v`，服务端原子改写
`ui.conf`，保留 `time_pos` / `shot_hide`）；服务端改的
（Toast 上切的）由每 3 秒一次的 `/status` 轮询跟回来
（`pollOrient()`，递归 `setTimeout`，请求卡住不会堆叠）。
上传按当前选中方向走（`POST /upload?orient=v`），服务端按
字母分流暂存（`wallpaper_v.truecolor` / `wallpaper_v.png`，
横屏仍是老名），App 的采用监视
（`wp_upload_watch_tick`，双路：`WALLPAPER_PATH` →
`WALLPAPER_CURRENT`、`WALLPAPER_PATH_V` →
`WALLPAPER_CURRENT_V`）按字母采用进对应 CURRENT，**立即生效**
（方向一致时首屏图当场换；方向不一致时只存 CURRENT 不换首屏
图——首屏只显示当前方向的 CURRENT）。裁剪比跟方向走：
横屏 5:3、竖屏 3:5（画布、裁剪框、说明文字、副标题
`当前壁纸（480 × 800）` 一起变，3:5 缩放保持 w/h ≈ 0.6）。
`/status` 另加 `orient`（当前方向）与 `has_h` / `has_v`
（两套 CURRENT 是否存在）；`/wallpaper.png?orient=v` 取竖屏
预览图。服务端源码在 `web_src/wallpaper_server.c`，同样老
工具链静态编译（见验证一节）。

### 7. 切换时立即下载 + 暖缓存 + 预置图兜底，截图文件名加字母
- 切方向且有网：立即下载一张新方向壁纸并应用
  （`ui_apply_orientation()` 里 `g_wp_dl_orient = 新方向` +
  `run_thread(random_wallpaper_thread)`；自动更新触发与随机
  壁纸按钮同样先置 `g_wp_dl_orient`）。
- 兜底：开机第一次联网成功后，`wp_warm_both_start()` 起一个
  后台线程把横竖两个方向各下载一张（只写 B 缓存，不动
  CURRENT、不占 `g_worker_busy`）；之后切屏先读该方向本地
  最新缓存。两个方向的下载用各自的临时文件
  （`/tmp/curl_h.*` / `/tmp/curl_v.*`），随机下载与暖缓存互不
  抢。
- 再兜底：本地既无 CURRENT 又无 B 缓存时，用随包预置图
  `preset_h.jpg`（800×480）/ `preset_v.jpg`（480×800，
  picsum 真实照片，见验证一节），装到 `/data/wallpaper/`；
  `wp_orient_ensure_current()` 的顺序是 CURRENT → B 缓存 →
  预置图。预置图不进 F、不被上限淘汰。
- 截图文件名加字母：`screenshot_<时间戳>_h.bmp` /
  `_v.bmp`（+ 同名 .ppm）；内容仍是物理 fb0（竖屏下也是
  800×480 物理转储，只改名，不改像素），截图上限 20 对不变。
  旧的无字母截图按横屏处理，预览/列表不受影响。

### 8. Toast 竖屏布局 + 首屏时间/日期竖屏布局 + 右缘手势
Toast 面板竖屏 480×96（横屏 800×96）：第一行截图下拉框 /
截图按钮 / 方向下拉框（y=8），第二行时间位置下拉框 / 网络行 /
日期时间（y=52），提示行隐藏（放不下）；每次旋转都重新布局，
Toast 打开时切方向也一样（先关掉打开的下拉框再排，避免列表
浮在旧位置）。首屏时间/日期竖屏分支
（`home_apply_time_pos()`，480×800）：居中衬底
（30,310,420,180）、左下（12,692,420,96）、右下
（48,692,420,96）、顶部（0,0,480,40，日期 16px + 时间 28px
并排）；磨砂衬底 + 阴影与横屏同款，竖屏日期时间行用短格式
（`12月01日 星期二 18:07`，横屏仍是全格式带秒）。右缘进菜单
手势阈值竖屏 x≥440（横屏 x≥760），其余逻辑不变。

### 9. 版本号 v2.3
`APP_VERSION` → `"v2.3"`，设备屏显示。

## v2.3 板上核对清单（新增）
1. 设备屏版本号显示 **v2.3**。
2. 旋转方向：Toast 里切到竖屏，首屏当场竖过来；把设备
   **左边缘朝上**立起来，画面应正着显示、无镜像、无左右
   翻转（右边缘朝上是错的，应反过来立）。
3. 触摸映射：竖屏下点一下已知的控件（如时间位置下拉框），
   串口 `touch: phys ... -> log ...` 的逻辑坐标应落在该控件
   的逻辑位置上；点哪里、哪里响应（不要出现点 A 响应 B）。
4. 竖屏壁纸下载：竖屏下切方向（或首次进竖屏）且有网，应下
   载一张 480×800 的新壁纸并应用到首屏；断网切屏应读本地
   缓存或预置图，不黑屏。
5. Toast（竖屏）：从顶部下滑能呼出，面板 480 宽、不溢出；
   方向下拉框、时间位置下拉框、截图按钮都在面板内，提示行
   不显示；切回横屏面板恢复 800 宽。
6. 预览旋转：壁纸屏选一张 `_v` 文件，预览框是竖框；选 `_h`
   是横框；设为壁纸后首屏图对应变化。
7. 设壁纸守卫：横屏下选 `_v` 文件点“设为壁纸”，应提示
   “请先把屏幕切到竖屏”且壁纸不变；切到竖屏后再点，应成功。
8. 网页同步：手机浏览器上传页切到竖屏，Toast 里的方向下拉框
   应跟着变竖屏（3 秒内）；反过来 Toast 上切横屏，网页也应
   跟回；竖屏下上传的图片裁成 3:5、存成 `_v`、首屏立即生效；
   横屏同理 5:3 / `_h`。
9. 截图字母：横屏截图 `screenshot_..._h.bmp`、竖屏
   `screenshot_..._v.bmp`，都在 `/data/screenshots/` 里，
   截图上限 20 对不变。
10. 预置图兜底：删掉 `/data/wallpaper/current_v.truecolor` 与
    `net/current_v.jpg` 后切竖屏（有网/无网都可），首屏应
    显示预置竖图、不黑屏；恢复联网后下一次切屏应换成新下载图。

## v2.2 新增（v2.1 板上反馈修复，2026-12-01）

用户 2026-12-01 17:16 在 v2.1 上测出的五条反馈，本版修其中的
1、2、3、5（第 4 条竖屏/横屏是另一个可行性评估，不在本版）。

### 1. 时间设置：年份 −/+ + 跟随系统时间
- 日历下方加“年 −”/“年 +”按钮（40,366 / 252,366，96×40），
  中间是年份标签（“2026年”）。点一下年份 ±1，月/日保持；
  2 月 29 日跨到平年变 2 月 28 日（再跨回来仍是 28 日，
  29 日不恢复——这是钳制，不是 bug）。年份范围 2024–2035
  （与旧滚轮范围一致），到界不再动。
- 日历与时/分滚轮现在跟随系统时间：**进时间设置屏时**刷新一次，
  **NTP 同步成功时**（该屏正显示着）再刷新一次。用户正在选日期
  时不连续覆盖——只在进屏与同步完成这两个时刻刷新。
  实现：`clock_refresh_from_system()`（`src/ui_clock.c`）读
  `time(NULL)`，重设日历今天/显示月、选中日期、时分滚轮、年份
  标签；`src/ui_poll.c` 在屏切换到时间屏时调它，NTP 状态行变
  成“同步成功…”时也调它。
- 主机测试（`test/test_clock_sync.c` + `test/fake_time.c`，59 项）：
  用 LD_PRELOAD 假 `time()` 把系统时间拨到 2026-12-01 / 2027-03-15 /
  2027-06-20 / 2028-02-29 等时刻，断言进屏刷新、同步成功刷新、
  同步失败不刷新、不进屏不覆盖、年份 ± 与闰年钳制、上下界。

### 2. NES 下滑退出：根因已定，修好
**根因（2026-12-01 查清，见 `infones_exit_investigation.md`
第 3 节）：**NS2009 触摸驱动在每个触摸的第一个包里先报
`BTN_TOUCH=1`、后报第一个 `ABS_X/ABS_Y`。v1.9 的
`nes_swipe_exit()` 在收到 `BTN_TOUCH=1` 的瞬间就把当前坐标
（那时还是 −1 或上一次触摸的旧终点）锁存为滑动起点，
所以“从顶部下滑”的起点几乎永远不是顶部，退出条件
`sy >= 0` 几乎不成立——时灵时不灵。v1.9 那个“进游戏前抓
evdev（EVIOCGRAB）”的假设是错的：InfoNES 根本不打开任何
evdev 节点，抓不抓与下滑失效无关（抓保留着，另有实效：
游戏期间 LVGL 的 evdev fd 收不到事件，退出后不会有陈旧触摸
排队误触发）。
**修法（`src/nes.c`）：**`BTN_TOUCH=1` 只记“按下 + 时间”，
起点在按下后收到的**第一个 ABS_X/ABS_Y** 时锁存；同时全程
跟踪最小 y（`miny`——只要手指在触摸中到过顶部就算“从顶部
出发”，即使起点不在顶部）；抬起时记一行诊断
`[nes] swipe check: sy=%d ly=%d miny=%d dt=%ld top=%d drop=%d dx_ok=%d`。
退出条件：到过顶部（`miny < 1200`）+ 下落够深（`ly > sy + 1200`）
+ 基本垂直（`|dx| < 1200`）+ 1.2 秒内完成。退出仍是
SIGTERM + `waitpid`（1 秒后 SIGKILL）；旧代码的无期限
`waitpid(child, &wst, 0)` 会卡住界面，已改掉。
**游戏里没有 Toast**（InfoNES 直接画 fb0，LVGL 不处理输入），
下滑退出就是游戏内的退出路径；Toast 修的是 NES 列表屏（见第 5 条）。
主机测试（`test/test_nes_swipe.c`，13 项）：用管道喂合成
`input_event` 流（BTN_TOUCH=1 先于第一个 ABS 的 NS2009 顺序）
+ 睡眠子进程当“游戏”——旧逻辑在三条 NS2009 顺序流上全部
失败（起点锁存为 −1 或旧终点 3000），新逻辑全部通过；点按、
横滑、底部起滑、慢滑（>1.2 秒）都不退出。

### 3. 网页上传页：裁剪手柄放大 + 手机端不再横向溢出
**手柄（`www/index.html`）：**可见手柄 12×12 → **28×28 画布像素**
（手机上约 5 CSS px → 约 12.5 CSS px），另加白色描边、亮图上也
看得见；命中半径 ±16 → **±36 画布像素**（手机上约 ±7 → 约 ±16
CSS px）；手柄从 2 个（左上/右下）补成 **4 个角**（右上：右移加宽、
顶边上移；左下：左移加宽、右缘不动，5:3 保持）。命中顺序仍是
手柄优先——指针不在任何手柄上时才开始平移图片。
**横向溢出（根因）：**`.row span { white-space: nowrap; }` 作用于行内
所有 span，裁剪行那段长说明（“绿框为 5:3 取景区：框内拖动移动，
拖角缩放；框外拖动平移图片”）拒绝换行，把整页顶出手机视口
（用户截图 IMG_4444.PNG）。修法：nowrap 只留给短标签
（`缩放`/`旋转`/`裁剪`，新 class `lbl`），说明文字正常换行；
`input[type=range]` 加 `min-width: 0`（flex 子项默认
min-width:auto 会拒绝缩到固有宽度以下、顶出行）；`body` 加
`overflow-x: hidden` 兜底。viewport meta 本来就有（`width=device-width`），
不用改；预览 canvas 与“板上当前壁纸”图本来就是 `width:100%`。
**校验方式：**本机无 headless 浏览器（无 chromium/firefox/
playwright/selenium），改用 node DOM-stub 架
（`test/test_page.js`，22 项）：把 `index.html` 的真实
`<script>` 在 vm 里跑起来，喂假图片、合成指针事件，断言四角
手柄 28×28、NE/SW 缩放的锚定边不动、离角 30 画布像素仍是缩
放（不是平移）、框内拖动移动、框外拖动平移；再静态审计 CSS
（viewport、nowrap 作用域、min-width、overflow-x、定宽 px）。
`wallpaper_server` 不用改。

### 4. 竖屏/横屏可行性：不在本版（另做评估）

### 5. Toast 顶部下滑：根因已定，六个子屏全修好
**根因（在 LVGL 8.3 源码里核实，`lv_indev.c` / `lv_event.c`）：**
- LVGL 8.3 在手势中途会**重新定向按下**：`indev_proc_press` 在
  无滚动时按当前触点重新找对象，从当前 act 对象出发
  `lv_indev_search_obj()`——它只能往**子对象**走，永远回不到
  祖先。所以顶部下滑一旦手指滑到某个可点子对象上（系统说明
  的文本框 y=60、壁纸下拉框 y=64），屏幕回调就再也收不到
  PRESSING，下滑条件（dy≥40）永远看不到。
- 重定向时旧对象收 PRESS_LOST、新对象收一个**全新的 PRESSED**；
  旧 Toast 处理在冒泡来的 PRESSED 上重新锁存手势起点，dy 归零
  （系统说明屏就是这么被重置的）。
- 顶条只有 24px，手指第一触点中心通常在边缘下 20–40px；且顶栏
  “返回菜单”按钮（8,6)-(138,46）盖住顶条左段，没有
  `LV_OBJ_FLAG_EVENT_BUBBLE` 的按下根本到不了屏幕回调；而松手
  时 CLICKED 仍发给该按钮（act 对象是粘性的），所以从按钮上起
  始的下滑会误导航回菜单。
**修法：**
- 顶条 24 → **48px**；手势起点只在真正的新按下时锁存
  （`if (!g_press_valid)`——重定向的 PRESSED 被忽略）；
  新增 `g_toast_swipe_opened` 旗标 + `toast_consume_swipe_open()`
  （下滑呼出时置位，每次新 PRESSED 清零），`goto_menu_cb` 在
  旗标置位时抑制导航并记一行日志。
- NES 列表屏补挂 Toast（v2.1 漏挂了它，旧的
  `lv_scr_act() != scr_nes` 守卫直接把列表屏排除在外——那是
  游戏列表屏，游戏进行时 LVGL 本来就不处理输入，不受影响）。
- 顶栏返回按钮、`mk_label` 的全部标签（已核对：没有任何事件
  回调挂在 `mk_label` 标签上）、系统说明文本框与内层标签、
  壁纸两个下拉框、设备详情刷新按钮与大文本框，全部加
  `LV_OBJ_FLAG_EVENT_BUBBLE`（或清掉 CLICKABLE）；其余屏已
  核对（网络屏状态行、NES 提示行、时间屏日历/滚轮顶在 y=110、
  启动/联网屏标题行，顶条区内无可点对象）。
- 旧规则不变：键盘打开或下拉框打开时不呼出、Toast 上滑收起、
  点外部收起。
**主机测试（`test/test_toast_screens.c`，44 项）：**六个子屏逐一
顶部下滑（400,10→70）呼出 Toast；从返回按钮起始下滑呼出且
不导航（抑制日志可见）；点返回按钮仍回菜单且不呼出；键盘/
下拉框阻挡、上滑收起、点外部收起（设备详情大文本框上点按）
全部通过。

### 6. 版本号 v2.2
`APP_VERSION` → `"v2.2"`，设备屏显示。

## v2.2 板上核对清单（新增）
1. 时间设置：日历下方有“年 − / 年 +”按钮，点“年 +”年份加 1、
   月日不变；2 月 29 日那年点“年 +”应变 2 月 28 日。
2. 时间设置：进屏时日历/滚轮跟当前系统时间；点“强制同步”
   成功后，日历/滚轮立即跟上新时间（不用重进屏）；同步失败
   时不乱变。
3. NES 游戏：进游戏后从顶部向下滑动，应**每次**都退出回游戏
   列表（以前时灵时不灵）；串口应有一行
   `[nes] swipe check: sy=... ly=... miny=... dt=...`。点按、
   横滑、底部起滑不应退出。
4. 网页上传（手机浏览器，约 390px 宽）：页面**无横向滚动**，
   裁剪行说明文字换行显示在框内；裁剪框四角手柄明显可见、
   手指能拖住（拖角缩放、框内拖动移动、框外拖动平移图片，
   三者不再串）。
5. Toast：系统说明、NES 列表、时间设置、网络设置、壁纸设置、
   设备详情六个屏，从顶部向下滑动都能呼出 Toast；从顶栏
   “返回菜单”按钮上起始下滑呼出 Toast 且**不回菜单**；点一下
   返回按钮仍回菜单；下拉框/键盘打开时下滑不呼出；Toast 上滑
   与点外部收起。
6. 设备屏版本号显示 **v2.2**。

## v2.1 新增（UI 优化批，2026-12-01）

本版在 v2.0.7 基础上只改 UI 与网页上传页；网络切换逻辑未动
（`src/mode_sm.c` / `src/wifi.c` 与 v2.0.4 一字不差，只删了三处
已被删按钮的 `lv_obj_clear_flag(g_conn_menu_btn, …)` 引用，另加
一个仅主机测试用的钩子 `wifi_sm_force_done()`，生产代码永不调用）。

### 1. 联网屏自动跳转
联网成功 → 立刻进首页；超时失败 → 显示失败原因 2 秒后进首页
（超时仍按 v1.6 关 WiFi/卸驱动）。“进入菜单”按钮已删。

### 2. 全局快捷栏（Toast，`lv_layer_top`）
- 呼出：从顶部 24px 条带向下滑动（≥40px、基本垂直）。收起：
  在 Toast 上向上滑动（≥40px），或点 Toast 以外任意处。
- 下拉框打开时或密码键盘可见时，顶部下滑不呼出 Toast（见下
  “实现细节”）。
- 内容（自左至右）：截图方式下拉框（隐藏Toast / 保留Toast，默认
  隐藏Toast）→ 截图按钮 → 首页时间/日期位置下拉框（不显示 / 居中 /
  左下 / 右下 / 顶部，默认居中）→ 网络状态行（无网络 / 已连接 <ssid>）
  → 日期+时间行（1 秒刷新）。第二行是提示行。
- 截图方式“隐藏Toast”时：先藏 Toast → `lv_refr_now()` 强制刷新
  帧缓冲 → 截图 → 若原来开着则恢复 Toast。
- 位置选择存 `/data/wallpaper/ui.conf`（`time_pos=N`、`shot_hide=N`），
  断电不丢，重启后生效。
- 实现细节（主机测试已验证）：
  - LVGL 没有全局 indev 钩子（`lv_indev_add_event_cb` 不存在），
    所以每个屏幕各挂一个手势回调；NES 屏不挂（游戏时无 Toast）。
  - **PRESSED 时刻锁存**：LVGL 在 PRESSED 事件之后才给旧焦点发
    DEFOCUSED 关下拉框——若在滑动中途才查“下拉框是否开着”，会
    误判为已关而放行 Toast。实现在 PRESSED 时把“是否被挡”锁存，
    整个手势都用锁存值。
  - 已知限制：一次触摸若落在某个可点控件上（顶栏返回、扫描列表
    行、环卡片），事件归该控件，屏幕回调收不到——既不呼出也不收
    起 Toast；Toast 开着时点按钮会执行按钮动作且 Toast 保持打开；
    在菜单屏顶部下滑可能让环轻微转动几度，松手后吸附回位。
- 各屏右上角的截图按钮已全部移入 Toast（顶栏不再有截图按钮）。

### 3. 首页手势
- 点屏幕**不再**进菜单。进菜单唯一方式：从右边缘 40px 内（x≥760）
  起始向左滑动（≥60px、基本水平）。
- 点首页其他位置 → 底部提示“从右边缘左滑进入菜单”，3 秒后消失。
- 位置选“不显示”时，点一下还会临时显示时间/日期（居中），连同
  提示一起 3 秒后消失。

### 4. 首页时间/日期样式（无真模糊）
LVGL 8.3 软件渲染没有背景模糊——时间/日期背后改用半透明深色
圆角底衬（scrim，黑色 50%）+ 文字阴影（黑 63%，+2,+2 偏移）。
底衬随位置选项移动（居中/左下/右下/顶部状态栏横排）。

### 5. 菜单环放大（首次尝试，数字可调）
- 顶栏“菜单”标题与底部触点坐标读数已删。
- 环中心仍 (400,258)；半径 150 → **175**；卡片 116×60 → **100×52**；
  中心圆盘 180×100 → **160×90**。拖动旋转、吸附、点卡片打开、
  点中心进入，均保持。
- 提示文字移到 y=10（环放大后顶部卡片上沿到 y≈57，旧位置会重叠）。
- 若用户发截图反馈中间/右侧按钮重叠，调 `src/ui_menu.c` 里的
  `RING_R` / `RING_CARD_W` / `RING_CARD_H` 三个常量即可。

### 6. 网络屏热点列表收窄
热点列表宽 760 → **600**，居中（x=100），高保持 170。键盘打开/
关闭两种布局都已改（`src/ui_net.c` 三处）。

### 7. 网页上传状态显手动连接地址
网页上传（AP）模式下，壁纸屏状态行追加“手动连接：http://<实时
wlan0 地址>:8080”（`getifaddrs` 实时读 wlan0 IPv4，绝不写死；
本机实测为 192.168.10.1）。保留 :8080——上传服务器只监听 8080，
裸 IP 只靠 captive-portal 跳转，不可靠。

### 8. 时间设置改日历
年/月/日三个滚轮 → `lv_calendar`（点某天即选，内置上/下月切换，
初始月 = 当前月）。时/分滚轮保留（0–23，24 小时制）。点“设置时间”
用 `date -s "YYYY-MM-DD HH:MM:00"` 应用日历日期+时分，成功后日历
与滚轮刷新为新系统时间。无 RTC，“断电不保存”提示保留。
**主机测试抓到的真 bug（已修）：**日历的 VALUE_CHANGED 事件由子
btnmatrix 发出再冒泡到日历，`cal_value_cb` 原先用
`lv_event_get_target()` 拿到的是 btnmatrix、错当成日历传给
`lv_calendar_get_pressed_date()`，板上点日期会崩溃——已改为
`lv_event_get_current_target()`（见 `src/ui_clock.c` 注释）；其余
`lv_event_get_target` 用法已逐一核对（列表按钮/下拉框的事件都发
给自身，目标就是本对象，无此问题）。

### 9. 网页上传页（`wallpaper_server` + `www/index.html`）
- 流程：载入图片 → 旋转 → 选裁剪区 → 确认 → 发送。裁剪区自由
  拖动/缩放，但长宽比锁定 5:3（800×480）；旋转：90° 步进按钮 +
  0–359° 任意角度滑杆（两者同步，旋转后按包围盒重算适配）。
  最终 POST 与以前完全一致：800×480 BGRA TRUE_COLOR（1,536,000 字节）。
- 新增截图管理（服务器新接口，见 `web_src/README.md`）：
  `GET /screenshots`（只列 BMP，最新在前）、`GET /screenshot?name=…`
  （看图）、`DELETE /screenshot?name=…`（删 BMP 及其 .ppm 兄弟文件）。
  页面上缩略图懒加载，点开看原图，每项有删除按钮（先 `confirm()`）。
- 校验方式：x86 同源测试构建（本机无 qemu-arm）——同一份源码编
  x86 版跑在 18080 端口，用假截图目录实测全部端点（遍历攻击、
  `%00` 截断、404/400、删除兄弟 .ppm、上传 1,536,000 字节等全过）；
  ARM 版只做静态核验（ARM ELF、静态、strip、零 clone3）。
  **板上首次运行请确认 `/screenshots` 对真实 `/data/screenshots`
  生效。**
- 注意：缩略图直接 serves 完整 BMP（约 1.15MB 一张，未做服务端
  缩小），截图多时手机流量下列表加载较慢。

### 10. 壁纸列表含截图
壁纸屏左侧本地列表除壁纸文件外，还列 `/data/screenshots` 下的
`.bmp`（最新在前，最多 64 条，标 `[截图] ` 前缀；`.ppm` 不列）。
点截图可预览（24 位 BMP → truecolor 小加载器，按 JPG/PPM 同样
方式缩放），“设为壁纸”与本地文件完全一样。截图不在
`WALLPAPER_DIR` 内，**不计入 F 的 50 文件上限、永不被清退**；
预览快照走 `/data/wallpaper/preview_snapshot.bmp`。

### 11. 系统说明屏
环菜单“通讯调试” → **“系统说明”**。新屏用滚动文本列出各功能
简明用法：开机与联网、首页手势与快捷栏、菜单、网络设置、壁纸
设置与网页上传、时间设置、NES 游戏（现状）、截图。**无重启按钮**
（重启按钮 + 自启动设置已由用户推迟到以后版本）。

### 12. 版本号 v2.1
`APP_VERSION` → `"v2.1"`，设备屏显示。

## v2.1 板上核对清单（新增）
1. 联网成功立刻进首页；超时显示原因 2 秒后进首页。
2. 顶部下滑呼出 Toast；下拉框/键盘打开时不呼出；上滑与点外部收起。
3. Toast 里截图：选“隐藏Toast”时截出的图里没有 Toast；选“保留Toast”时有。
4. 位置下拉框五档逐一切换，重启后仍是所选位置。
5. 首页点一下只出提示不进菜单；右边缘左滑进菜单；“不显示”时点一下临时显示 3 秒。
6. 菜单环：拖动旋转、松手吸附、点卡片打开、点中心进入；截图看中间/右侧按钮是否重叠。
7. 网络屏热点列表居中 600 宽；点热点输密码键盘正常。
8. AP 模式下壁纸屏状态行有“手动连接：http://192.168.10.1:8080”。
9. 时间设置：日历点选日期 + 时分滚轮 → 设置时间 → 系统时间变了，日历/滚轮刷新。
10. 网页上传：旋转（按钮+滑杆）与 5:3 裁剪 → 上传成功 → 壁纸更新；截图列表能看能删。
11. 壁纸列表里有 `[截图] …` 项，点开预览正常，“设为壁纸”生效。
12. 系统说明屏能打开，文字完整无截断；设备屏版本号显示 v2.1。

注意：`dhcp_server` 必须已是 v2，否则手机仍拿不到地址（见 DHCP 一节）。
**但在重装之前可以先试一个不用重编的办法：**见 DHCP 一节末尾的
“立即 workaround”——`ip addr` 显式加 broadcast 后直接重测手机。

## 用户板上反馈（2026-12-01 01:57，v2.0.3 上测出）

- **网页上传已通：**手机连上 V3s-AP 自动跳转上传页，图片上传成功。
- **新需求：上传成功后直接更新为系统壁纸**，不用用户再去本地列表
  里设定（目前上传完壁纸不变，必须进本地列表点“设为壁纸”才生效）。

## 用户板上反馈（2026-12-01 01:57，v2.0.3 上测出）—— 切换/扫描/重启模块 rmmod 超时

- AP→客户端切换、扫描热点、重启网络模块三处都 rmmod r8723bs，
  全部撞上 8 秒卸载超时（rmmod 卡住，疑似 D 状态，`rtw_ndev_uninit`
  里出不来），切换从未完成。
- 用户提问：切换 AP↔客户端一定要卸载/重装驱动吗？有没有更好的
  办法？常见做法是什么？
- 用户决定（02:00）：“一起改，v2.0.4 里加上免卸载切换”（软切换为
  主、rmmod 只作回落；v2.1 规范相应改掉）。
- 用户补充参考（02:02，Grok）：V3s + RTL8723BS 切模式不用卸载驱动；
  流程是杀旧守护进程 → `ip link set wlan0 down` → `ip addr flush
  dev wlan0` → `ip link set wlan0 up` → 起新守护进程；hostapd /
  wpa_supplicant 启动时自己置模式，连 `iw set type` 都不用。
  FriendlyELEC 的板子就是这么做的（`turn-wifi-into-apmode yes/no`
  包装脚本）。参考全文见 `~/workspace/build/v2_0_4_followup_notes.md`；
  其中“什么时候仍建议重装驱动”一节截图被截断、内容未知，以板测为准。

## 根因（v2.0.4 新增：上传不自动更新壁纸）

**采用逻辑只在时间屏分支里。**v2.0.3 的上传采用检查写在
`ui_poll_cb` 的 `scr_time` 分支里，只在时间屏显示时才跑。而整个
上传流程都在壁纸屏上（点“网页上传”→ AP 开 → 手机上传 → 点“退出
上传”→ 切回客户端），切换过程从不换屏——上传落盘后没有任何一个
tick 去看它，直到用户恰好回首页才可能采用；而且壁纸屏本身没有任何
反馈（预览不变、状态行不变），用户自然认为“没更新”，只好去本地
列表手动设。

**不是 mtime 比较错了。**v2.0.3 的比较（上传 mtime > CURRENT mtime
才采用）本身是对的，v1.9 的防回退意图也在；问题纯粹是检查跑的
位置不对——它只在时间屏跑。另外一个小毛病：`last_web_mtime` 在
`wp_set_current()` 之前就更新，采用失败一次就再也不重试。

**修复（本版）：**采用检查抽成 `wp_upload_watch_tick()`，每个
200ms tick 都跑，与当前是哪个屏无关（见“本版改了什么”）。上传落
盘后 ~200ms 内就被采用：复制进 CURRENT（唯一可信源不变）、时间
屏背景和壁纸屏预览一起重载、状态行显示“网页上传成功，已设为系统
壁纸”、串口记一行 `web upload adopted as current wallpaper`。
CURRENT 是文件，AP→客户端切换（驱动重装）碰不到它，所以采用能
挺过切换。比较改用纳秒精度 `st_mtim`：同一秒内连传两张，第二张的
mtime 只大 1ns，秒级比较会漏掉它。失败只记一次日志、不每 tick
重试；重传一张新图（新 mtime）会再试一次。

## 根因 / 设计（v2.0.4 第二阶段新增：软切换——主路径不再卸载驱动）

**为什么不用卸载：**模式切换只需要换接口类型，不需要换驱动。
8723BS staging 驱动的模块退出路径本身有 bug——`rtw_ndev_uninit`
等 cmd 线程 / 未完成的状态，没有超时，AP 模式下尤其容易卡住
（D 状态，只能断电重启）。v2.0.3 的做法是每次切换都 rmmod，正好
每次都撞这个 bug；避开 rmmod 就避开了 bug。标准做法（OpenWrt、
Android、NetworkManager、FriendlyELEC 的 `turn-wifi-into-apmode`
脚本）都是驱动常驻，只翻接口类型。

**主流程（Grok 参考，用户 2026-12-01 02:02 认可）：**
杀旧模式守护进程（离 AP：hostapd/dhcp_server/captive_portal/
wallpaper_server；离客户端：wpa_supplicant/udhcpc）+ 删 socket →
`ip link set wlan0 down` → `ip addr flush dev wlan0` →
`ip link set wlan0 up` → 起新模式守护进程（客户端：
wpa_supplicant + udhcpc；AP：hostapd + dhcp_server + captive_portal
+ wallpaper_server，地址仍是显式广播 `192.168.10.1/24 broadcast
192.168.10.255`）。**`iw set type` 不在主流程里**——hostapd /
wpa_supplicant 启动时自己置模式。

**核验 + 纠正（每步都记日志，失败一步就点名）：**
起完守护进程后用 `iw dev wlan0 info` 核验类型（客户端要 managed，
AP 要 AP），记 `mode: type now <managed/AP>`。守护进程没置对类型
时，只纠正**一次**：杀该守护进程 → down → `iw dev wlan0 set type
managed/__ap` → up → 重起守护进程 → 再核验。仍不对才走回落。
AP 方向纠正时地址要重加一次（down 会丢地址）。

**回落（只用一次）：**软切换任何一步失败（守护进程杀不掉、wlan0
没出现、纠正后类型仍不对、切完连不上/扫不到），记
`mode: soft switch failed (<原因>), falling back to driver reload`，
走一次 v2.0.3 的 rmmod 重装路径（MS_RESET，后台 rmmod + 8s/5s
超时 + 各重试一次 + 静默窗口）。回落也失败则按 v2.0.3 的方式
verdict 命名原因；**第二次软失败不再回落、不循环重装**（每轮切换
最多一次 rmmod）。

**扫描热点 / 重启网络模块：**同样先软重置（杀 wpa/udhcpc →
down → flush → up → `iw set type managed` + 核验，**不自动重连**，
与 v1.9.2 的重启语义相同），失败才走一次驱动重装。扫描在
managed 模式下直接扫，不再先重装。

**静默窗口的变化：**`g_wifi_quiet` 现在切换一开始就打开（ms_begin），
作用是**暂停探测**——接口翻动期间并发的 `iw`/`wpa_cli` 同样可能
楔住驱动；客户端等待开始探测时就放开。软路径上它只是探测暂停
（没有 rmmod 在跑）；重装回落时它才是 v2.0.3 的驱动重置防护。
各状态预算现为：STOP_OLD 8s、SOFT 10s、RESET 40s（回落）、AP_IP 5s、
AP_HOSTAPD 15s、AP_SERVICES 20s、CLIENT_START 15s、CLIENT_WAIT 20s。

## 根因 / 设计（v2.0.5 新增：壁纸预览等比缩放）

**现状（v2.0.4 代码实测）：**预览框是 `lv_img` 360×190（壁纸屏
420,224），图源与时间屏共用同一个描述符 `g_wp_dsc`（800×480）。
LVGL 按 800×480 原尺寸画，框里只显示左上角 360×190，图的其余
部分看不到——预览根本没法用来挑图。

**附带的隐患（本版一并修掉）：**本地列表点选时，旧代码调
`load_truecolor(preview_tmp.truecolor)`，它会 `free(g_wp_px)` 再把
预览图载入 `g_wp_px`——预览在内存里覆盖了时间屏壁纸的像素。
`wp_list_btn_cb` 上面的注释写着“preview ONLY -- never touches the
time-screen wallpaper”，实际并不成立（磁盘上的 current.truecolor
没动，回家时若从磁盘重载能恢复，但内存里的像素已被换掉）。

**修复：预先缩放到独立预览缓冲，不用 `lv_img_set_zoom`。**
- 独立缓冲 + 独立描述符：静态 `g_wp_preview_px`（360×190×4 =
  273,600 字节）+ `g_wp_preview_dsc`，与 `g_wp_px` / `g_wp_dsc`
  完全分开。预览再也不碰时间屏的像素，上面那个隐患一并消失。
- 单一入口 `wp_preview_show(path)`：jpg 用现有 `jpg_to_truecolor`
  解到草稿文件 `preview_tmp.truecolor`；.truecolor 用新加的
  `load_truecolor_into()` 读到调用方缓冲（不替换 `g_wp_px`）→
  缩放进预览缓冲 → 预览 img 的 src 指向预览描述符。三路预览
  （本地点选、随机下载完成、网页上传采用）都收敛到这一个函数；
  时间屏继续用 `g_wp_dsc` 800×480，一点没动。
- 等比适配（fit，不裁切）：`scale = min(1.0, 360/src_w, 190/src_h)`。
  标准 800×480 图 → 317×190，水平居中（左右各留约 21px，露出屏
  背景当留白）。比框小的图不放大，居中原尺寸显示。
- 重采样用区域平均（box filter）：每个输出像素取源图对应
  footprint 内像素的平均值。317×190 输出、每点约 6 个源像素，
  计算量可忽略；2.5 倍缩小下比最近邻取样少闪烁、少锯齿。
- 不用 `lv_img_set_zoom` 的原因：它每次重绘都要对 800×480 源图
  重采样（软件渲染最近邻，画质差、每帧耗 CPU；v2.0.3 已证实这块
  屏上重绘开销敏感），且 pivot/居中换算容易错。预缩放只在预览
  内容变化时跑一次，之后预览对 LVGL 就是一张普通 1:1 小图。
- 实现细节：预览缓冲固定按 360×190 分配，但缩放后的图按实际尺寸
  紧密打包在缓冲开头（stride = 缩放后宽度）；描述符的
  `w/h/data_size` 按实际缩放后尺寸填（317×190）；img 对象按缩放
  后尺寸设置、在 360×190 区域内居中对齐，留白直接透出屏背景，

## 根因 / 设计（v2.0.6 新增：壁纸 A/B/C/F 存储）

**现状（v2.0.5 代码实测，`wallpaper.c:343-346`）：**每次随机下载
都以时间戳存两份文件——`picsum_<ts>.jpg` + `picsum_<ts>.truecolor`
（约 1.53MB），永不删除。按 5 分钟自动更新算，一天约 440MB；一
个月约 13GB——卡一共才 14.7GB，真的会满。用户 2026-12-01 11:37
确认按 A/B/C/F 方案做。

**方案（用户定稿）：**A 系统壁纸、B 网络壁纸缓存、C 预览框、F 本
地库。网络更新时写 B 和 C，来源设成网络才同步到 A；网页上传时存
F，同时更新 A 和 C；左侧选本地图只动 C，点“设为壁纸”才同步 A；
新增“保存网络壁纸”按钮，把 B 里的图存进 F。

**关键实现规则：数组放磁盘上，不放内存里。**板子一共 64MB 内存，
一张 800×480×32bit 图就是 1.5MB，F 稍大就撑爆。所以四个“数组”
= 磁盘文件 + 文件名列表；内存里只留正在显示的两张：A（`g_wp_px`，
1.5MB，已有）和 C（预览缓冲，273KB，v2.0.5 已有）。B、F 只存文件
路径，用到时再解码。大小定稿：

- **A = 1 张。**系统壁纸天生就是一张，不用数组。磁盘上就是现有
  的 `current.truecolor`，内存里就是 `g_wp_px`；写入口仍是
  `wp_set_current()`，预览路径永远不写它。
- **B = 1 张，只存 JPG**（v2.0.7 改：环形 10 张已删，见下）。固定文件
  `/data/wallpaper/net/current.jpg`，每次下载都覆盖它，约 30KB
  （picsum 800×480 实测 33KB）。存 JPG 不存 `.truecolor`；解码到预览 /
  应用时现成有路（`jpg_to_truecolor` + `wp_preview_show` /
  `wp_set_current`）。下载线程不再写任何 `.truecolor` 文件，不再解码
  （解码在 UI 线程按需做）；下载失败时删掉半截文件。
- **C = 1 张 + 预览快照（v2.0.7 新增）。**预览框一次只显示一张，就是
  v2.0.5 那个缓冲；三路预览收敛在 `wp_preview_show()`。**快照规则：**
  预览一张图时，先把原文件原样拷到暂存
  `/data/wallpaper/preview_snapshot.tmp`，再从暂存文件解码/缩放进预览
  缓冲，成功后把暂存改名成快照
  `/data/wallpaper/preview_snapshot.jpg`（或 `.truecolor`，与原图同扩
  展名）。预览失败时暂存被删、旧快照不动；新下载覆盖 B 时快照也不受影
  响。**“设为壁纸”和“保存网络壁纸”永远以快照为准**（`g_wp_preview_snap`），
  不读原图路径——预览了哪张图，应用/保存的就是哪张。快照每次预览都
  被覆盖，它永远代表“当前正在预览的那张图”。快照文件不进 F 列表、不
  算 F 上限。
- **F = 上限 50 张**，就是 `/data/wallpaper/` 目录本身。成员：网
  页上传（`upload_<ts>.truecolor`，1.5MB/张）+ 保存网络壁纸
  （`saved_<ts>.jpg`，约 30KB/张）+ 旧的 `picsum_*.jpg`（保留，
  算在上限里）。最坏全是上传的也就 75MB，卡上完全放得下。满了自
  动删最旧的（按 mtime），状态行提示“本地已满，已删除最旧一张”。
  同一秒内多次保存，文件名加 `_1`、`_2` 后缀防撞。
- **左侧列表只列 F：**`net/` 子目录里的 B 文件不进列表；草稿
  `preview_tmp.truecolor`、上传中转文件 `wallpaper.truecolor`、
  系统壁纸 `current.truecolor`（A）也不进列表。

**流程（三条，下载函数手动随机与自动更新共用同一个）：**
- 网络更新：下载 jpg → B（`net/current.jpg`，覆盖）→ C 预览
  （`wp_preview_show`，先拷快照再解码）。来源=网络且是自动更新时，
  A ← B（`wp_set_current` 解码 B 的 jpg 进 CURRENT）；手动点“随机
  壁纸”永远只预览（`g_wp_random_apply=0`，v1.9 语义不变），来源=本
  地时 A 不动。
- 网页上传：v2.0.4 自动采用不变（`wp_upload_watch_tick` 仍在每个
  tick 检查），外加一步：采用成功后把上传文件拷一份进 F
  （`upload_<ts>.truecolor`），并刷新左侧列表；F 保存失败不影响
  采用本身（只记日志）。
- 左侧选本地图 → C（先拷快照再解码）；点“设为壁纸” → A
  （`wp_set_current`，读快照）。“保存网络壁纸”按钮在预览框下方；
  只有当前预览来自 B 时可用（否则置灰，点按提示“已在本地”），点按
  把快照拷进 F、刷新列表、状态行确认；预览的文件已经在 F 里时绝不
  重复存。

**一次性迁移（首次运行本版，进壁纸屏时跑一次）：**删掉可再生的
`picsum_*.truecolor` 缓存文件（它们的 jpg 还在，解码可再生，算进
F 上限）；v2.0.6 的环形残留 `net/net_00.jpg` … `net/net_09.jpg`
也一并删掉（v2.0.6 没上过板，正常不会有；新 B 文件
`net/current.jpg` 不带 `net_` 前缀，绝不会被误删）；
`upload_*` / `saved_*` 等用户文件绝不动，只通过 F 上限淘汰。删了
几个记一串口日志。

**v2.0.6 的已知边界已修掉：**预览着某张 B 图时，若自动更新把它
覆盖了，再点“设为壁纸”会应用成新图——v2.0.7 起应用/保存都走预
览快照，预览了哪张就是哪张，与 B 文件是否被覆盖无关。
  无需另填色。

---

## 用户板上反馈（2026-12-01，v2.0.2 上测出）

- A. 输 WiFi 密码时光标有时乱跳。
- B. 壁纸设置左侧列表看起来一直在强制刷新。
- C. 网页上传切回客户端并连上后，点“随机壁纸”先报“无网络：请先联网
  再点随机壁纸”，下载却照常跑，跑完又显示“随机预览已就绪”。
- D. 环形菜单旋转感觉一直在强制刷新、跟不上手指；壁纸左侧列表有时会
  出现在菜单页上（重影）。
- 00:24 补充：重启 + 删掉所有已保存截图再跑，光标乱跳 / 一直刷新感
  觉“好一些”（未全好）——截图可能是部分原因。
- 00:27/00:52：手机连 V3s 热点拿到 169.254.60.185 / 169.254.244.118
  （APIPA），两部不同手机都一样——DHCP 没回答。手动开 AP（2026-11-30
  00:07，开放式）曾正常拿到 192.168.10.20。
- 00:58：板上 `ps | grep dhcp_server` 无进程，`cat /proc/net/udp`
  却显示 UDP 67（0x0043）在监听（inode 3422）。
- 01:00：串口日志有 `[08:40:52] OFFER 192.168.10.20 to 42:21:f5:45:0e:d6`
  ——服务器活着且发过 OFFER；`ls -l /proc/*/fd/* | grep 'socket:[3422]'`
  无结果（inode 是旧快照里的，重启后会变）。
- 01:02：板上日志：手机关联 → DISCOVER → 服务器每约 2 秒 OFFER 一次
  → 从无 REQUEST/ACK → 手机 disassoc（reason 8）重连，循环。
- 00:37：AP → 客户端切换时驱动卸载卡住：`正在切换：卸载驱动…` /
  `RTL8723BS: module exit start` / `rtw_ndev_uninit(wlan0)`，久久不动。
- 00:40（用户提问）：卸载顺序是不是该和 safe_reboot 一样——先删文件、
  杀进程，再卸 .ko，再装 .ko、起进程？safe_reboot 里的 8723 操作这里
  不能用吗？
- 01:22（Grok 分析）：`ifconfig wlan0` 显示 inet 192.168.10.1、
  Bcast:0.0.0.0、RX 18 / TX 0、RX bytes 0。Grok 说 Bcast 错了（应为
  192.168.10.255），会破坏广播（含 DHCP）。
- **01:27（板上实证，推翻了之前的判断）：**`ip addr show wlan0`
  显示 `inet 192.168.10.1/24 scope global wlan0`——**没有 `brd`**。
- 00:29（新功能）：设备详情屏显示程序版本，如“程序版本：v2.0.3”。

---

## 根因（逐条，带实测证据）

### A/B/D —— 重绘风暴：首要嫌疑人已证伪，真凶是两处

**1. `g_need_repaint` 旗标不是原因（已证伪）。**
v2.0.2 的旗标只在 `wifi_reset_driver()` 和启动 SM 里置位，`ui_poll_cb`
同一 tick 内消费并清除。宿主机实测（真实 LVGL 8.3 + 真实 App 代码，
`test/test_repaint.c`）：置位一次 → 恰好 1 个全屏窗口（384,000 像素），
之后 10 秒空闲 0 像素；菜单空闲 10 秒 0 像素。fbcon 解绑是一次性 sysfs
写，也不可能让光标乱跳。**首要嫌疑人排除。**

**2. 真凶一：壁纸屏状态标签每 tick 重写（测出 1,747,896 像素/10 秒）。**
`ui_poll_cb` 的壁纸屏分支在 `mode_sm_active() || g_ap_on ||
mode_sm_has_fail()` 时**每 tick**调用 `lv_label_set_text(g_wp_status,
ms)`；LVGL 的 `lv_label_set_text` 无条件失效重绘（`lv_label.c:90`）。
宿主机实测：一次真实失败的 AP 切换后挂起，壁纸屏空闲 10 秒 =
**1,747,896 像素，50/50 个非零窗口，最大单窗 180,876 像素**——其中
`(10,170)-(789,210)` 的 31,980 像素窗口每 tick 重复，正是状态标签本身
（(20,180)，宽 760，换行）。这就是 B“列表一直在强制刷新”的感觉：
标签每 200ms 重绘一次，视觉上整个壁纸屏都在抖；A 的光标乱跳同源
（同一 tick 循环在跑）。**修复后实测：壁纸屏挂起失败状态 10 秒 =
148,896 像素，仅第 1 个窗口有内容（4 个按钮恢复 + 失败文字写一次），
之后 0 像素。**

**3. 真凶二：环形菜单每拖一步全屏重绘（测出 7,680,000 像素/一次 70°
拖动）。**
`test/test_drag_probe.c` 逐项二分 `ring_layout()`：`set_pos` 12,064
像素；zoom/opa/border/bg 各 5,700；标签 opa 2,380；中心文字 8,280；
**`lv_obj_move_foreground(card)` 每调一次 = 384,000 像素（整屏）**。
原因在 LVGL 8.3 源码：`lv_obj_move_to_index()` 结尾调
`lv_obj_invalidate(parent)`（`lv_obj_tree.c:184`）。旧 `ring_layout()`
每拖一步、每 snap 一步都对靠近顶部的每张卡调它 → 一次 70° 拖动
**7,680,000 像素 = 20 个整屏**（100 次 flush）。这就是 D“旋转跟不上
手指”。**修复后实测：同一拖动 1,029,133 像素，131 次 flush，最大单窗
13,286 像素，最大单步 68,635 像素。**z 序现在只在 `build_menu()` 里
设一次（卡片不重叠：相邻中心约 129 像素，卡宽 116 像素，绘制顺序只
是外观问题）。

**4. D 的“重影列表”：LVGL 可见性查无此物。**
宿主机实测：菜单页上 `scr_wp` 的后代可见数为 0（含下拉框打开的情况）。
重影大概率是第 2、3 条重绘风暴的视觉残留（全屏失效 + 标签抖动），而
非父子关系错误。菜单卡与壁纸列表已确认是各自屏幕的子对象。

**5. 截图：删截图“好一些”无法用代码证实，但目录确实无上限。**
截图存 `/data/screenshots/screenshot_%Y%m%d_%H%M%S.bmp` + `.ppm`，
每点一次约 2.3MB（BMP 1,152,054 字节 + PPM 1,152,015 字节），**无上限、
无轮换**。代码里没有任何 poll tick 或进屏代码扫描/列举/统计该目录
（`opendir` 只在启动时对壁纸目录，`ui_poll` 只 `stat()` 当前壁纸文件），
所以“目录扫描拖慢 poll 循环”的说法**代码不支持**；00:24 的改善是
重启 + 删除同时做的，无法区分。但截图保存是 UI 线程同步写 TF 卡
（阻塞），目录无上限增长本身就是隐患。**本版加了可证明的防护：**
启动时打一条日志（截图文件数 + `/data` 剩余 MB），每次保存前只保留
最新 20 对（40 个文件），删旧的。板上核对清单里有“截图数 / 剩余空间”
两项，看症状是否随截图积累复发。

### C —— 陈旧的 `g_wifi_ok` 旗标

随机壁纸按钮的门用缓存旗标 `g_wifi_ok` 判断，而模式切回的成功路径
从不把它置 1；下载线程只管跑 curl，不看旗标——所以先报“无网络”，
下载又照常跑，两条消息自相矛盾。更糟的是 `wifi_connect_saved_inner()`
的两条成功路径（复用 / 等待）也都不置 `g_wifi_ok=1`，旗标在任何“连上”
的路径上都可能陈旧。
**修复：**按钮门改为查**实时状态**（wlan0 up + `wpa_state=COMPLETED` +
有 IP，复用 `wait_wifi_connected()` 同一套探测，即 `wifi_live_connected()`），
旗标为 0 时先实测，实测连上就顺手修复旗标（`g_wifi_ok=1` + ssid）。
门说没网，下载就不启动；下载启动了，门一定通过过。另：
`wifi_connect_saved_inner()` 两条成功路径都置 `g_wifi_ok=1`；
自动更新触发时若缓存旗标为 0 也先实测，离线则等下一个周期。

### DHCP —— 服务器发了 OFFER，但包从没离开板子（广播地址缺失）

时间线（按板上证据）：
1. 两部手机都 APIPA → 不是客户端问题，是板侧 DHCP 不回答。
2. 00:58 的 `ps` 无进程 + UDP 67 在监听 → 一度怀疑旧 socket 占着
   67、新服务器 bind 失败（EADDRINUSE）后静默退出（`dhcp_server &
   sleep 1` 返回 0，App 以为起了）。
3. 01:00 的串口日志推翻了“服务器没跑”：服务器活着，OFFER 192.168.10.20
   发给了手机（MAC 42:21:f5:45:0e:d6），手机仍停在 169.254.x。
   00:58 的 `ps` 很可能是在另一时刻（客户端模式 / 两次重启之间）拍的，
   不能当作“服务器从没跑过”。
4. 01:02 的日志模式：手机关联 → DISCOVER → 服务器每约 2 秒 OFFER →
   从无 REQUEST/ACK → 手机 disassoc（reason 8）重连，循环。手机设了
   DHCP 广播旗标（0x8000），旧服务器按旗标把 OFFER 发到**定向广播
   192.168.10.255**（`dhcp_server.c` 里 `bcast_ip` 硬编码，不是
   255.255.255.255——之前口径有误，这里纠正）。当时提出的解释是
   WPA2/GTK（见下，已降级为未证明）。
5. **01:27 板上实证，改写了根因：**`ip addr show wlan0` 显示
   `inet 192.168.10.1/24 scope global wlan0`——**没有 `brd`**。正常
   接口应为 `inet 192.168.10.1/24 brd 192.168.10.255 scope global wlan0`。
   所以 IFA_BROADCAST 是 0.0.0.0（和 `ifconfig` 的 Bcast:0.0.0.0 一致，
   不是显示假象）。**`ip addr add 192.168.10.1/24 dev wlan0`（BusyBox
   ip + 内核 5.2.0）没有自动补广播地址。Grok 是对的。**

**修正后的机制（01:27）：**
没有 192.168.10.255 的广播路由，内核把 OFFER 的目的地址当成普通
链路上主机，**对 192.168.10.255 发 ARP，等不到回答，就把已排队的包
静默丢掉**。`sendto()` 返回成功，只说明包进了队列——**日志里没有
"send OFFER failed" 证明不了包离开了板子**。之前“sendto 成功了所以
广播路由没问题”的说法是错的，这里纠正。TX packets:0 同样不可靠：
RX 显示 18 个包却 0 字节，真实包不可能 0 字节——该驱动的 netdev 统计
就是坏的，TX:0 证明不了“没发过”。
**结论：广播地址缺失这一条，就足以解释“OFFER 记了日志、手机永远
收不到”。**

**WPA2/GTK 理论降级为未证明、次要。**
01:02 曾提出：WPA2 AP 下广播帧用 GTK 加密，8723BS staging 驱动的 AP
模式 GTK 路径是坏的（与 pertid AP bug 同类），手机解不开广播 OFFER。
这个理论现在**不再作为原因呈现**：广播路由缺失已能完整解释故障，
GTK 路径是否也坏**没有证据**。它只在一种情况下重新成为嫌疑：显式
广播 + 单播服务器都装好后，WPA2 仍失败、而开放式 AP 能通（见清单
末尾）。在此之前不要再提它当原因。

**修复（两处，互为备份）：**
- **主修复——接口显式广播（MS_AP_IP）：**`ip addr add 192.168.10.1/24
  broadcast 192.168.10.255 dev wlan0`。`scripts/start_ap.sh`、
  `scripts/S99ap` 三处同改。这是治本：接口有了正确的 brd，广播
  OFFER 就能正常发出。
- **旁路修复——dhcp_server v2 单播（源码在仓库 `tools/dhcp_server/`）：**
  `send_reply` **永远单播**，广播分支已删；发给 `ciaddr`（若有）否则
  `yiaddr`。单播根本不走广播，广播地址缺不缺失都无所谓。每次记日志
  `reply via unicast <ip> (bcast flag ignored)`；DISCOVER 记广播旗标
  `DISCOVER from <mac> bcast=1/0`。**关键细节：单播前装静态 ARP。**
  手机还没拿到 yiaddr，不会回 ARP，直接 `sendto(yiaddr)` 会 ARP 失败。
  每次发 OFFER/ACK 前用 ioctl SIOCSARP（`struct arpreq`，`ATF_COM`，
  `arp_ha = chaddr`，`arp_dev = wlan0`）装 `(yiaddr -> chaddr)` 静态邻居；
  ioctl 失败记日志并回退到 `arp -s <ip> <mac>`（system()，返回值记日志）。
  同一 IP 后来分给不同 MAC 时覆盖旧条目。没用 AF_PACKET 裸 socket，
  改动最小。日志补全：DISCOVER / OFFER / REQUEST / ACK 四步都有时间戳；
  启动时记 `dhcp_server: bind 0.0.0.0:67 ok` 或 `bind failed: ...`；
  全部行同时镜像到 `/tmp/dhcp.log`（App 的租约监视就读它）。
  DHCP 回复的 option 28 仍带 192.168.10.255（用 `bcast_ip`，未动）。
- **App 侧（mode_sm.c）：**起 dhcp_server 前，若 UDP 67 已被占，先用
  **新鲜** inode（每次从 `/proc/net/udp` 现读，不能用旧快照的 inode——
  00:58 的 inode 3422 到 01:00 已无主）找 owner 并杀掉，记
  `mode: UDP 67 held by pid=<n> (<comm>), killing`；杀不掉则 verdict
  `DHCP 端口被占（UDP 67 被旧进程占用）`。起完验证**活着且在监听**
  （pidof 不够——进程活着不等于绑上端口）：`alive=1 listening=1`
  才算过；失败重试一次，再失败 verdict 命名 `DHCP 未起来`，不报成功。
  AP 状态行显示 DHCP 状态：“热点已开，DHCP 运行中” / “DHCP 未启动”。
- **租约监视（ui_poll.c，AP 开着且不在切换时每 tick 跑）：**读
  `/tmp/dhcp.log`，OFFER 到了记 episode；ACK 到了记
  `mode: dhcp lease ACKed for <mac> -> <ip>`；一个 OFFER 30 秒无人应答
  记 `mode: dhcp OFFER sent but no ACK - phone not completing handshake
  (OFFER <ip> to <mac>, <n>s, AP stays up)`，**只记一次，不拆热点**
  （手机可能下次 DISCOVER 成功）。重复 OFFER 不重置 30 秒时钟；
  不同手机开新 episode；另一部手机的 ACK 不关闭本机的 episode。
  旧版服务器无 `/tmp/dhcp.log` 时静默（不报错）。

**立即 workaround（不用重编，先测这个）：**
```
ip addr flush dev wlan0
ip addr add 192.168.10.1/24 broadcast 192.168.10.255 dev wlan0
ip link set wlan0 up
```
然后手机重连 V3s-AP，看是否拿到 192.168.10.x、串口是否出现 ACK。
若这就通了，根因坐实就是广播地址缺失；v2.0.3 的显式广播改动只是把
这个 workaround 固化进 App。

**未解之谜（记录，不编解释）：**
2026-11-30 00:07 的手动开放式 AP 测试曾正常拿到 192.168.10.20
并 ACK。按现在的理解，当时若也是 `ip addr add 192.168.10.1/24`
不带 broadcast，同样该没有 brd、同样该失败。很可能当时地址是经
另一条路径设的（例如某个 `ifconfig` 调用顺带设了 brd），但**没有
证据，未证实**，这里不编解释。若以后查到当时的确切命令，再补。

### rmmod 卡住（00:37）—— UI 线程同步 rmmod + 切换时有人动驱动

**根因两条：**
1. `ms_reset_tick` 第 1 步在 UI/主线程用 `system()` 同步跑 `rmmod
   r8723bs`。8723BS staging 驱动的模块退出（`rtw_ndev_uninit`）会等
   cmd 线程 / 未完成的固件命令 / 进行中的扫描 / SDIO 响应；SDIO 总线
   卡住（本板有 `sunxi-mmc data error` 风暴史）时这等待没有超时。
   `system()` 一堵，poll tick 全停，**连按状态看门狗都跑不起来**，
   UI 无限期僵住。
2. **用户 00:40 的问题——顺序是对的，差别在 App 还活着。**
   核对过：App 的 MS_STOP_OLD + MS_RESET 顺序和 `safe_reboot.sh`
   完全一致（杀守护进程 → 删 socket → wlan0 down → rmmod → insmod →
   wlan0 up）。本版补齐了 safe_reboot 有、App 原来缺的两处：**杀
   udhcpc** 和 **删 `/var/run/hostapd/wlan0`**。真正的差别是
   safe_reboot 先杀掉 `v3s_clock_ui`，rmmod 时没人碰驱动；而 App 内
   切换时 App 还活着——200ms 的 `ui_poll_cb`（wpa_cli / iw / 探测）、
   可能还在跑的扫描线程、下载线程、启动 SM 都可能在 rmmod/insmod
   期间发 WiFi 命令，正在进行的命令正是 `rtw_ndev_uninit` 等的那种
   东西。另有一个真洞：90 秒的 `worker_busy_watchdog` 会在扫描线程
   还卡在 `iw scan` 里时强行清 busy，随后启动的切换就往正在进行的
   扫描里 rmmod。
**修复：**
- **静默窗口（预防）：**进 MS_RESET 就置 `g_wifi_quiet`，所有 WiFi
  探测/扫描/下载都跳过工作（记一次 `wifi: probe paused for driver
  reset (quiet window)`），驱动回来后清掉；`run_thread()` 在静默窗
  口内直接拒绝（`run_thread: refused, driver reset in progress`）。
  启动 SM 的 LOADING / OFF 步骤也按同一规则重排（卸载失败直接 DONE，
  不 insmod、不 OFF）。
- **rmmod 超时（兜底）：**后台跑 `rmmod … &`，每 tick 查
  `/sys/module/<mod>` 是否消失，r8723bs 8 秒 / cfg80211 5 秒，各重试
  一次；记 `mode: rmmod <mod> rc=… still loaded=0/1`。用 `pidof rmmod`
  区分“卡住”（D 状态）和“失败”：卡住 verdict
  `驱动卸载超时（rmmod … 卡住，可能处于 D 状态，只能断电重启）`；
  仍在则 `驱动卸载失败（… 仍在）`。RESET 总预算 25 秒 → **40 秒**。
  `wifi_reset_driver()` 也改成同样有超时，失败返回 0 且不 insmod，
  调用方（连接/扫描/重启）失败即中止。
- MS_STOP_OLD 现在分步：杀 wpa_supplicant/hostapd/**udhcpc** + 删两个
  socket + sleep 1，再用 pidof 核实 wpa/hostapd/udhcpc/dhcp/www/
  captive/**iw** 是否真死了（记 `mode: procs after kill: …`），
  `killall -9` 再核实一次；驱动相关进程还活着就 verdict
  `后台进程未退出（wpa=%d hostapd=%d udhcpc=%d iw=%d），驱动不能安全卸载`，
  不 rmmod。

### 新功能：设备详情屏显示版本

设备详情屏新增一行“程序版本：v2.0.3”（(20,78)），由 `APP_VERSION`
（`src/common.h` 唯一常量）驱动——以后每次构建，详情屏自动显示
当次版本，无需额外步骤。`main.c` 启动打印也用同一常量。

---

## 本版改了什么（文件）

**v2.5 新增（联网后自动 NTP 同步）：**
- `src/common.h`：`APP_VERSION "v2.5"`；新增 `g_ntp_running` /
  `g_ntp_settled` 声明（见 `src/net.c` 注释）。
- `src/common.c`：定义 `g_ntp_running = 0` / `g_ntp_settled = 0`。
- `src/net.h` / `src/net.c`：新增 `ntp_try_once_async()`（带守
  卫的一次性启动，返回 1=新起了一个尝试、0=已有在跑或创建失
  败）；`ntp_thread` 所有出口（同步成功、settimeofday 失败、
  三站全失败）都经 `done:` 置 `g_ntp_settled=1` 并清守卫；
  `pthread_create` 失败时调用方立即置 settled=1；NTP 线程不
  走 `run_thread()`（不置 `g_worker_busy`）。
- `src/ui_poll.c`：新增 `#include "net.h"`；预热块前跟踪
  `g_wifi_ok` 的 0→1 跃变（file-static `prev_ok`），跃变时调
  `ntp_try_once_async()` 并记 `ntp: auto sync on connect`。
- `src/ui_clock.c`：新增 `#include "net.h"`；`ntp_btn_cb` 改
  走 `ntp_try_once_async()`（原来裸 `pthread_create`）。
- `src/wallpaper.c`：`wp_warm_both_thread` 开头加 NTP 等待：
  时钟 < 2024-01-01 时等 `g_ntp_settled`，100ms 一查，最多
  10 秒（`warm: waiting for NTP (clock unset)...` /
  `warm: NTP settled, downloading` /
  `warm: NTP wait timeout, downloading anyway`）；时钟已对上
  时不等待。
- `src/mode_sm.c` / `src/wifi.c` 与 v2.4 一字不差（md5 核实，
  见验证一节）。
- `test/`：新增 `test_ntp_on_connect.c`（24 项：离线不触发、
  0→1 恰好启动一次、重复启动是 no-op、真线程走失败路径也能
  settled、预热等 NTP 再下、10 秒超时照常下、时钟正常时不等、
  手动按钮仍可用；假 curl + `fake_time.so`）；`run_asan.sh`
  加 v2.5 段。

**v2.4 新增（网页上传裁剪修复 + 返回菜单移到底角）：**
- `src/common.h`：`APP_VERSION "v2.4"`；`mk_topbar` 注释改
  为右下角按钮。
- `src/common.c`：`mk_topbar()` 的“返回菜单”按钮从 (8,6)
  移到右下角（`HOR_RES-8-130, VER_RES-6-40`，即
  (662,434)-(791,473)），130×40 不变；`EVENT_BUBBLE` 与
  `lv_obj_move_foreground` 保留；文件头注释加 (h) 条，说明
  移动原因与三屏缩短、网络设置键盘遮挡。
- `src/ui_comms.c`：滚动框高 412→360（底边到 y=420）。
- `src/ui_dev.c`：文本区高 340→300（底边到 y=420）。
- `src/ui_nes.c`：列表高 360→320（底边到 y=420）。
- `src/ui_toast.c`：文件头注释加 v2.4 段——顶部下滑不再能从
  按钮上起滑（缺陷 (a) 已不存在），`EVENT_BUBBLE` 与
  `toast_consume_swipe_open()` 保留作安全网；触发带现只含
  不可点的顶部栏。逻辑未动。
- `www/index.html`：新增 `drawImageOnly(targetCtx)`（只画图片，
  不含裁剪框/锚点）；`draw()` 改为它 + `cropVisible` 门控的
  `drawCropOverlay()`；上传先 `drawImageOnly` 到临时画布、再
  从临时画布抠裁剪区（不再读显示画布 `cv`）；上传成功后
  `cropVisible=false` + `draw()` 收起裁剪框；`cropVisible=true`
  出现在所有编辑入口（`resetAll`、舞台 pointerdown、缩放、
  旋转、`centerCrop`、`btnCropFull`、`setOrient` 切方向时）；
  `setOrient()` 方向不变时只同步按钮高亮并提前返回（不再重
  置裁剪框）。注：`web_src/www/index.html` 是 v2.1 的旧副本，
  不随包发、不用理会；随包发的只有根目录 `www/index.html`。
- `src/mode_sm.c` / `src/wifi.c` 与 v2.3 一字不差（md5 核实，
  见验证一节）。
- `test/`：`test_page.js` 加 v2.4 段（导出检查 8 项：上传走
  干净临时画布、按调整后的裁剪框抠图、不读显示画布、临时画
  布与导出画布无锚点绿、上传后舞台无锚点；持久化检查 2 项：
  三轮方向不变的 `/status` 轮询后裁剪框不动）+ 离屏画布各
  自独立的 ctx 桩（`makeCtx` / `createdEls`）；`test_topbar.c`
  按钮期望移到 (662,434)，中心 (727,454)，旧左上角点现应
  命中屏幕本身；`test_toast_screens.c` 从按钮起滑改为**不**
  开 Toast（v2.2 时是反的），点按改用 (727,454)；新增
  `test_backbtn.c`（每屏 6 项：按钮存在、精确在
  (662,434)-(791,473)、是屏幕直接子节点、无可点控件重叠、
  (727,454) 命中按钮、点按回菜单）；`test/run_asan.sh` 接入
  backbtn 套件。另修一个 v2.4 引入的测试侧问题（App 未动，
  见验证一节）：`test_page.js` 的竖屏上传断言改按精确 URL
  找（横屏导出测试先发了一次 `/upload`，`find` 会取到旧的）；
  另修一个 `test_backbtn.c` 的编译问题：LVGL 8.3 的
  `lv_obj_class_t` 没有 `name` 成员，审计报告改报坐标 + 指针。

**v2.3 新增（竖屏/横屏首屏）：**
- `src/common.h`：`APP_VERSION "v2.3"`；`PORTRAIT_W 480` /
  `PORTRAIT_H 800`；`ORIENT_ROT LV_DISP_ROT_90`（含
  `draw_buf_rotate` 双路推导注释）；`WALLPAPER_PATH_V`
  （`/data/wallpaper_v.truecolor`）、`WALLPAPER_CURRENT_V`、
  `WALLPAPER_NET_FILE_V`、`WP_PREVIEW_SNAP_*_V`、
  `WP_PRESET_H/V`（`/data/wallpaper/preset_h.jpg` /
  `preset_v.jpg`）、`WALLPAPER_CURRENT_LEGACY` /
  `WALLPAPER_NET_FILE_LEGACY`（仅一次迁移用）；旧的无字母宏
  现在就是横屏文件（`WALLPAPER_CURRENT` =
  `current_h.truecolor` 等）；`extern int g_orient_portrait;`；
  声明 `ui_apply_orientation()` / `orient_apply_rotation()` /
  `toast_apply_layout()` / `ui_config_watch_tick()`。
- `src/common.c`：`g_orient_portrait = 0`；`show()` 是唯一旋转
  切换点（进 `scr_time` 且竖屏时先 `orient_apply_rotation(1)`
  再 `lv_scr_load`，其余屏先回 `ROT_NONE`；随后
  `home_apply_time_pos()`）。
- `src/main.c`：`disp_drv.sw_rotate = 1`（注册前）；`ui_config_load()`
  后立即 `wp_migrate_stale_cache()`（首屏已是迁移后的壁纸）。
- `src/touch_cal.c` / `src/touch_cal.h`：新增纯函数
  `touch_phys_to_logical()`（与 LVGL `indev_pointer_proc` 同一套
  数学，仅日志与测试用）；`touch_read_cb` **不做**方向换算
  （含注释：LVGL 已换算，再换算即双重旋转）；触摸日志行改为
  `touch: phys x=%d y=%d -> log x=%d y=%d`。
- `src/wallpaper.c/h`：`wp_orient_of_path()`（路径字母判定，
  无字母 → -1）；`wp_current_path()` / `wp_net_path_for()` /
  `wp_snap_path_for()` / `wp_dl_url_for()`（picsum 800/480 与
  480/800）；`load_truecolor_wh()` / `ppm_to_truecolor_wh()` /
  `jpg_to_truecolor_wh()` / `bmp_to_truecolor_wh(..., transpose)`
 （BMP transpose=1 反推 ROT_90 物理转储）；`load_truecolor()` /
  `ppm_to_truecolor()` / `jpg_to_truecolor()` / `bmp_to_truecolor()`
  改为 800×480 包装；`wp_home_bg_apply()`（按当前方向读 CURRENT，
  无文件时纯色 `#1a2733` 填充，返回 1——调用方不得用返回值判
  “无 CURRENT”）；`wp_orient_ensure_current()`（CURRENT → B →
  预置图）；`wp_preview_scale_box()`（显式适配框，
  `wp_preview_scale()` 为横框包装）；`wp_preview_show()` 按字母
  选目标尺寸与适配框（`_v` 114×190、`_h` 317×190），快照按
  方向分文件、同方向异扩展旧快照才删；`wp_set_current()` 按源
  文件字母定目标 CURRENT 与解码尺寸，方向一致时才重载首屏图；
  `wp_is_f_member()` 排除两套 CURRENT/快照/预置图；
  `wp_f_name()` / `wp_store_save_to_local()` 带字母；
  `wp_migrate_stale_cache()` 加 `wp_migrate_rename()`（无字母旧
  文件 → `_h`）；`wp_upload_watch_tick()` 双路采用
  （`wp_upload_adopt_one()`，每方向独立 attempted/failed 记录）；
  `wp_download_to_b(portrait, ...)`（每方向独立 curl 临时文件，
  code -2 = 无 curl）；`random_wallpaper_thread()` 消费
  `g_wp_dl_orient`（读后清 -1）；`wp_warm_both_thread()` /
  `wp_warm_both_start()`（开机暖缓存，只写 B，不占
  `g_worker_busy`）；`g_wp_dl_orient`（-1 = 跟首屏方向）、
  `g_wp_warmed`。
- `src/ui_toast.c`：`ui.conf` 加 `orient=N` 读写（原子保存）；
  新增方向下拉框（第三个，`横屏\n竖屏`）；`toast_apply_layout()`
 （竖屏 480×96 两行布局，提示隐藏；旋转变化时先关下拉框再排）；
  `orient_apply_rotation()`（旋转已对时 no-op）；
  `ui_apply_orientation()`（存配置、保底壁纸、重载首屏图、
  `show(scr_time)`、有网立即下载新方向图）；
  `ui_config_watch_tick()`（mtime 监视 + 下拉框同步，
  `lv_dropdown_set_selected` 不发 VALUE_CHANGED 所以同步安全）；
  `toast_tick()` 竖屏日期时间用短格式。
- `src/ui_time.c`：`home_apply_time_pos()` 竖屏分支（居中/左下/
  右下/顶部四组 480×800 布局）；右缘进菜单阈值竖屏 x≥440；
  `build_time()` 显式判文件存在才走旧 `WALLPAPER_PATH` 回退
  （`wp_home_bg_apply()` 填色时也返回 1，不能用它判）。
- `src/ui_poll.c`：worker 交接（`g_pending_wallpaper` /
  `g_pending_preview`）提到屏无关位置；时间屏 CURRENT 重载按
  方向取路径；首次联网成功调 `wp_warm_both_start()` 一次；
  每 tick 调 `ui_config_watch_tick()`；自动更新触发前置
  `g_wp_dl_orient = 当前方向`。
- `src/ui_wp.c`：`wp_apply_btn_cb()` 设壁纸守卫（字母与方向不
  匹配时提示先切屏、拒绝应用）；`wp_src_dd_cb()` /
  `wp_random_btn_cb()` 下载前置 `g_wp_dl_orient = 当前方向`。
- `src/screenshot.c/h`：`screenshot_name_for()`（`_h`/`_v` 命名），
  `save_screenshot_ppm/bmp()` 用它；剪裁注释（文件名现 34 字符）。
- `web_src/wallpaper_server.c`：`POST /upload?orient=v` 分流暂存
  （`wallpaper_v.truecolor` / `wallpaper_v.png`，响应 JSON 加
  `orient`）；`GET /status` 加 `orient` / `has_h` / `has_v`
  （`has_wallpaper` / `size` / `mtime` 改为当前方向 CURRENT）；
  新增 `POST /orient`（容忍 `orient=v` / JSON 两种体，原子改写
  `ui.conf` 保留其余两行，非法值 400）；`GET /wallpaper.png?orient=v`
  / `/preview?orient=v` 取竖屏预览图；启动打印提两套暂存。
  `web_src/README.md` 端点表同步。
- `www/index.html`：顶部方向选择器（`btnOrientH` /
  `btnOrientV`，`mini on` 样式）；`W`/`H`/`RAW_SIZE`/
  `CROP_RATIO` 改 `let`；`setOrient()`（改画布、舞台比例、副
  标题、裁剪说明 5:3/3:5、裁剪框重置满幅、本地切换时
  `POST /orient`、随后 `refreshCurrent()`）；上传走
  `/upload?orient=<当前方向>`；`refreshCurrent()` 从 `/status`
  同步方向（不同则 `setOrient(..., true)` 后提前返回，避免
  双取）；`pollOrient()` 递归 `setTimeout` 每 3 秒轮询
  （不用 `setInterval`，请求卡住不堆叠）。
- `presets/preset_h.jpg`（800×480，41,477 字节，sha256
  `5829b0bc…d05bc0`）/ `presets/preset_v.jpg`（480×800，70,212
  字节，sha256 `154662c0…af93`）：picsum 真实照片，随包发，
  装到 `/data/wallpaper/`。
- `src/mode_sm.c` / `src/wifi.c` 与 v2.2 一字不差（md5 核实，
  见验证一节）。
- `test/`：新增 `test_orient.c`（97 项，见验证一节）；
  `test_page.js` 加 v2.3 方向段（16 项：按钮切换、3:5 裁剪数学、
  上传 URL、`/orient` POST、`/status` 同步回切）；`test/run_asan.sh`
  接入 orient 套件（PIL 生成 `gen_h.jpg` 800×480 与 `gen_v.jpg`
  480×800 纯色固件）。**另修两个旧套件的测试侧适配（App 未动，
  见验证一节）：**`test_toast.c` 的 `toast_dropdowns()` 改按选项
  文本识别三个下拉框（旧 helper 按“前两个”取，取到方向下拉框
  当 position），上滑测试点 (400,50)→(650,50)（原点落在新方向
  下拉框上）；`test_toast_screens.c` 的 `dismiss()` 与屏内上滑
  同样改点。

**v2.2 新增（v2.1 板上反馈修复）：**
- `src/common.h`：`APP_VERSION "v2.2"`；声明
  `int toast_consume_swipe_open(void);`（Toast 下滑呼出消费）与
  `void clock_refresh_from_system(void);`；`extern lv_obj_t *g_clock_year_label;`。
- `src/ui_clock.c`：日历下方加“年 −”/“年 +”按钮 + 年份标签
  （2024–2035 钳制，闰年 2 月 29 日跨平年变 28 日）；
  `clock_step_year(dir)`（步进选中日期的年份，`clock_days_in_month`
  闰年钳制）；`cal_header_cb`（日历头 VALUE_CHANGED 时刷新年份
  标签——`lv_calendar_set_showed_date` 只给头子对象发事件，不给
  日历本身）；`clock_refresh_from_system()`（读 `time(NULL)` 重设
  日历今天/显示月、选中日期、时分滚轮、年份标签）；`set_time_btn_cb`
  应用成功后改走它。`g_ntp_label` 下移（y=380→418）、提示行
  y=420→450，给年份行让位。
- `src/ui_poll.c`：进时间设置屏时调 `clock_refresh_from_system()`
  （`last_scr` 跟踪放在 `boot_started` 守卫之后，首调不消耗进屏）；
  时间屏上 `g_ntp_status` 变成“同步成功…”时再调一次。
- `src/nes.c` / `src/nes.h`：`nes_swipe_exit_fd(pid_t, int)`（可测核心：
  BTN_TOUCH=1 只记按下，起点锁存在按下后第一个 ABS，跟踪 miny，
  抬起记 `[nes] swipe check: …` 诊断行；阈值
  `NES_SWIPE_TOP/DROP/DX 1200`、`NES_SWIPE_MAX_MS 1200`；退出
  SIGTERM + 1 秒后 SIGKILL，不再无期限 waitpid）；`nes_swipe_exit()`
  改为包装（用 `g_nes_touch_fd` 或打开设备，O_NONBLOCK——fd 必须
  非阻塞，内层 read 排空循环靠 EAGAIN 返回）；头注释改写
  （v1.9 EVIOCGRAB 假设已证伪，见 `infones_exit_investigation.md`）。
- `src/ui_toast.c`：`TOAST_TOP_STRIP` 24→48；手势起点只在真正新
  按下时锁存（重定向 PRESSED 忽略）；`g_toast_swipe_opened` +
  `toast_consume_swipe_open()`；`scr_nes` 补挂进 `toast_init`，
  删掉 `lv_scr_act() != scr_nes` 守卫；头注释改写（根因已在 LVGL
  源码核实）。
- `src/common.c`：`goto_menu_cb` 在 `toast_consume_swipe_open()`
  时抑制导航并记日志；`mk_topbar` 返回按钮加
  `LV_OBJ_FLAG_EVENT_BUBBLE`；`mk_label` 清掉 CLICKABLE
  （已核对无事件回调挂在 `mk_label` 标签上）。
- `src/ui_comms.c`：文本框 + 内层标签加 EVENT_BUBBLE / 清 CLICKABLE。
- `src/ui_wp.c`：两个下拉框加 EVENT_BUBBLE。
- `src/ui_dev.c`：刷新按钮与大文本框加 EVENT_BUBBLE。
- `www/index.html`：裁剪手柄 12×12 → 28×28（+ 白描边）、四角、
  命中半径 ±16 → ±36（`ANCHOR_HIT`），手柄优先判定、NE/SW
  缩放分支；`.row span` 的 nowrap 只留给短标签（`.lbl`），长说明
  换行；`input[type=range]` 加 `min-width: 0`；`body` 加
  `overflow-x: hidden`。`wallpaper_server` 未动。
- `src/mode_sm.c` / `src/wifi.c` 与 v2.1 一字不差。
- `test/`：新增 `test_toast_screens.c`（44 项）、`test_clock_sync.c` +
  `test/fake_time.c`（59 项）、`test_nes_swipe.c`（13 项）、
  `test_page.js`（22 项，node DOM-stub 架）；`test/run_asan.sh`
  接入四者。**另修一个套件本身的隐患：**`test_topbar.c` /
  `test_screenshot.c` / `test_shot_cap.c` 原用最小链接
  （`src/common.c src/screenshot.c`），`common.c` 的
  `goto_menu_cb` 现调 `toast_consume_swipe_open()`（在
  `ui_toast.c`），最小链接编不过、无二进制、`set -e` 让套件在
  topbar 一节中途退出（177 PASS 后断，0 FAIL）——三者改走与其
  他测试相同的全源码链接。

**v2.0.7 新增（B 单文件 + 预览快照）：**
- `src/common.h`：`APP_VERSION "v2.0.7"`；删 `WP_NET_RING_N`，
  `WALLPAPER_NET_FILE`（`/data/wallpaper/net/current.jpg`）替代环槽
  路径；新增 `WALLPAPER_PREVIEW_SNAP`（`.jpg`）、
  `WALLPAPER_PREVIEW_SNAP_TC`（`.truecolor`）、
  `WALLPAPER_PREVIEW_SNAP_TMP`（`.tmp`）；`g_wp_preview_snap[256]`
  记当前快照路径。
- `src/wallpaper.c/h`：删 `wp_net_ring_next()` / `net_idx` 读写，
  新增 `wp_net_path()`（永远返回同一个 B 文件）；`wp_preview_show()`
  先把原图拷到 `.tmp` 暂存、从暂存解码/缩放，成功后改名成快照，
  失败删暂存、旧快照不动，并记 `g_wp_preview_path`（原图路径，供
  显示和 B/F 判定用）+ `g_wp_preview_snap`；`wp_is_f_member()` 排除
  快照文件；`wp_migrate_stale_cache()` 删 v2.0.6 环形残留
  `net/net_*.jpg`（新 B 文件不带 `net_` 前缀，不会被误删）。
- `src/ui_wp.c`：`wp_apply_btn_cb()`（设为壁纸）和
  `wp_save_net_btn_cb()`（保存网络壁纸）改读快照
  `g_wp_preview_snap`，不再读原图路径；快照丢失时提示“预览图片已
  失效，请重新预览”；保存按钮规则不变（仅 B 预览可用，F 预览置灰/
  “已在本地”，不重复存）。**另修一个 v2.0.6 遗留 bug：**
  `wp_sync_switch_ui()` 里保存按钮的 DISABLED 状态被循环和保存分支
  两处管理，每 tick 翻转一次、每 tick 重绘约 12,276 像素；现保存按
  钮只由保存分支独占管理，壁纸屏空闲 10 秒零重绘（见验证一节）。
- `test/test_wp_store.c`：新增第 10 节快照测试（B 预览后覆盖 B 再
  应用/保存得预览图、F 文件删源后应用仍得预览图、二次预览替换快照、
  快照不进 F 列表）；`test/run_asan.sh` 的 wp_store 夹具加第二张图
  `gen2.jpg`（不同像素色，防“凑巧通过”）。

**v2.0.6 新增（壁纸 A/B/C/F 存储）：**
- `src/common.h`：`APP_VERSION "v2.0.6"`；新增
  `WALLPAPER_NET_DIR`（`/data/wallpaper/net`）、`WP_NET_RING_N`
  （10）、`WP_LOCAL_CAP`（50）；声明 `wp_list_refresh()`。
- `src/wallpaper.c/h`：新增 `wp_is_net_path()`、
  `wp_is_f_member()`（F 成员判定：WALLPAPER_DIR 直属图片文件，
  排除 current / wallpaper / preview_tmp 三个非成员）、
  `wp_local_count()`、`wp_net_ring_next()`（环槽路径 + 序号进
  `wp.conf` 的 `net_idx=`）、`wp_store_save_to_local()`（时间戳命名
  + 同秒 `_1/_2` 防撞 + 上限 50 最旧淘汰，返回是否淘汰）、
  `wp_migrate_stale_cache()`（一次，删 `picsum_*.truecolor`，jpg
  保留并计入上限）；`wp_config_load/save()` 读写 `net_idx=`；
  `random_wallpaper_thread()` 改写：只下 jpg 到 B 环槽，不再写
  `.truecolor`、不再线程内解码（解码在 UI 线程按需做），下载失败删
  半截文件；`wp_upload_watch_tick()` 采用成功后把上传拷进 F
  （`upload_<ts>.truecolor`）并刷新左侧列表，F 保存失败不影响采用。
- `src/ui_wp.c`：列表填充抽成 `wp_list_refresh()`（只列 F 成员），
  `build_wp()` 调用它 + 一次迁移；新增“保存网络壁纸”按钮（预览框
  下方 420,424，180×44，回调 `wp_save_net_btn_cb`：B 预览→拷进 F
  + 刷新列表 + 状态行确认；非 B 预览提示“已在本地”不重复存）；
  `wp_sync_switch_ui()` 把保存按钮纳入切换置灰，并在预览不是 B 图
  时置灰它。
- `src/mode_sm.c/h`、`src/wifi.c/h` 与 v2.0.5 一字不差（软切换板上
  回退问题不在本版解决）。
- `test/test_wp_store.c`：新增主机测试（见验证一节）；
  `test/run_asan.sh` 接入新测试。

**v2.0.5 新增（壁纸预览等比缩放）：**
- `src/wallpaper.c/h`：新增独立预览缓冲 `g_wp_preview_px`
  （360×190×4）+ 描述符 `g_wp_preview_dsc`；新增
  `load_truecolor_into()`（读 .truecolor 到调用方缓冲，不碰
  `g_wp_px`）；新增 `wp_preview_scale()`（等比适配 + 区域平均，
  800×480 → 317×190，400×300 → 253×190，小图不放大）；新增
  `wp_preview_show(path)`（单一预览入口：jpg 解码 → 读缓冲 →
  缩放 → 设预览 img 的 src + 尺寸 + 居中，记
  `g_wp_preview_path`）；`wp_upload_watch_tick()` 的预览改走
  `wp_preview_show(WALLPAPER_PATH)`。`src/mode_sm.c/h`、
  `src/wifi.c/h` 与 v2.0.4 一字不差（软切换板上回退问题不在本版解决）。
- `src/ui_wp.c`：`wp_list_btn_cb()` 改走 `wp_preview_show()`
  （删掉直接调 `load_truecolor()` 的旧代码——那是覆盖 `g_wp_px`
  的根源）；`build_wp()` 的初始预览改走
  `wp_preview_show(g_cur_wallpaper)`；预览框尺寸/位置改用
  `WP_PREVIEW_BOX_*` 常量。
- `src/ui_poll.c`：`g_pending_wallpaper` 应用分支与
  `g_pending_preview` 预览分支改走 `wp_preview_show()`（预览分支
  失败时状态行显示“壁纸预览失败（文件损坏）”）；时间屏分支不动。
- `src/common.h`：`APP_VERSION "v2.0.5"`。
- `test/test_wp_preview.c`：新增 43 项主机测试（见验证一节）；
  `test/test_wp_adopt.c` 的 case1 预览 src 断言改为
  `&g_wp_preview_dsc`（+ 317×190 描述符断言）；
  `test/run_asan.sh` 接入新测试（含 gen.jpg 固件生成与预览 PPM→PNG
  像素探查）。

**v2.0.4 新增（第二阶段：软切换）：**
- `src/mode_sm.c/h`：新增 MS_SOFT 状态（down + flush + up，不卸载
  驱动，10s 预算）；`ms_soft_fail()`——软切换失败时记
  `mode: soft switch failed (<原因>), falling back to driver reload`
  并走一次 MS_RESET 回落，第二次软失败直接 verdict、不再回落；
  MS_AP_HOSTAPD / MS_CLIENT_START 起完守护进程后用
  `iw dev wlan0 info` 核验类型（记 `mode: type now <managed/AP>`），
  不对时只纠正一次（杀守护进程 → down → `iw set type managed/__ap`
  → up → 重起 → 再核验）；静默窗口改为切换开始时打开、客户端等待
  开始探测时放开；AP_HOSTAPD 预算 8s→15s、CLIENT_START 5s→15s；
  MS_RESET 现只作回落（v2.0.1“每次切换都重装驱动”的规则已删）。
- `src/wifi.c/h`：新增 `wifi_soft_reset()`（杀 wpa/udhcpc → down →
  flush → up → `iw set type managed` + 核验，不 rmmod，不自动重连）；
  `scan_thread` 与 `restart_wifi_thread` 改为先软重置、失败才走一次
  `wifi_reset_driver()` 回落；`wifi_reset_driver()` 现只作回落
  （开机 SM 与连接线程仍直接调它）；`wifi_unload_tick` /
  `wifi_reset_driver` / 扫描 / 重启路径改走可注入的
  `wifi_shell()` / `wifi_file_exists()`（`wifi_set_shell` /
  `wifi_set_filecheck`，仅主机测试用，板上行为不变）。
- `test/test_mode_sm.c`：新增 20–27 号用例（见验证一节）；1/3/5/6/
  14/15 号用例按软路径改写（rmmod 场景改为先强制软失败再走回落，
  看门狗改为 SOFT 10s 预算）；`test/run_asan.sh` 的 mode_sm 一节
  标注更新。

**v2.0.4 新增（第一阶段：上传自动更新壁纸）：**
- `src/wallpaper.c/h`：新增 `wp_upload_watch_tick()`——每 tick 检查
  `/data/wallpaper.truecolor`，新上传（mtime 比 CURRENT 新，纳秒精度）
  立即 `wp_set_current()` 复制进 CURRENT、重载时间屏背景 + 壁纸屏
  预览、置预览路径、状态行“网页上传成功，已设为系统壁纸”、串口
  记 `web upload adopted as current wallpaper`。一次上传只试一次，
  失败记一次日志不刷屏；重传新图再试。CURRENT 仍是唯一可信源。
- `src/ui_poll.c`：每 tick 调 `wp_upload_watch_tick()`（与当前屏无
  关）；删掉 scr_time 分支里的旧采用块（只留 CURRENT 变化重载）。
- `src/common.h`：`APP_VERSION "v2.0.4"`。
- `test/test_wp_adopt.c`：新增 16 项主机测试（见验证一节）；
  `test/run_asan.sh` 接入。

**v2.0.3（本版原样保留）：**

- `src/common.h`：`APP_VERSION "v2.0.3"`；`g_wifi_quiet` 静默窗口旗标。
- `src/ui_menu.c`：`ring_layout()` 缓存每张卡的 zoom/opa/选中态，只在
  值变时设样式；**删掉 `lv_obj_move_foreground()`**（整屏失效的根源）；
  z 序只在 `build_menu()` 设一次。
- `src/ui_poll.c`：壁纸屏状态标签改走 `wp_set_status_guarded()`（文本
  不变不重写）；时间/日期/NTP 标签同样守卫；自动更新触发时缓存旗标
  为 0 先实测；AP 开着时跑 DHCP 租约监视。
- `src/wifi.c` / `src/wifi.h` / `src/ui_wp.c`：新增 `wifi_live_connected()`
  （实时探测：COMPLETED + IP，成功时修复 `g_wifi_ok=1` + ssid）；
  随机壁纸按钮门改走实时探测，离线不启动下载；
  `wifi_connect_saved_inner()` 两条成功路径置 `g_wifi_ok=1`；
  `wifi_reset_driver()` 改有超时（失败返回 0，不 insmod）；静默窗口检查。
- `src/screenshot.c/h` / `src/main.c`：`screenshot_prune_old()` 只保留
  最新 20 对；启动时 `screenshot_startup_log()` 打截图数 + `/data`
  剩余空间。
- `src/ui_dev.c`：设备详情屏“程序版本：v2.0.3”。
- `src/mode_sm.c/h`：DHCP 验证（活着 + 监听 UDP 67 + owner 必须是新起
  的 dhcp_server，新鲜 inode 查 owner，杀旧占位者，重试一次，verdict
  命名 `DHCP 未起来` / `DHCP 端口被占`）；AP 状态行显示 DHCP 状态；
  租约监视（`dhcp_lease_watch_tick`）；rmmod 后台 + 超时 + 重试；
  MS_STOP_OLD 分步杀 + pidof 核实（含 udhcpc、iw）；静默窗口；
  RESET 预算 40 秒；**MS_AP_IP 显式广播
  `broadcast 192.168.10.255`（主修复，01:27 实证）**。
- `tools/dhcp_server/dhcp_server.c`（仓库）：v2——单播回复 + 静态 ARP
  （SIOCSARP，`arp -s` 回退）+ 四步握手日志 + bind 日志 + `/tmp/dhcp.log`
  镜像。option 28 仍带 192.168.10.255。
- `scripts/start_ap.sh`、`scripts/S99ap`（仓库）：显式广播。
- `test/`：新增 `test_repaint.c`、`test_wifi_gate.c`、`test_dhcp_watch.c`、
  `test_shot_cap.c`、`test_dhcp_server.sh` + `fake_net.c`/`mk_fake_pkts.py`
 （dhcp_server 的 LD_PRELOAD 测试架）；`test_mode_sm.c` 新增 12–19
  号用例（DHCP 监听、rmmod 超时/失败、iw 残留、UDP 67 旧占位者）与
  显式广播断言；`test/run_asan.sh` 把全部新测试接进来。

---

## 宿主机验证过什么（已跑，全部通过）

- 交叉编译（v2.5）：老工具链 arm-linux-gnueabihf-gcc 8.3.0，静态版；
  `v3s_clock_ui`（stripped）2,531,580 字节，sha256
  `acb5b9c2f2814876e9b44a755ad01d637eb637b37be2bd55cce98f2bbba8924c`；
  未剥离版 8,437,272 字节，sha256
  `cf76e3de42851b1883708ce16e33684be08220cf5789785aca7997a6e5e63a87`，
  留在构建目录备 addr2line。`wallpaper_server` 509,032 字节，sha256
  `03a0247c2c8600e6bf728fa7f77d145e5f9650d01db9a9bb76528ea30230ceb7`
  （与 v2.4 相同，服务器源码未动）。`www/index.html` 25,890 字节，sha256
  `0ecc4491d245d70e4d8f42fe8ef06f1f132a4889b3de891e65ae827d7a37b10e`。
  `__clone` = syscall 120（`mov r7, #120` + `svc`，反汇编核实），
  **无 `clone3` 符号**（未剥离版 `nm` 查 `clone3` 0 次、
  `strings` 查 `clone3` 0 次；剥离版 `strings` 查 `clone3` 0 次）。
  二进制含 `v2.5` 字串 3 个，`v2.4` 字串 0 个。
  `src/mode_sm.c` / `src/wifi.c` 与 v2.4 一字不差（md5
  `2a348ccfc9007532cc9bf2b9ffb6134f` /
  `d2c04c48ee7f27635a86e61d529db71f` 核实）。
  预置图与 v2.4 相同（`preset_h.jpg` 41,477 字节，sha256
  `5829b0bc72b88e7f7ad3a34ebb18024ef55680b4e0ca23c6f2b9e4a9ffd05bc0`；
  `preset_v.jpg` 70,212 字节，sha256
  `154662c07d897a7941b65005a0f2804003b06d834b0025ee1973aac1430daf93`）。
- `test/run_asan.sh`（v2.5）：全部单元测试跑完，**859 PASS，0 FAIL**
  （v2.4 基线 834 + v2.5 新增 25：ntp_on_connect 全套），退出码 0，
  末行 `ALL HOST TESTS PASSED`（判定以日志 `^FAIL` 行数为准，不以
  末行/退出码为准——见 v2.3 条的套件脚本盲区说明）。
  新增（见“v2.5 新增”一节）：ntp_on_connect——离线不触发、0→1
  跃变恰好启动一次 NTP（日志含 `ntp: auto sync on connect`，预热
  同 tick 触发）、重复启动是 no-op、真线程走三站全失败路径也能
  settled、时钟未对上时预热等 NTP 再下、10 秒超时照常下（实测
  等满 10 秒）、时钟正常时不等、手动按钮仍可用（标签 + 单次启
  动 + settled）；其余套件计数不变，规则未动。
- 交叉编译（v2.4）：老工具链 arm-linux-gnueabihf-gcc 8.3.0，静态版；
  `v3s_clock_ui`（stripped）2,531,580 字节，sha256
  `9f0be2e4281da263edae1f9eb2f4f35a213e49272577039311dd81229f24daf7`；
  未剥离版 8,437,148 字节，sha256
  `b8788c376664a83a3a1b5e9465d407650c639738f29b0df469b904d00c0e89a3`，
  留在构建目录备 addr2line。`wallpaper_server` 509,032 字节，sha256
  `03a0247c2c8600e6bf728fa7f77d145e5f9650d01db9a9bb76528ea30230ceb7`
  （与 v2.3 相同，服务器源码未动）。`www/index.html` 25,890 字节，sha256
  `0ecc4491d245d70e4d8f42fe8ef06f1f132a4889b3de891e65ae827d7a37b10e`。
  `__clone` = syscall 120（`mov r7, #120` + `svc`，反汇编核实），
  **无 `clone3` 符号**（未剥离版 `nm` 查 `clone3` 0 次、
  `strings` 查 `clone3` 0 次；`wallpaper_server` 同样 0 次——它
  根本不含 `__clone` / `pthread_create` 符号，单线程、无 clone
  路径）。二进制含 `v2.4` 字串 3 个，`v2.3` 字串 0 个。
  `src/mode_sm.c` / `src/wifi.c` 与 v2.3 一字不差（md5
  `2a348ccfc9007532cc9bf2b9ffb6134f` /
  `d2c04c48ee7f27635a86e61d529db71f` 核实）。
  预置图与 v2.3 相同（`preset_h.jpg` 41,477 字节，sha256
  `5829b0bc72b88e7f7ad3a34ebb18024ef55680b4e0ca23c6f2b9e4a9ffd05bc0`；
  `preset_v.jpg` 70,212 字节，sha256
  `154662c07d897a7941b65005a0f2804003b06d834b0025ee1973aac1430daf93`）。
- `test/run_asan.sh`（v2.4）：全部单元测试跑完，**834 PASS，0 FAIL**
  （v2.3 基线 786 + v2.4 新增 48：backbtn 36、page v2.4 段 10、
  topbar 新位置断言 2），退出码 0，末行 `ALL HOST TESTS PASSED`
  （判定以日志 `^FAIL` 行数为准，不以末行/退出码为准——见 v2.3
  条的套件脚本盲区说明）。
  新增两项（见“v2.4 新增”一节）：backbtn——六个子屏逐屏核对
  返回按钮在 (662,434)-(791,473)、为屏直接子对象、无可点控件
  重叠、(727,454) 命中按钮、点按回菜单；page——上传改走干净
  临时画布（导出画布上无锚点绿、上传后裁剪 UI 隐藏）、裁剪框
  顶过三次 `/status` 轮询不变；toast 两套件与 orient 套件
  计数不变（54 / 44 / 97），规则未动。
- 交叉编译（v2.3）：老工具链 arm-linux-gnueabihf-gcc 8.3.0，静态版；
  `v3s_clock_ui`（stripped）2,531,580 字节，sha256
  `27cf4142de60174b04740505a63a9e74296ab7c956d2c72659d6798d01b0d2f1`；
  未剥离版 8,437,148 字节，sha256
  `fa1961c79ed7992f364327f8a1df2ef1e3afc290dac0d9047aa25c22011f84ea`，
  留在构建目录备 addr2line。`wallpaper_server`（stripped）509,032
  字节，sha256
  `03a0247c2c8600e6bf728fa7f77d145e5f9650d01db9a9bb76528ea30230ceb7`；
  未剥离版 5,058,444 字节，sha256
  `ce6e06ea6a981a3c3c3511ed8d6cf78ac8b57c413d69f57596190b2b13b4aa50`。
  `www/index.html` sha256
  `59505261a78ddc5c37112a8adcc26d1fd63336e4d9cd0e4511ec41575c05ebf0`。
  `__clone` = syscall 120（`mov r7, #120` + `svc`，反汇编核实），
  **无 `clone3` 符号**（App 未剥离版 `nm` 查 `clone3` 0 次、
  `strings` 查 `clone3` 0 次；`wallpaper_server` 同样 0 次——它
  根本不含 `__clone` / `pthread_create` 符号，单线程、无 clone
  路径）。二进制含 `v2.3` 字串 3 个，`v2.2` 字串 0 个。
  `src/mode_sm.c` / `src/wifi.c` 与 v2.2 一字不差（md5
  `2a348ccfc9007532cc9bf2b9ffb6134f` /
  `d2c04c48ee7f27635a86e61d529db71f` 核实）。
  预置图：`preset_h.jpg` 800×480，41,477 字节，sha256
  `5829b0bc72b88e7f7ad3a34ebb18024ef55680b4e0ca23c6f2b9e4a9ffd05bc0`；
  `preset_v.jpg` 480×800，70,212 字节，sha256
  `154662c07d897a7941b65005a0f2804003b06d834b0025ee1973aac1430daf93`
  （均为 picsum 真实照片，PIL 核实尺寸与 RGB 模式）。
- `test/run_asan.sh`（v2.3）：全部单元测试跑完，**786 PASS，0 FAIL**
  （v2.2 基线 672 + v2.3 新增 114：orient 97、page 方向段 16、
  toast 套件 +1），退出码 0，末行 `ALL HOST TESTS PASSED`。
  新增两项（见“v2.3 新增”一节）：orient——旋转切换序列
  （横屏 NONE 800×480 ↔ 竖屏 ROT_90 480×800、菜单回 NONE）、
  真 LVGL indev 触摸往返（5 个物理点，helper 与 LVGL 一致、显示
  ∘ 输入 = 恒等）、竖屏壁纸加载/解码（480×800 JPG 首像素、
  `wp_set_current` 横竖屏行为差）、Toast 竖屏布局（480×96、
  三下拉框、提示隐藏）、预览旋转（114×190 @543,224 与
  317×190 @441,224）、设壁纸守卫（拒 + 提示 + 允许）、文件名
  字母（`wp_orient_of_path` 10 项、F 名、截图名）、ui.conf
  orient 持久化、双路上传采用、暖缓存 helper、竖屏右缘手势
  （x≥440 进菜单、横屏 x=470 不进）与竖屏 Toast 下滑；
  page——方向选择器切 480×800、3:5 裁剪数学、上传 URL
  `/upload?orient=v`、本地切屏 POST `/orient`、`/status` 同步
  回切。
  **本轮套件曾抓到一个 v2.3 回归（测试侧，非 App）：**第一遍
  全套件 744 PASS + 41 FAIL，全在 toast 两套件——v2.3 给 Toast
  加了第三个下拉框（方向），旧 helper `toast_dropdowns()` 按
  “前两个下拉框”取 shot/pos，实际取到的是方向下拉框当
  “position”（子对象表实测：child 2 才是真 pos_dd，selected=3
  正确；child 3 是 orient，selected=0），位置循环因此误拨方向
  把屏切到竖屏、后续坐标检查全级联失败；另上滑测试点 (400,50)
  正落在新方向下拉框上（388..520，28..68），按“从可点控件起
  始的手势归控件”的设计本就不应收起 Toast。修测试不修 App：
  helper 改按选项文本识别三个下拉框（`隐藏Toast` / `右下` /
  `竖屏`），上滑起点改 (650,50)（面板上、非可点控件处），重跑
  两套件通过、全套件 786 PASS 0 FAIL。**另注意套件脚本盲区：**
  `run_asan.sh` 各测试是 `... | grep -v "glyph dsc"` 管道，
  测试进程退出码 1 不触发 `set -e`（管道退出码取 grep 的），
  所以第一遍 41 FAIL 时脚本仍回 0 并打印 ALL HOST TESTS
  PASSED——判定以日志里 `^FAIL` 行数为准，不以末行/退出码为准。
- 交叉编译：老工具链 arm-linux-gnueabihf-gcc 8.3.0，静态版；
  `v3s_clock_ui`（stripped）2,523,388 字节，sha256
  `f845eaa3375617675dd9bdcfaa00b8468138e19c40d1b7dd5dd0e5542531eead`；
  未剥离版 8,427,528 字节，sha256
  `0b910950d6e3ec54e70526558b08375006771635c93ec7674a8228df5dd908a7`，
  留在构建目录备 addr2line。`wallpaper_server` 504,936 字节，
  sha256 `9d7231e35f7c81bb8542d7ddcd669d2824d43f2965df4b69f11e64768287cd98`
  （与 v2.1 相同，服务器源码未动）。`dhcp_server` v2 与 v2.0.3 相同，
  不在本包。
  `__clone` = syscall 120（`mov r7, #120` + `svc`，反汇编核实），
  **无 `clone3` 符号**（未剥离版 `nm` 查 `clone3` 0 次、
  `strings` 查 `clone3` 0 次；`wallpaper_server` 同样 0 次）。
  二进制含 `v2.2` 字串，`v2.1` 字串 0 个。`src/mode_sm.c` /
  `src/wifi.c` 与 v2.1 一字不差（md5 核实）。
- `test/run_asan.sh`：全部单元测试跑完，**672 PASS，0 FAIL**
  （v2.1 基线 534 + v2.2 新增 138：toast_screens 44、clock_sync 59、
  nes_swipe 13、page 22），退出码 0，末行 `ALL HOST TESTS PASSED`。
  新增四项（见“v2.2 新增”一节）：toast_screens——六个子屏顶部下滑
  呼出、返回按钮下滑不导航、点返回仍回菜单、键盘/下拉框阻挡、
  上滑与点外部收起；clock_sync——进屏与 NTP 同步成功时跟随系统
  时间、年份 ± 与闰年钳制（假 `time()` 拨到 2026-12-01 /
  2027-03-15 / 2027-06-20 / 2028-02-29 等时刻）；nes_swipe——
  NS2009 顺序合成事件流上旧逻辑全败、新逻辑全过；page——真实
  `index.html` 脚本在 node DOM-stub 架里跑通，四角 28px 手柄、
  NE/SW 缩放锚定边、离角 30px 仍是缩放、框内移动/框外平移、
  390px 布局审计。
- 交叉编译（v2.0.7，历史记录）：老工具链 arm-linux-gnueabihf-gcc 8.3.0，静态版；
  `v3s_clock_ui`（stripped）2,511,100 字节，sha256
  `91d44e15ca6016e2425dcdf77f154fb677967aa0e4e953b52155d5b776010a47`；
  未剥离版 8,376,068 字节，sha256
  `22615c23ba3856f127a1b7c62414dde2b2210eec62f8276b1d601f75c3ea3597`，
  留在构建目录备 addr2line。`dhcp_server` v2 与 v2.0.3 相同，
  不在本包。
  `__clone` = syscall 120（`mov r7, #120` + `svc`，反汇编核实），
  **无 `clone3` 符号**（未剥离版 `nm` 查 `clone3` 0 次、
  `strings` 查 `clone3` 0 次）。二进制含 `v2.0.7` 字串与
  `wp_preview_show` / `wp_net_path` /
  `wp_store_save_to_local` / `wp_migrate_stale_cache` /
  `wp_is_f_member` / `wp_local_count` 符号（未剥离版 `nm` 核实），
  `wp_net_ring_next` 符号 0 个（环已删）。`src/mode_sm.c` /
  `src/wifi.c` 与 v2.0.6 一字不差（md5 核实）。
- `test/run_asan.sh 20`（v2.0.7，历史记录）：ASan+UBSan 跑 20 秒（**退出码 1 是已知的旧
  ASan 拆栈 artifact，v1.8/v1.9 同样，见下**）+ 全部单元测试：
  mode_sm（162 项）、ring、topbar、截图 BMP/PPM 像素、repaint、wifi 门、
  dhcp 租约监视、截图上限、dhcp_server、wp_adopt（17 项，新增预览
  描述符断言）、wp_preview（42 项）、wp_store（66 项）——**379 PASS，0 FAIL**
  （v2.0.6 基线 368 + 新测试 wp_store 快照 11）。**v2.2 本轮跑完是
  672 PASS、0 FAIL、退出码 0（见上），ASan 退出码 1 的 artifact
  本轮没有出现。**
- repaint 实测：单次置位恰好 1 个全屏窗口；菜单空闲 10 秒 0 像素；
  壁纸屏挂起失败 10 秒 148,896 像素（仅第 1 窗，尾部 0 像素）；
  壁纸屏干净空闲 10 秒 0 像素；打字光标稳定 0/50
  窗口；环形拖动 1,029,133 像素（原 7,680,000），最大单步 68,635 像素；
  菜单页无壁纸列表可见后代（重影查无）。**v2.0.7 修了一个全量套件
  测出的真 bug：**`wp_sync_switch_ui()` 里保存按钮的 DISABLED 状态
  被循环和保存分支两处管理，每 200ms tick 翻转一次、每 tick 重绘
  约 12,276 像素（壁纸屏挂起失败 10 秒曾测出 762,696 像素、干净空
  闲 613,800 像素，50/50 窗口全非零；同一失败在 v2.0.6 树上复现，
  不是本版引入的）；现保存按钮只由保存分支独占管理，上述两项回
  到 148,896 / 0。
- wifi 门实测：旗标陈旧 + 实际连通 → 门通过、下载跑、旗标修复为 1、
  ssid `iPhone 13`；旗标陈旧 + 实际断开 → 拒绝，下载不跑，旗标保持 0。
- dhcp_server 实测（LD_PRELOAD 架，17 项）：带广播旗标的 DISCOVER →
  OFFER 单播到 192.168.10.20:68（从不发 255.255.255.255/192.168.10.255）；
  第二个 DISCOVER（无广播旗标，另一 MAC）→ 单播到 .21；每次回复前
  都有 SIOCSARP（ATF_COM）；ioctl 强制失败时 `arp -s` 回退且 IP+MAC
  正确；日志含 DISCOVER bcast=1 / OFFER / REQUEST / ACK / 单播 +
  bcast-flag-ignored / bind ok；第二个实例 bind 失败退出 1。
- wp_adopt 实测（16 项，真 LVGL + 真 App 代码，假 /data）：旧上传
  （比 CURRENT 老）不采用；新上传在壁纸屏上立即采用——CURRENT 内容
  被替换、时间屏图重载、预览重载、状态行“网页上传成功，已设为系统
  壁纸”、串口有 adopted 日志；同一上传再 poll 不重拷；同一秒内
  +1ns 的第二张上传照样采用（纳秒精度）；之后再放一张旧上传不采用；
  时间屏上新上传同样采用。**v2.0.5：case1 的预览 src 断言改为
  `&g_wp_preview_dsc`，新增预览描述符 317×190 断言（共 17 项）。**
- wp_preview 实测（42 项，真 LVGL + 真 App 代码，假 /data；另有
  PIL 生成的纯色 gen.jpg 固件）：800×480 → 317×190、400×300 →
  253×190、200×100 不放大、360×190 不变；左右红蓝分界像素是真
  混合（R=170/B=85，不是最近邻的纯红/纯蓝）；1px 条纹平均为
  B~85（最近邻会给 0 或 255）；建屏时预览即 CURRENT 缩放图
  （317×190，位于 441,224）；本地列表真 CLICKED 事件点选后预览
  正确、路径已记、`g_wp_px` 字节一致（指针与校验和都不变）；随机
  下载 pending 预览同样不碰 `g_wp_px`；上传采用后预览是上传图
  的缩放版；jpg 预览中心像素 ≈ 纯色（±12）；缩放后的预览缓冲
  另存 PPM → PNG，像素探查通过（左红、右蓝、分界混合）。
  测试中曾抓到一个真问题并修好：几何断言初版读到 0——`lv_obj`
  的尺寸/位置只在 `lv_timer_handler()` 的布局刷新里才落到
  coords 上，测试直接调 `ui_poll_cb` 从不跑它；测试补了
  `pump()`（与 test_ring/test_topbar 同款），板上主循环每 5ms
  跑一次，不受影响。
- wp_store 实测（66 项，真 LVGL + 真 App 代码，假 /data；v2.0.6
  的 55 项 + v2.0.7 快照 11 项）：
  11 次连续下载后 `net/` 恰好 **1 个文件**（`current.jpg`）、无
  `.truecolor`、库目录无新增 `picsum_*.truecolor`；迁移删掉陈旧
  `picsum_*.truecolor` 和 v2.0.6 环形残留 `net_00.jpg`…
  `net_09.jpg`、保留其 jpg 为 F 成员、用户文件不动；
  左列表只含 F 成员（跳过 `net/`、`preview_tmp.truecolor`、
  `current.truecolor`、`wallpaper.truecolor`、快照文件）；本地点选
  只动 C（`g_wp_px` 字节一致），设为壁纸替换 A；F 满 50 后第 51 次
  保存删最旧一张并报出；B 预览点“保存网络壁纸”进 F 一份、状态
  “已保存到本地”，再点同一张 F 预览不重复、状态“已在本地”；
  网页上传同时进 F、A、C；来源=本地时网络更新只转预览、A 不变，
  来源=网络时 A 跟着换。**快照（v2.0.7 新增 11 项）：**预览 B 图 X
  后把 B 文件换成 Y 再点“设为壁纸”，A 是 X（像素 B≈40，不是
  Y 的 B≈90）；同样流程点“保存网络壁纸”，F 里是 X；预览一张 F
  文件后删掉它的源文件再点“设为壁纸”，A 仍是预览的那张；第二
  次预览替换快照，应用跟着变成第二张；快照文件从不进 F 列表。
  测试调试中两个失败是测试问题不是 App：
  JPEG 解码像素逐字节比对改 ±12（JPEG 有损）；同秒两次保存的
  `_1` 后缀冲突查找改前后集合差分（App 后缀逻辑本身正确）。
- dhcp 租约监视实测：OFFER→ACK 记租约；OFFER 31 秒无人应答记警告
  一次；重复 OFFER 不重置 30 秒时钟；迟到 ACK 仍关闭 episode；
  另一部手机的 ACK 不关闭本机 episode；无日志文件时静默。
- 截图上限实测：25 对种子 → 只剩最新 20 对（40 个文件），最旧 5 对已删。
- mode_sm 新增用例：DHCP 只活不监听 → 重试后 `DHCP 未起来`；监听正常
  → 状态 `DHCP 运行中`；rmmod 卡住 → 8 秒后 `驱动卸载超时`；rmmod
  退出但模块仍在 → 重试后 `驱动卸载失败`；iw 扫描残留 → `后台进程
  未退出…iw=1` 且不 rmmod；UDP 67 旧占位者（pid 999）→ 杀掉后切换完成；
  占位者杀不掉 → `DHCP 端口被占`；显式广播命令已发出。
- mode_sm v2.0.4 新增 20–27 号用例：AP↔客户端软切换全程零
  rmmod/insmod（down+flush+up 命令已发，日志 `mode: type now
  <managed/AP>`）；守护进程留错类型时 `iw set type` 纠正一次、切换
  仍完成、仍零 rmmod；软切换失败 → 回落重装恰好一次、切换完成；
  回落后守护进程仍留错类型且 `iw set type` 也失败 → 命名 verdict、
  总共只重装一次；扫描/重启模块软重置成功零 rmmod，软失败 → 一次
  回落重装后完成。1/3/5/6/14/15 号按软路径改写（rmmod 场景改为先
  强制软失败再走回落；看门狗改为 SOFT 10s 预算）。另修
  `test_repaint.c`：其失败切换 setup 原靠 fail_insmod，现改为先
  fake_wlan0=0 强制软失败再走回落（同一 verdict），挂起失败 10 秒
  仍为 148,896 像素、tail 0。
- **ASan 退出码 1 的说明：**这是 v1.8/v1.9 就有的旧 artifact——ASan
  运行时与备选信号栈冲突，测试主程序退出时报 1；与 App 代码无关，
  每次复现一致。单元测试全部是独立进程跑的，不受影响。

## 未在板上验证（必须板上核对，见清单）

- 全部板上行为：光标、壁纸列表、环形拖动、随机壁纸门、手机拿地址、
  **软切换（不经过 rmmod、类型核对正确）、扫描/重启模块软重置**、
  版本行显示、**上传自动更新壁纸、壁纸预览缩放（清单 16/17/18）**。
  **宿主机证明不了板上结果**，只证明了逻辑和数值。
- **已知限制（时钟）：**采用比较依赖文件 mtime。板子无 RTC，若开机
  WiFi 没连上、NTP 没对上时（时间屏显示 1970 年），上传文件的
  mtime 会比 CURRENT（上次对上时写的）老，自动采用会被拦住——先
  连 WiFi 对上时再上传，或手动去本地列表设一次。时间屏上的时钟就
  是判断标准。
- 若切换完成、日志显示 `listening=1`，手机仍拿 APIPA：请按清单报
  OFFER/ACK 序列回来，不要只说“还是不行”——下一步再查驱动层
  （GTK / pertid），不是服务器。

---

## 板上核对清单（请逐项回）

1. **密码光标：**在 WiFi 密码框里连续打字 30 秒，光标是否原地不动、
   不乱跳。
2. **壁纸列表：**进壁纸设置，什么都不动，左侧列表是否静止不动
   （直到你点它才变）。
3. **环形菜单：**拖动旋转，是否跟手、无卡顿；菜单页上是否还有壁纸
   列表重影。
4. **随机壁纸门：**网页上传 → 退出上传 → 连上 WiFi → 点“随机壁纸”：
   是否**不再**出现假“无网络”，且下载正常跑、跑完显示“随机预览已就绪”。
5. **手机拿地址（最重要）：**手机连 V3s-AP，必须拿到 **192.168.10.x**，
   不是 169.254.x。看串口：应先有 `OFFER 192.168.10.20 to <手机MAC>`，
   接着有 `ACK`（或 `REQUEST`）。若 OFFER 每 2 秒重复、始终无 ACK：
   手机上“忽略此网络”后重连一次，把 OFFER/ACK 序列报回来。
   **先试 workaround（不用重编）：**`ip addr flush dev wlan0;
   ip addr add 192.168.10.1/24 broadcast 192.168.10.255 dev wlan0;
   ip link set wlan0 up`，再重连手机。
6. **接口广播：**`ip addr show wlan0` 应显示
   `inet 192.168.10.1/24 brd 192.168.10.255 scope global wlan0`。
   若仍无 `brd`，把完整输出贴回来。**用 `ip addr` 查，不要用
   `ifconfig`**（01:27 已证明 `ip addr` 无 brd 即 IFA_BROADCAST
   为 0.0.0.0）。
7. **DHCP 状态：**`ps | grep dhcp_server` 应有进程；`cat /proc/net/udp`
   应有 `00000000:0043`（UDP 67）。
8. **截图与空间：**`df /data` 剩余空间 + `ls /data/screenshots | wc -l`
   截图数（本版起最多 40 个文件）；症状是否随截图积累复发。
9. **软切换（本版最重要）：**AP ↔ 客户端来回切几次，切换应完成、
   **串口日志里不应出现任何 `rmmod` 行、也不应出现
   `驱动卸载超时` verdict**。切完立刻 `iw dev wlan0 info`：
   客户端模式应显示 `type managed`，AP 模式应显示 `type AP`；
   若类型不对或日志出现 `mode: soft switch failed (...)`，
   把那一行**原样**贴回来（不要只说“还是不行”）。
   若日志出现 `falling back to driver reload`，说明软切换失败走了
   回落——同样把失败原因那一行原样贴回来。
   只有回落时才可能再卡 rmmod；若回落卡住，从另一串口看 `ps` 里
   rmmod 是否 D 状态——**D 状态杀不掉，只能断电重启；
   `safe_reboot.sh` 会在同一处 rmmod 卡住，别指望它**。
10. **版本行：**设备详情屏应有一行“程序版本：v2.2”。
11. **串口里 `input input2: Poll touch data failed: -22`**：NS2009 触摸
    驱动的报错，**与 DHCP 无关**，是另一个小问题，本版没动它。
12. **上传自动更新壁纸（本版新功能，最重要）：**壁纸设置 → 网页上传
    → 手机传一张图 → **不用回首页、不用点本地列表**，上传成功后
    200ms 内壁纸屏预览应变成新图，状态行显示“网页上传成功，已设为
    系统壁纸”，串口有一行 `web upload adopted as current wallpaper`；
    点“退出上传”切回 WiFi、再回首页，时间屏背景应是新图（不是旧图）。
    若没变：先看时间屏时钟是不是 1970 年（见“已知限制”），再把
    `/data/wallpaper.truecolor` 与 `/data/wallpaper/current.truecolor`
    的大小/mtime（`ls -l --time-style=full-iso`）报回来。
13. **扫描热点（软重置）：**点“扫描热点”，应直接出列表，串口日志
    里不应出现 `rmmod` 行；若出现 `scan: soft reset failed, falling
    back to driver reload`，把原因行原样贴回来。
14. **重启网络模块（软重置）：**点“重启网络模块”，状态行应显示
    “网络模块已重启”，串口日志里不应出现 `rmmod` 行；若出现
    `restart wifi module: soft reset failed, falling back to driver
    reload`，把原因行原样贴回来。注意：重启后不自动重连（与 v1.9.2
    相同），需再点扫描或选热点连接。
15. **`iw set type` 在本板是否可用：**若日志出现 `trying iw set type
    managed/__ap` 后仍失败（类型核验不过或 `iw` 报错），把 `iw dev
    wlan0 set type managed` / `__ap` 在串口手动跑的完整输出贴回来——
    这个 staging 驱动可能不支持 `set type`，那时再改方案。
16. **预览整图（本版新功能，最重要）：**壁纸设置 → 点左侧列表任意
    一张图，右侧预览框应显示**整张图等比缩小后的样子**（800×480
    的图缩成 317×190、左右各留约 21px 空边），不是只显示左上角
    一块；点“随机壁纸”下载完、网页上传采用后，预览同样是整图
    缩小。若预览仍是左上角裁切，把现象报回来。
17. **预览不改时间屏壁纸（本版修的隐患）：**在壁纸屏点本地列表
    预览几张图（不点“设为壁纸”），再点左上角返回菜单 → 回首页，
    时间屏背景应**还是原来那张壁纸**，不能变成最后预览的那张。
    若变了，把操作顺序报回来。
18. **小图不拉伸：**若本地有一张比 360×190 小的图片（如
    200×100），点它预览应居中原尺寸显示，不能被拉大铺满框。
19. **版本行：**设备详情屏应有一行“程序版本：v2.2”。
20. **B 单文件（本版改动，最重要）：**连上 WiFi 后点几次“随
    机壁纸”（或等自动更新跑几次），`ls /data/wallpaper/net/` 应始
    终只有 1 个文件 `current.jpg`，且 `ls /data/wallpaper/picsum_*`
    不应再出现新的 `picsum_*.truecolor` 文件（只下 jpg，不再写
    .truecolor）。串口日志应有 `random wallpaper: downloaded to B`。
21. **网页上传进本地列表（本版新功能）：**手机传一张图，上传采用
    后左侧列表里应多出一项 `upload_<时间>.truecolor`；点它预览、
    点“设为壁纸”都正常。
22. **保存网络壁纸（本版新功能）：**点“随机壁纸”预览一张网络图
    后，预览框下方的“保存网络壁纸”按钮应可用，点它状态行显示“已
    保存到本地：saved_<时间>.jpg”，左侧列表多出一项；再点一次应
    显示“已在本地”，列表不再多一项。预览本地图时该按钮应是灰的。
23. **来源=本地时随机只动预览（本版新功能）：**壁纸来源设“本地”，
    点“随机壁纸”，预览应换成新图，但回首页时间屏壁纸不变；来源设
    “网络” + 自动更新开着时，到点自动换图应同时换时间屏壁纸。
24. **旧缓存清理（本版新功能）：**首次进壁纸屏，串口应有一行
    `cache migration: removed N stale picsum_*.truecolor`（N 是原来
    攒下的张数；没有旧缓存时无此行）；`ls /data/wallpaper/` 里旧的
    `picsum_*.truecolor` 应已不在，`picsum_*.jpg` 还在。
25. **F 上限：**本地库满 50 张后再保存/上传，状态行应提示“本地已
    满，已删除最旧一张”，且 `ls /data/wallpaper/ | wc -l` 不再增长。
    （50 张要攒很久，平时不用刻意测；只在你发现列表特别长时看一眼。）
26. **预览快照：设为壁纸（本版新功能，最重要）：**壁纸设置 →
    点左侧列表预览一张本地图（记住它），串口上删掉它的源文件
    （如 `rm /data/wallpaper/<那张图>`），再点“设为壁纸”——
    **应仍能应用成功**，回首页时间屏背景是刚才预览的那张图（快
    照里还留着它），而不是“文件损坏”。同理：预览一张网络图后，
    再点一次“随机壁纸”下载新图、趁新预览还没出来时点“设为壁纸”，
    应用的应是当时预览的那张，不是后来下载的那张。
27. **预览快照：保存网络壁纸（本版新功能）：**同上，预览一张网络
    图后，在下载下一张之前点“保存网络壁纸”，左侧列表多出的
    `saved_<时间>.jpg` 应是预览的那张图；点它预览、点“设为壁纸”
    都正常。

## 其他说明

- 用户 00:40 的问题直接回答：**卸载顺序和 safe_reboot 是一样的**
  （杀进程 → 删 socket → wlan0 down → rmmod → insmod → 起进程），
  本版还补齐了 safe_reboot 有、App 原来缺的杀 udhcpc 和删 hostapd
  socket 两步。**差别在 App 切换时还活着**，rmmod 期间可能有人动驱动
  ——本版用静默窗口防住，用 rmmod 超时兜底。**v2.0.4 第二阶段补充：
  主路径现在根本不卸载（软切换，见“软切换”一节），上面说的卸载
  顺序只在回落时走一次。**
- 00:58 的 inode 教训：查 UDP 67 占位者必须用**新鲜** inode（每次从
  `/proc/net/udp` 现读再 `ls -l /proc/*/fd/* | grep 'socket:[<inode>]'`），
  旧快照的 inode 重启后就变了，查不到 owner 不代表没人占。
- 若 WPA2 AP 在本版两个修复（显式广播 + 单播服务器）后仍拿不到地址：
  试一次开放式 AP（hostapd.conf 里 wpa=0，见仓库
  `scripts/hostapd-open.conf`）——开放式能通、WPA2 不通，GTK 路径才
  重新成为嫌疑，下一步是 pertid / 驱动工作，不是服务器。在此之前，
  GTK 理论是未证明的。
- v2.1 网络逻辑（开机卸/装驱动连保存的 WiFi；扫描先软切换再扫；
  重启模块软重置回 STATION；网页上传软切换回 AP；退出上传已是
  STATION 则不动、AP 则软切换回 STATION 并连上次可用 WiFi；
  联网时 NTP 每 30 分钟自动同步；壁纸来源网络按周期下载、本地按周期
  轮换预览）**不在本版**，下个版本再做。**注意：其中第 2–5 条的
  “卸/装驱动”已在本版改为“软切换为主、rmmod 只作回落”，v2.1 按
  改后的口径做，不按 2026-11-30 23:48 定稿时的旧 wording。**开机
  第 1 条（卸/装驱动连保存的 WiFi）不在此改动内——开机时驱动还没
  加载，没有软切换可做，仍走卸/装。
