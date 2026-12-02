/* v3s_chat LVGL 对话屏，800x480，LVGL 8.3。设计说明见 ui_chat.h。
 * v2.7: 接进时钟主程序（原 v3s_chat v1 的独立屏）：
 *  - 顶栏改走标准 mk_topbar(scr_chat, "AI 对话")：标题居中，返回按钮
 *    在右下角（662,434），与其它屏一致；顶部 48px 是 toast 手势区，
 *    那里不再放按钮（v2.2 教训：顶栏按钮会吞掉下拉手势）。
 *    返回直接回菜单（goto_menu_cb）；对话屏只从菜单进，所以
 *    return_scr 恒等于 scr_menu，不再另记。
 *  - 屏在 main() 里随其它屏一起预建（ui_chat_build），toast_init 才能
 *    给它挂手势；ui_chat_show() 只切屏。
 *  - 布局随顶栏下移 12px：历史区 y 48->60，状态 306->318，清空
 *    300->312，输入/发送 340->352；键盘仍为 800x96 贴底。
 * 其余不变：网络在 worker 线程、结果 lv_async_call 回 LVGL 线程、
 * 键盘聚焦弹出/发送后隐藏、历史最近 3 轮、屏上文本上限 8KB、
 * 配置读 /data/chat.conf（v2.6 网页已能写 Key），环境变量优先。
 * v2.10 (user 2026-12-02, v2.9 板测反馈)：键盘加高到 160
 * (800x160, y=320..480，每行约 40px)，其余控件按新布局重排：
 * 历史区 (12,60) 508x144；状态 (12,210)；输入行 y=232，
 * 输入 (12,232) 581x44，发送 (607,232) 130x44；候选栏
 * (12,282) 776x36；返回菜单/清空/发送左沿全部 x=607、宽全部
 * 130，竖着一列（清空 (607,168) 130x40）。历史区滚动修复：
 * v2.8 加的 LV_STATE_DISABLED 让 lv_obj_hit_test 永远 false，
 * 按压落到 scr_chat 上所以拖不动；改成不清 CLICK_FOCUSABLE +
 * cursor_click_pos(false)，永不抢焦点、不绑键盘，只保留滚动。
 * 拼音输入法（GB2312 一二级，见 pinyin.h/pinyin_data.c）：输入框
 * 里光标前的连续拉丁字母当作拼音，候选栏（输入框与键盘之间，
 * y=282）出候选字点选；空格/标点提交首选（标点提交时转全角，
 * 如 "ni," -> "你，"），数字键 1-8 选当页第 N 个候选，✓ 键提交
 * 首选。无声调（"zhong" 出 中/种/重），ü 打
 * v（"lv" 出 绿，排第 4 -- 频率顺序，见 pinyin.h）。候选按 Jun Da
 * 字频排（最常用字在前），不是 GB2312 顺序（那会把 呢/艾排在
 * "ni"/"yi" 首位，空格键就打错字）。16px 字库已含全部 6763 个
 * 字，候选永不空白。 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "lvgl/lvgl.h"
#include "common.h"
#include "chat.h"
#include "pinyin.h"
#include "ui_chat.h"

#define CHAT_HIST_MAX 6          /* 最近 3 轮 */
#define CHAT_HIST_TEXT 8192      /* 屏上历史文本上限 */
#define CHAT_INPUT_MAX 512

static lv_obj_t *ta_hist;        /* 历史：只读 textarea（可滚） */
static lv_obj_t *ta_input;       /* 输入框 */
static lv_obj_t *kb;             /* 键盘 */
static lv_obj_t *btn_send;
static lv_obj_t *label_status;

static char hist_text[CHAT_HIST_MAX][2048];
static const char *hist_role[CHAT_HIST_MAX];
static int hist_n;
static char hist_view[CHAT_HIST_TEXT];
static pthread_t worker;
static int worker_busy;
static chat_cfg_t g_cfg;

/* ---- 历史文本（屏上显示用）---- */
static void hist_view_rebuild(void)
{
    size_t off = 0;
    int i;
    hist_view[0] = '\0';
    for (i = 0; i < hist_n; i++) {
        /* v2.9: ">" = 我发的，"< " = AI 回的（用户确认）。 */
        const char *who = !strcmp(hist_role[i], "user") ? "> " : "< ";
        size_t need = strlen(who) + strlen(hist_text[i]) + 2;
        if (off + need >= sizeof(hist_view)) break; /* 超了就丢旧的，不截断显示 */
        off += (size_t)snprintf(hist_view + off, sizeof(hist_view) - off,
                                "%s%s\n", who, hist_text[i]);
    }
    if (ta_hist) {
        lv_textarea_set_text(ta_hist, hist_view);
        lv_textarea_set_cursor_pos(ta_hist, LV_TEXTAREA_CURSOR_LAST);
    }
}

static void hist_push(const char *role, const char *text)
{
    if (hist_n + 1 > CHAT_HIST_MAX) {
        memmove(hist_text, hist_text + 2, sizeof(hist_text[0]) * (CHAT_HIST_MAX - 2));
        memmove(hist_role, hist_role + 2, sizeof(hist_role[0]) * (CHAT_HIST_MAX - 2));
        hist_n -= 2;
    }
    {
        size_t tn = strlen(text);
        if (tn >= sizeof(hist_text[0])) tn = sizeof(hist_text[0]) - 1;
        memcpy(hist_text[hist_n], text, tn);
        hist_text[hist_n][tn] = '\0';
    }
    hist_role[hist_n] = role;
    hist_n++;
}

/* ---- worker 线程：网络请求，完成后回 LVGL 线程 ---- */
typedef struct {
    char reply[CHAT_MAX_REPLY];
    char err[CHAT_MAX_ERR];
    int ok;
} chat_result_t;

static void chat_result_cb(void *param)
{
    chat_result_t *r = (chat_result_t *)param;
    worker_busy = 0;
    if (label_status) lv_label_set_text(label_status, r->ok ? "就绪" : "失败，点发送重试");
    if (r->ok) {
        hist_push("assistant", r->reply);
        hist_view_rebuild();
    } else if (label_status) {
        lv_label_set_text(label_status, r->err);
    }
    if (btn_send) lv_obj_clear_state(btn_send, LV_STATE_DISABLED);
    free(r);
}

static void *chat_worker(void *arg)
{
    char *question = (char *)arg;
    chat_result_t *r = (chat_result_t *)calloc(1, sizeof(*r));
    const char *roles[CHAT_HIST_MAX];
    const char *texts[CHAT_HIST_MAX];
    int i;
    if (!r) { free(question); return NULL; }
    for (i = 0; i < hist_n; i++) { roles[i] = hist_role[i]; texts[i] = hist_text[i]; }
    r->ok = (chat_ask_multi(&g_cfg, roles, texts, hist_n,
                            r->reply, sizeof(r->reply),
                            r->err, sizeof(r->err)) == 0);
    free(question);
    lv_async_call(chat_result_cb, r);
    return NULL;
}

/* v2.8: (re-)read the chat config and reflect the key state in the status
 * label. The old code loaded the config exactly once, on the first send,
 * and latched it (g_cfg_loaded) -- so a key filled in afterwards, e.g.
 * via the v2.6 web page, never took effect until the app restarted.
 * Now the config is re-read on every show, and re-checked on send while
 * no key is set; once a key is loaded it is kept (no re-read per send). */
static void chat_reload_config(void)
{
    chat_default_config(&g_cfg);
    chat_load_config("/data/chat.conf", &g_cfg);
    chat_load_config("./chat.conf", &g_cfg);
    if (label_status)
        lv_label_set_text(label_status, g_cfg.api_key[0] ?
            "就绪" : "未设 API Key：先在 /data/chat.conf 填 api_key");
}

/* ---- v2.9: 拼音输入法（无声调，单音节）----
 * The LVGL keyboard is Latin-only, so composition is derived from the
 * input text itself: the run of [a-zA-Z] immediately before the cursor
 * IS the pinyin buffer. Nothing is intercepted on the key path -- the
 * VALUE_CHANGED handler below just reads the text back, so backspace,
 * cursor moves and the keyboard's own editing all keep working.
 *   - run is a valid syllable -> candidate bar shows its chars
 *     (GB2312 order, level 1 first; 8 per page, < > to page).
 *   - space / punctuation typed after a valid run -> the run becomes
 *     the FIRST candidate, the typed char stays ("ni," -> "你，").
 *   - digit 1-8 typed after a valid run -> selects that candidate on
 *     the current page (the digit itself is swallowed); a digit past
 *     the page is ignored (deleted, composition continues).
 *   - tap a candidate / keyboard ✓ -> the run becomes that char.
 *   - a run that is not a syllable ("wifi") stays Latin, no bar.
 * Cursor positions in LVGL 8.3 textarea are CHARACTER indices (the
 * ins/cut helpers convert to bytes internally); this code works in
 * bytes and converts explicitly, and always rewrites the whole text
 * with lv_textarea_set_text + set_cursor_pos (never ins/cut), so the
 * multi-byte cursor behaviour stays exact. */
#define IME_PAGE_SIZE 8
static lv_obj_t *ime_bar = NULL;              /* candidate bar (hidden unless composing) */
static lv_obj_t *ime_cand_btn[IME_PAGE_SIZE];
static lv_obj_t *ime_prev_btn = NULL, *ime_next_btn = NULL;
static const uint16_t *ime_list = NULL;       /* current candidates (static table) */
static int ime_cnt = 0, ime_page = 0;
static char ime_syl[8] = "";                  /* current syllable, lowercased */
static int ime_busy = 0;                      /* re-entrancy guard for set_text */

static int utf8_char_len(unsigned char c)
{
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

/* byte index of the cursor (char index -> bytes, walking UTF-8) */
static int ime_cursor_byte(const char *txt, uint32_t cursor_char)
{
    int byte = 0;
    uint32_t ch = 0;
    while (txt[byte] && ch < cursor_char) {
        byte += utf8_char_len((unsigned char)txt[byte]);
        ch++;
    }
    return byte;
}

/* Latin run [a-zA-Z] immediately before byte pos `end` in txt.
 * Returns the run length in bytes (0 = none); *run_start is its first
 * byte. The syllable is lowercased into syl_out (size 8: max 6 + NUL). */
static int ime_run_before(const char *txt, int end, int *run_start, char *syl_out)
{
    int i = end, n = 0;
    while (i > 0) {
        unsigned char c = (unsigned char)txt[i - 1];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) break;
        i--;
        n++;
    }
    if (run_start) *run_start = i;
    if (syl_out) {
        int k;
        for (k = 0; k < n && k < 7; k++) {
            char c = txt[i + k];
            syl_out[k] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
        }
        syl_out[k] = '\0';
    }
    return n;
}

static void ime_hide_bar(void)
{
    ime_list = NULL;
    ime_cnt = 0;
    ime_page = 0;
    ime_syl[0] = '\0';
    if (ime_bar) lv_obj_add_flag(ime_bar, LV_OBJ_FLAG_HIDDEN);
}

/* fill the candidate buttons for the current page (0-based) */
static void ime_fill_page(void)
{
    int i;
    if (!ime_bar) return;
    for (i = 0; i < IME_PAGE_SIZE; i++) {
        int idx = ime_page * IME_PAGE_SIZE + i;
        lv_obj_t *b = ime_cand_btn[i];
        if (!b) continue;
        if (idx < ime_cnt) {
            char u8[4];
            int n = pinyin_utf8_encode(ime_list[idx], u8);
            u8[n] = '\0';
            lv_obj_t *l = lv_obj_get_child(b, 0);
            if (l) lv_label_set_text(l, u8);
            lv_obj_clear_flag(b, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (ime_prev_btn) {
        if (ime_page > 0) lv_obj_clear_flag(ime_prev_btn, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(ime_prev_btn, LV_OBJ_FLAG_HIDDEN);
    }
    if (ime_next_btn) {
        if ((ime_page + 1) * IME_PAGE_SIZE < ime_cnt)
            lv_obj_clear_flag(ime_next_btn, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(ime_next_btn, LV_OBJ_FLAG_HIDDEN);
    }
}

static void ime_show_bar(void)
{
    if (!ime_bar) return;
    ime_fill_page();
    lv_obj_clear_flag(ime_bar, LV_OBJ_FLAG_HIDDEN);
}

/* replace the Latin run before the cursor with one candidate char
 * (UTF-8, n bytes). Returns 1 if a run was replaced. */
static int ime_replace_run(const char *u8, int n)
{
    const char *txt;
    uint32_t cur_ch;
    int cur_byte, run_start, run_len;
    char syl[8];
    char buf[CHAT_INPUT_MAX + 4];
    size_t head, tail, total;
    int head_chars, i;
    if (!ta_input || !u8 || n <= 0) return 0;
    txt = lv_textarea_get_text(ta_input);
    if (!txt) return 0;
    cur_ch = lv_textarea_get_cursor_pos(ta_input);
    cur_byte = ime_cursor_byte(txt, cur_ch);
    run_len = ime_run_before(txt, cur_byte, &run_start, syl);
    if (run_len <= 0) return 0;
    if (ime_syl[0] && strcmp(syl, ime_syl) != 0) {
        /* the bar is up for another syllable (the text changed under
         * us); refuse rather than replace the wrong run. */
        return 0;
    }
    head = (size_t)run_start;
    tail = strlen(txt + cur_byte);
    total = head + (size_t)n + tail;
    if (total >= sizeof(buf)) return 0;
    memcpy(buf, txt, head);
    memcpy(buf + head, u8, (size_t)n);
    memcpy(buf + head + n, txt + cur_byte, tail + 1);
    /* char index of the cursor after the inserted char */
    head_chars = 0;
    for (i = 0; i < run_start;) {
        i += utf8_char_len((unsigned char)txt[i]);
        head_chars++;
    }
    ime_busy = 1;
    lv_textarea_set_text(ta_input, buf);
    lv_textarea_set_cursor_pos(ta_input, head_chars + 1);
    ime_busy = 0;
    ime_hide_bar();
    return 1;
}

/* select candidate idx (page-relative 0..7) */
static void ime_select_page_idx(int idx)
{
    int gidx;
    char u8[4];
    int n;
    if (!ime_list || idx < 0 || idx >= IME_PAGE_SIZE) return;
    gidx = ime_page * IME_PAGE_SIZE + idx;
    if (gidx >= ime_cnt) return;
    n = pinyin_utf8_encode(ime_list[gidx], u8);
    u8[n] = '\0';
    ime_replace_run(u8, n);
}

static void ime_cand_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    (void)lv_event_get_current_target(e);
    ime_select_page_idx((int)(intptr_t)lv_event_get_user_data(e));
}

static void ime_page_cb(lv_event_t *e)
{
    int dir;
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    (void)lv_event_get_current_target(e);
    dir = (int)(intptr_t)lv_event_get_user_data(e);
    if (dir < 0 && ime_page > 0) ime_page--;
    else if (dir > 0 && (ime_page + 1) * IME_PAGE_SIZE < ime_cnt) ime_page++;
    else return;
    ime_fill_page();
}

/* The composition engine. Runs on every VALUE_CHANGED of the input:
 * derive the pinyin run from the text, commit on space/punct/digit,
 * or show the candidate bar. Called with ime_busy set while we rewrite
 * the text ourselves, so the nested VALUE_CHANGED is a no-op. */
static void ime_update(void)
{
    const char *txt;
    uint32_t cur_ch;
    int cur_byte, run_start, run_len;
    char syl[8];
    const uint16_t *list = NULL;
    int cnt;
    if (!ta_input || ime_busy) return;
    txt = lv_textarea_get_text(ta_input);
    if (!txt || !txt[0]) { ime_hide_bar(); return; }
    cur_ch = lv_textarea_get_cursor_pos(ta_input);
    cur_byte = ime_cursor_byte(txt, cur_ch);
    if (cur_byte <= 0) { ime_hide_bar(); return; }

    /* commit triggers: the char just before the cursor is a space,
     * punctuation or digit, and a valid syllable sits before it. */
    {
        unsigned char prev = (unsigned char)txt[cur_byte - 1];
        if (prev == ' ' || prev == ',' || prev == '.' ||
            prev == '!' || prev == '?' || prev == ';' || prev == ':' ||
            (prev >= '0' && prev <= '9')) {
            int pre_start, pre_len;
            char pre_syl[8];
            pre_len = ime_run_before(txt, cur_byte - 1, &pre_start, pre_syl);
            if (pre_len > 0 && pre_len <= 6) {
                cnt = pinyin_lookup(pre_syl, &list);
                if (cnt > 0) {
                    /* rebuild: text[0..pre_start) + candidate +
                     * text[cur_byte..] (the space/punct/digit stays,
                     * except a digit 1-8 selects instead of staying).
                     * ASCII punctuation becomes full-width on commit
                     * (, -> ，, . -> 。, ! -> ！, ? -> ？, ; -> ；,
                     * : -> ：) -- a Chinese sentence typed with the
                     * Latin keyboard should not end up half-width;
                     * space and digits stay as typed. */
                    int sel = 0;   /* candidate index (global) */
                    int keep = 1;  /* keep the trigger char */
                    const char *keep_u8 = NULL;  /* full-width replacement */
                    int keep_len = 1;            /* bytes of the kept char */
                    char u8[4];
                    int n, total;
                    char buf[CHAT_INPUT_MAX + 8];
                    size_t head = (size_t)pre_start;
                    size_t tail = strlen(txt + cur_byte);
                    switch (prev) {
                        case ',': keep_u8 = "，"; keep_len = 3; break;
                        case '.': keep_u8 = "。"; keep_len = 3; break;
                        case '!': keep_u8 = "！"; keep_len = 3; break;
                        case '?': keep_u8 = "？"; keep_len = 3; break;
                        case ';': keep_u8 = "；"; keep_len = 3; break;
                        case ':': keep_u8 = "："; keep_len = 3; break;
                        default: break;
                    }
                    if (prev >= '1' && prev <= '8') {
                        int want = (prev - '0') - 1;
                        /* digit selects within the CURRENT page if the
                         * bar is up for this syllable, else page 0. */
                        int base = 0;
                        if (ime_list && ime_cnt > 0 && strcmp(pre_syl, ime_syl) == 0)
                            base = ime_page * IME_PAGE_SIZE;
                        if (base + want < cnt) { sel = base + want; keep = 0; }
                        else { sel = -1; keep = 0; } /* past the page: swallow the digit */
                    }
                    if (sel < 0) {
                        /* swallow the digit, composition continues.
                         * Copy the run from the ORIGINAL text (not
                         * pre_syl, which is lowercased) so "Ni" stays
                         * "Ni". */
                        if (head + tail >= sizeof(buf)) return;
                        memcpy(buf, txt, head);
                        memcpy(buf + head, txt + pre_start, (size_t)pre_len);
                        memcpy(buf + head + pre_len, txt + cur_byte, tail + 1);
                        /* cursor: chars before pre_start + pre_len */
                        {
                            int hc = 0, i = 0;
                            while (i < pre_start) { i += utf8_char_len((unsigned char)txt[i]); hc++; }
                            ime_busy = 1;
                            lv_textarea_set_text(ta_input, buf);
                            lv_textarea_set_cursor_pos(ta_input, hc + pre_len);
                            ime_busy = 0;
                        }
                        ime_hide_bar();
                        return;
                    }
                    n = pinyin_utf8_encode(list[sel], u8);
                    u8[n] = '\0';
                    total = (int)(head + (size_t)n + (keep ? (size_t)keep_len : 0) + tail);
                    if (total >= (int)sizeof(buf)) return;
                    memcpy(buf, txt, head);
                    memcpy(buf + head, u8, (size_t)n);
                    if (keep) {
                        if (keep_u8) memcpy(buf + head + n, keep_u8, (size_t)keep_len);
                        else buf[head + n] = (char)prev;
                    }
                    memcpy(buf + head + n + (keep ? (size_t)keep_len : 0), txt + cur_byte, tail + 1);
                    {
                        int hc = 0, i = 0;
                        while (i < pre_start) { i += utf8_char_len((unsigned char)txt[i]); hc++; }
                        ime_busy = 1;
                        lv_textarea_set_text(ta_input, buf);
                        lv_textarea_set_cursor_pos(ta_input, hc + 1 + (keep ? 1 : 0));
                        ime_busy = 0;
                    }
                    ime_hide_bar();
                    return;
                }
            }
            /* trigger char with no valid run before it: plain text. */
            ime_hide_bar();
            return;
        }
    }

    /* plain composition: Latin run before the cursor */
    run_len = ime_run_before(txt, cur_byte, &run_start, syl);
    if (run_len <= 0 || run_len > 6) { ime_hide_bar(); return; }
    cnt = pinyin_lookup(syl, &list);
    if (cnt <= 0) { ime_hide_bar(); return; }
    if (strcmp(syl, ime_syl) != 0) ime_page = 0;  /* new syllable: first page */
    snprintf(ime_syl, sizeof(ime_syl), "%s", syl);
    ime_list = list;
    ime_cnt = cnt;
    ime_show_bar();
}

static void send_question(const char *q)
{
    char *copy;
    pthread_attr_t attr;
    if (worker_busy || !q || !q[0]) return;
    if (!g_cfg.api_key[0]) {
        chat_reload_config();   /* key may have been filled since show */
        if (!g_cfg.api_key[0]) return; /* status already set by reload */
    }
    hist_push("user", q);
    hist_view_rebuild();
    if (label_status) lv_label_set_text(label_status, "思考中…");
    if (btn_send) lv_obj_add_state(btn_send, LV_STATE_DISABLED);
    copy = strdup(q);
    if (!copy) { worker_busy = 0; return; }
    worker_busy = 1;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&worker, &attr, chat_worker, copy) != 0) {
        free(copy);
        worker_busy = 0;
        if (label_status) lv_label_set_text(label_status, "创建线程失败");
        if (btn_send) lv_obj_clear_state(btn_send, LV_STATE_DISABLED);
    }
    pthread_attr_destroy(&attr);
}

/* ---- 事件回调：必须用 current_target（见头文件坑）---- */
static void send_btn_cb(lv_event_t *e)
{
    lv_obj_t *ta;
    const char *q;
    /* v2.7: q 指向输入框的内部文本缓冲 -- 必须先拷出来再清空输入框，
     * 否则 lv_textarea_set_text(ta, "") 会把 q 指的串也清空，send_question
     * 收到空串直接返回，发送永远发不出去（v2.7 宿主机测试抓出）。 */
    char buf[CHAT_INPUT_MAX + 1];
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    (void)lv_event_get_current_target(e);
    ta = ta_input;
    if (!ta) return;
    q = lv_textarea_get_text(ta);
    if (!q || !q[0]) return;
    snprintf(buf, sizeof(buf), "%s", q);
    lv_textarea_set_text(ta, "");
    if (kb) lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    send_question(buf);
}

/* is obj inside the IME candidate bar (itself or any descendant)? */
static int ime_obj_in_bar(lv_obj_t *o)
{
    while (o) {
        if (o == ime_bar) return 1;
        o = lv_obj_get_parent(o);
    }
    return 0;
}

static void input_ta_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *ta = lv_event_get_current_target(e);
    if (code == LV_EVENT_FOCUSED) {
        if (kb) {
            lv_keyboard_set_textarea(kb, ta);
            lv_obj_clear_flag(kb, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (code == LV_EVENT_DEFOCUSED) {
        /* v2.9: pressing a candidate-bar button also defocuses the
         * input, but the keyboard must stay up (the user is mid-word).
         * At defocus time the indev's active object is the widget
         * being pressed; if it is inside the candidate bar, keep the
         * keyboard. Any other defocus (back button, send, ...) hides
         * it as before. */
        if (kb) {
            lv_obj_t *act = lv_indev_get_obj_act();
            if (!(act && ime_bar && ime_obj_in_bar(act)))
                lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (code == LV_EVENT_VALUE_CHANGED) {
        /* v2.9: every keystroke runs the pinyin composition engine
         * (space/punct/digit commit, candidate bar). ime_busy makes
         * the nested VALUE_CHANGED from our own set_text a no-op. */
        ime_update();
    }
}

/* v2.9: keyboard ✓ (LV_EVENT_READY) and the keyboard-hide key
 * (LV_EVENT_CANCEL). ✓ commits the first candidate if a composition
 * is up, otherwise hides the keyboard (net-screen pattern); the
 * hide key always hides it. LVGL sends READY to the keyboard first,
 * then to the textarea -- handling it here (on the keyboard) is
 * enough, and avoids double-committing from the textarea's copy. */
static void chat_kb_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    (void)lv_event_get_current_target(e);
    if (code == LV_EVENT_READY) {
        if (ime_list && ime_cnt > 0) {
            ime_select_page_idx(0);
            return;
        }
    }
    if (kb) lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
}

static void clear_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    (void)lv_event_get_current_target(e);
    if (worker_busy) return; /* 正在等回复时不清空，避免 worker 读到一半的历史 */
    hist_n = 0;
    hist_view_rebuild();
    if (label_status) lv_label_set_text(label_status, "已清空");
}

/* ---- 对话屏：预建（main() 里随其它屏一起建，见 ui_chat_build）---- */

bool ui_chat_is_shown(void)
{
    return scr_chat && lv_scr_act() == scr_chat;
}

void ui_chat_build(void)
{
    lv_obj_t *btn_clear;
    if (scr_chat) return;
    scr_chat = lv_obj_create(NULL);
    lv_obj_set_size(scr_chat, 800, 480);
    /* v2.9: 返回菜单 at (607,122) -- beside the narrowed history box
     * (red box 2 of the user's annotated screenshot, measured
     * 607-738 x 118-167 -> 130x40 at (607,122)). The only other
     * exception to the v2.4 bottom-right rule is the network screen.
     * Portrait caveat: the chat screen stays a fixed 800x480
     * landscape screen (v2.7) -- in portrait home mode it still shows
     * landscape, the back button stays at (607,122). */
    mk_topbar_back_at(scr_chat, "AI 对话", 607, 122, 130, 40);

    /* 历史区：只读 textarea，LVGL 8.3 里可滚、可换行。
     * v2.10: 键盘加高到 160，历史区缩到 (12,60) 508x144 (60..204)。
     * v2.10 滚动修复：v2.8 在这里加了 LV_STATE_DISABLED（防弹键盘），
     * 但 lv_obj_hit_test 对 DISABLED 控件永远返回 false，按压落到
     * scr_chat（不可滚）上，所以拖动永远滚不动。改成不清
     * CLICK_FOCUSABLE + cursor_click_pos(false)：永不抢焦点、不绑
     * 键盘（键盘只在 input_ta_cb 里绑 ta_input），只保留滚动。 */
    ta_hist = lv_textarea_create(scr_chat);
    lv_obj_set_size(ta_hist, 508, 144);
    lv_obj_align(ta_hist, LV_ALIGN_TOP_LEFT, 12, 60);
    /* v2.8: the chat screen never set a font -- every widget fell back
     * to LV_FONT_DEFAULT (Montserrat 14, no CJK), so all Chinese was
     * invisible (blank 发送/清空 pills, invisible placeholder, status
     * line showing only the Latin fragments). The 16px gb2312 font HAS
     * all of these glyphs; the screen just never asked for it. */
    lv_obj_set_style_text_font(ta_hist, FONT_CJK, 0);
    lv_textarea_set_text(ta_hist, "输入问题，点发送。");
    lv_obj_clear_flag(ta_hist, LV_OBJ_FLAG_CLICK_FOCUSABLE); /* v2.10: 永不抢焦点 */
    lv_textarea_set_cursor_click_pos(ta_hist, false); /* v2.10: 点按不跳光标 */

    label_status = lv_label_create(scr_chat);
    lv_obj_set_style_text_font(label_status, FONT_CJK, 0);
    lv_label_set_text(label_status, "就绪");
    lv_obj_align(label_status, LV_ALIGN_TOP_LEFT, 12, 210);

    /* v2.10: 三个按钮同一 x -- 左沿全部 x=607、宽全部 130，竖着一列。
     * 清空 (607,168) 130x40，改显式 TOP_LEFT 定位（v2.9 是 90x36，
     * TOP_RIGHT -114 在 (596,258)）。 */
    btn_clear = lv_btn_create(scr_chat);
    lv_obj_set_size(btn_clear, 130, 40);
    lv_obj_align(btn_clear, LV_ALIGN_TOP_LEFT, 607, 168);
    {
        lv_obj_t *l = lv_label_create(btn_clear);
        lv_obj_set_style_text_font(l, FONT_CJK, 0);
        lv_label_set_text(l, "清空");
        lv_obj_center(l);
    }
    lv_obj_add_event_cb(btn_clear, clear_btn_cb, LV_EVENT_CLICKED, NULL);

    /* 输入框 + 发送 -- v2.10: 输入行 y=232（键盘加高后重排）。
     * 输入 (12,232) 581x44（右沿 593，与发送左沿留 14px）；
     * 发送 (607,232) 130x44，与返回菜单/清空同一 x。
     * Input bottom 279 (the textarea is 47px tall in practice, see
     * the candidate-bar note below) and candidate-bar bottom 318 are
     * both above the keyboard top (320), so the keyboard can never
     * cover the input or the send button. */
    ta_input = lv_textarea_create(scr_chat);
    lv_obj_set_size(ta_input, 581, 44);
    lv_obj_align(ta_input, LV_ALIGN_TOP_LEFT, 12, 232);
    lv_obj_set_style_text_font(ta_input, FONT_CJK, 0); /* text + placeholder */
    lv_textarea_set_one_line(ta_input, true);
    lv_textarea_set_max_length(ta_input, CHAT_INPUT_MAX);
    lv_textarea_set_placeholder_text(ta_input, "输入问题…");
    lv_obj_add_event_cb(ta_input, input_ta_cb, LV_EVENT_ALL, NULL);

    btn_send = lv_btn_create(scr_chat);
    lv_obj_set_size(btn_send, 130, 44);
    lv_obj_align(btn_send, LV_ALIGN_TOP_LEFT, 607, 232);
    lv_obj_add_event_cb(btn_send, send_btn_cb, LV_EVENT_CLICKED, NULL);
    {
        lv_obj_t *l = lv_label_create(btn_send);
        lv_obj_set_style_text_font(l, FONT_CJK, 0);
        lv_label_set_text(l, "发送");
        lv_obj_center(l);
    }

    /* v2.10: pinyin candidate bar between the input and the keyboard
     * (12,282) 776x36, hidden unless composing. Layout: prev 44px,
     * 8 candidate buttons 76px each (pitch 80), next 44px:
     * 26 + 44 + 4 + 8*76 + 7*4 + 44 = 750, centred with 26px side
     * margins inside the 776px bar.
     * Note the y: the input textarea is 47px tall in practice
     * (lv_textarea_set_one_line resizes it to one line + padding,
     * so the 44px set_size does not hold -- bottom 279), so the bar
     * sits at 282 with a 3px gap, bottom 318, still above the
     * keyboard top (320). pad_all is forced to 0: a plain lv_obj
     * inherits ~20px theme padding, which shifted every button
     * (+21,+21) off its aligned spot in the first build. */
    {
        int i;
        ime_bar = lv_obj_create(scr_chat);
        lv_obj_set_size(ime_bar, 776, 36);
        lv_obj_align(ime_bar, LV_ALIGN_TOP_LEFT, 12, 282);
        lv_obj_set_style_bg_color(ime_bar, lv_color_hex(0x1e242c), 0);
        lv_obj_set_style_border_width(ime_bar, 1, 0);
        lv_obj_set_style_border_color(ime_bar, lv_color_hex(0x333a44), 0);
        lv_obj_set_style_radius(ime_bar, 6, 0);
        lv_obj_set_style_pad_all(ime_bar, 0, 0);
        lv_obj_clear_flag(ime_bar, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(ime_bar, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(ime_bar, LV_OBJ_FLAG_HIDDEN);
        ime_prev_btn = mk_btn(ime_bar, "<", 26, 2, 44, 32, ime_page_cb, (void *)(intptr_t)-1);
        for (i = 0; i < IME_PAGE_SIZE; i++) {
            ime_cand_btn[i] = mk_btn(ime_bar, "", 74 + i * 80, 2, 76, 32,
                                     ime_cand_cb, (void *)(intptr_t)i);
            lv_obj_add_flag(ime_cand_btn[i], LV_OBJ_FLAG_HIDDEN);
        }
        ime_next_btn = mk_btn(ime_bar, ">", 714, 2, 44, 32, ime_page_cb, (void *)(intptr_t)1);
    }

    /* 键盘：默认隐藏，输入框聚焦时弹出（同 ui_net.c 的做法）；
     * v2.10: 800x160（每行约 40px），贴底 y=320..480。
     * v2.10: 收紧主题 padding——默认主题行间距 11px、上下
     * padding 约 10px，160px 高只剩 ~26px 按键；pad_row 4、
     * 上下 4 后按键约 34px 高，高度才真正变成按键尺寸。 */
    kb = lv_keyboard_create(scr_chat);
    lv_obj_set_size(kb, 800, 160);
    lv_obj_set_style_pad_top(kb, 4, 0);
    lv_obj_set_style_pad_bottom(kb, 4, 0);
    lv_obj_set_style_pad_row(kb, 4, 0);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    /* v2.9: ✓ commits the first candidate (or hides the keyboard);
     * the keyboard-hide key hides it. */
    lv_obj_add_event_cb(kb, chat_kb_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, chat_kb_cb, LV_EVENT_CANCEL, NULL);
}

void ui_chat_show(void)
{
    ui_chat_build();
    /* v2.8: re-read the config on show, so a key filled in on the web
     * page (or in /data/chat.conf) takes effect without an app restart;
     * the status label shows the key state right away. */
    chat_reload_config();
    if (kb) lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    ime_hide_bar();   /* v2.9: never carry a stale composition into the screen */
    show(scr_chat);
}
