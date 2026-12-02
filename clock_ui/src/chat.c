/* v3s_chat 网络层：libcurl + 手写 JSON（无 cJSON 依赖）。见 chat.h 头注。 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <curl/curl.h>
#include "chat.h"

/* ---------------- 配置 ---------------- */

void chat_default_config(chat_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    snprintf(cfg->base_url, sizeof(cfg->base_url),
             "https://api.siliconflow.cn/v1");
    snprintf(cfg->model, sizeof(cfg->model),
             "Qwen/Qwen2.5-7B-Instruct");
    snprintf(cfg->ca_bundle, sizeof(cfg->ca_bundle),
             "/etc/ssl/certs/cacert.pem");
    snprintf(cfg->system_prompt, sizeof(cfg->system_prompt),
             "你是一个运行在小屏幕设备上的对话助手，回答简短，每次不超过200字。");
    cfg->max_tokens = 512;
    cfg->timeout_s = 30;
}

static void trim(char *s)
{
    size_t n;
    char *p = s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
}

static void set_str(char *dst, size_t dst_sz, const char *v)
{
    if (v) snprintf(dst, dst_sz, "%s", v);
}

int chat_load_config(const char *path, chat_cfg_t *cfg)
{
    FILE *f;
    char line[1024];
    const char *e;
    if (!path) return -1;
    f = fopen(path, "r");
    if (!f) {
        /* 配置文件不存在也照常应用环境变量（否则 CHAT_API_KEY 会失效） */
        goto env_only;
    }
    while (fgets(line, sizeof(line), f)) {
        char *eq, *k, *v;
        trim(line);
        if (!line[0] || line[0] == '#') continue;
        eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        k = line; v = eq + 1;
        trim(k); trim(v);
        /* 去掉值两侧的引号（"..." 或 '...'） */
        if ((v[0] == '"' || v[0] == '\'') && v[0] == v[strlen(v) - 1] && strlen(v) >= 2) {
            v[strlen(v) - 1] = '\0';
            v++;
        }
        if (!strcmp(k, "base_url"))      set_str(cfg->base_url, sizeof(cfg->base_url), v);
        else if (!strcmp(k, "api_key"))  set_str(cfg->api_key, sizeof(cfg->api_key), v);
        else if (!strcmp(k, "model"))    set_str(cfg->model, sizeof(cfg->model), v);
        else if (!strcmp(k, "ca_bundle")) set_str(cfg->ca_bundle, sizeof(cfg->ca_bundle), v);
        else if (!strcmp(k, "system_prompt")) set_str(cfg->system_prompt, sizeof(cfg->system_prompt), v);
        else if (!strcmp(k, "max_tokens")) cfg->max_tokens = atoi(v);
        else if (!strcmp(k, "timeout_s"))  cfg->timeout_s = atoi(v);
    }
    fclose(f);
env_only:
    /* 环境变量优先于配置文件 */
    e = getenv("CHAT_API_KEY");    if (e && e[0]) set_str(cfg->api_key, sizeof(cfg->api_key), e);
    e = getenv("CHAT_BASE_URL");   if (e && e[0]) set_str(cfg->base_url, sizeof(cfg->base_url), e);
    e = getenv("CHAT_MODEL");      if (e && e[0]) set_str(cfg->model, sizeof(cfg->model), e);
    e = getenv("CHAT_CA_BUNDLE");  if (e && e[0]) set_str(cfg->ca_bundle, sizeof(cfg->ca_bundle), e);
    return f ? 0 : -1; /* 文件缺失时仍已应用环境变量，返回 -1 仅表示未读到文件 */
}

/* ---------------- JSON 写：转义 ---------------- */

typedef struct { char *buf; size_t len, cap; } sbuf_t;

static int sbuf_reserve(sbuf_t *b, size_t extra)
{
    if (b->len + extra + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 1024;
        char *nb;
        while (nc < b->len + extra + 1) nc *= 2;
        nb = (char *)realloc(b->buf, nc);
        if (!nb) return -1;
        b->buf = nb; b->cap = nc;
    }
    return 0;
}

static int sbuf_add(sbuf_t *b, const char *s, size_t n)
{
    if (sbuf_reserve(b, n) != 0) return -1;
    memcpy(b->buf + b->len, s, n);
    b->len += n;
    b->buf[b->len] = '\0';
    return 0;
}

static int sbuf_adds(sbuf_t *b, const char *s) { return sbuf_add(b, s, strlen(s)); }

/* 把一段 UTF-8 文本写成 JSON 字符串内容（不含外层引号）。 */
static int json_escape_into(sbuf_t *b, const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    char tmp[8];
    for (; *p; p++) {
        switch (*p) {
        case '"':  if (sbuf_adds(b, "\\\"") != 0) return -1; break;
        case '\\': if (sbuf_adds(b, "\\\\") != 0) return -1; break;
        case '\n': if (sbuf_adds(b, "\\n") != 0) return -1; break;
        case '\r': if (sbuf_adds(b, "\\r") != 0) return -1; break;
        case '\t': if (sbuf_adds(b, "\\t") != 0) return -1; break;
        case '\b': if (sbuf_adds(b, "\\b") != 0) return -1; break;
        case '\f': if (sbuf_adds(b, "\\f") != 0) return -1; break;
        default:
            if (*p < 0x20) {
                snprintf(tmp, sizeof(tmp), "\\u%04x", *p);
                if (sbuf_adds(b, tmp) != 0) return -1;
            } else {
                if (sbuf_add(b, (const char *)p, 1) != 0) return -1;
            }
            break;
        }
    }
    return 0;
}

/* ---------------- JSON 读：只取 content / error.message ---------------- */

/* 把一个 Unicode 码点写成 UTF-8，返回写入字节数。 */
static int utf8_encode(unsigned cp, char *out)
{
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/*
 * 解析一个 JSON 字符串（*pp 指向开头的 '"'），解码后写入 out。
 * 处理 \" \\ \/ \n \r \t \b \f \uXXXX（含代理对）。
 * 成功返回 0 并把 *pp 移到闭合引号之后；失败返回 -1。
 */
static int json_parse_string(const char **pp, char *out, size_t out_sz)
{
    const char *p = *pp;
    size_t o = 0;
    char tmp[4];
    if (*p != '"') return -1;
    p++;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            switch (*p) {
            case '"':  if (o + 1 < out_sz) out[o++] = '"';  p++; break;
            case '\\': if (o + 1 < out_sz) out[o++] = '\\'; p++; break;
            case '/':  if (o + 1 < out_sz) out[o++] = '/';  p++; break;
            case 'n':  if (o + 1 < out_sz) out[o++] = '\n'; p++; break;
            case 'r':  if (o + 1 < out_sz) out[o++] = '\r'; p++; break;
            case 't':  if (o + 1 < out_sz) out[o++] = '\t'; p++; break;
            case 'b':  if (o + 1 < out_sz) out[o++] = '\b'; p++; break;
            case 'f':  if (o + 1 < out_sz) out[o++] = '\f'; p++; break;
            case 'u': {
                unsigned cp = 0;
                int i, ok = 1;
                for (i = 0; i < 4; i++) {
                    int h = hexval(p[1 + i]);
                    if (h < 0) { ok = 0; break; }
                    cp = (cp << 4) | (unsigned)h;
                }
                if (!ok) return -1;
                p += 5; /* 'u' + 4 位 */
                /* 高代理对：\uD83D\uDE00 这种，合成一个码点 */
                if (cp >= 0xD800 && cp <= 0xDBFF && p[0] == '\\' && p[1] == 'u') {
                    unsigned lo = 0;
                    int j, ok2 = 1;
                    for (j = 0; j < 4; j++) {
                        int h = hexval(p[2 + j]);
                        if (h < 0) { ok2 = 0; break; }
                        lo = (lo << 4) | (unsigned)h;
                    }
                    if (ok2 && lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        p += 6;
                    }
                }
                {
                    int n = utf8_encode(cp, tmp);
                    if (o + (size_t)n < out_sz) { memcpy(out + o, tmp, (size_t)n); o += (size_t)n; }
                }
                break;
            }
            default: /* 未知转义：原样保留该字符 */
                if (o + 1 < out_sz) out[o++] = *p;
                p++;
                break;
            }
        } else {
            if (o + 1 < out_sz) out[o++] = *p;
            p++;
        }
    }
    if (*p != '"') return -1;
    out[o] = '\0';
    *pp = p + 1;
    return 0;
}

/* 在 JSON 文本里找 "key" : "字符串值"，找到则解码进 out。 */
static int json_find_string_value(const char *json, const char *key,
                                  char *out, size_t out_sz)
{
    char pat[64];
    const char *p;
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    p = strstr(json, pat);
    while (p) {
        p += strlen(pat);
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p != ':') { p = strstr(p, pat); continue; }
        p++;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p == '"') {
            /* content 为 null 的情况（流式/空回复）不在此处理 */
            return json_parse_string(&p, out, out_sz);
        }
        if (!strncmp(p, "null", 4)) { out[0] = '\0'; return 0; }
        p = strstr(p, pat);
    }
    return -1;
}

/* ---------------- libcurl ---------------- */

typedef struct { char *buf; size_t len, cap; } resp_t;

static size_t write_cb(void *ptr, size_t size, size_t nmemb, void *user)
{
    resp_t *r = (resp_t *)user;
    size_t n = size * nmemb;
    if (r->len + n + 1 > r->cap) {
        size_t nc = r->cap ? r->cap * 2 : 4096;
        char *nb;
        while (nc < r->len + n + 1) nc *= 2;
        if (nc > 256 * 1024) return 0; /* 响应超过 256KB：直接截断失败 */
        nb = (char *)realloc(r->buf, nc);
        if (!nb) return 0;
        r->buf = nb; r->cap = nc;
    }
    memcpy(r->buf + r->len, ptr, n);
    r->len += n;
    r->buf[r->len] = '\0';
    return n;
}

int chat_ask_multi(const chat_cfg_t *cfg,
                   const char **roles, const char **texts, int n,
                   char *reply, size_t reply_sz,
                   char *err, size_t err_sz)
{
    CURL *curl = NULL;
    struct curl_slist *hdrs = NULL;
    sbuf_t req = {0};
    resp_t resp = {0};
    char url[CHAT_MAX_URL + 32];
    char auth[CHAT_MAX_KEY + 32];
    char *tmp = NULL;
    long http_code = 0;
    CURLcode rc;
    int ret = -1;
    int i;

    if (!cfg || !reply || reply_sz == 0) {
        if (err && err_sz) snprintf(err, err_sz, "参数错误");
        return -1;
    }
    reply[0] = '\0';
    if (!cfg->api_key[0]) {
        snprintf(err, err_sz, "未设置 API Key：请在 chat.conf 里填 api_key，"
                 "或设环境变量 CHAT_API_KEY（Key 不要写进代码/仓库）");
        return -1;
    }

    /* 组请求体：{"model":...,"messages":[...],"max_tokens":512,"stream":false} */
    if (sbuf_adds(&req, "{\"model\":\"") != 0) goto out;
    if (json_escape_into(&req, cfg->model) != 0) goto out;
    if (sbuf_adds(&req, "\",\"messages\":[") != 0) goto out;
    if (cfg->system_prompt[0]) {
        if (sbuf_adds(&req, "{\"role\":\"system\",\"content\":\"") != 0) goto out;
        if (json_escape_into(&req, cfg->system_prompt) != 0) goto out;
        if (sbuf_adds(&req, "\"},") != 0) goto out;
    }
    for (i = 0; i < n; i++) {
        if (sbuf_adds(&req, "{\"role\":\"") != 0) goto out;
        if (json_escape_into(&req, roles[i]) != 0) goto out;
        if (sbuf_adds(&req, "\",\"content\":\"") != 0) goto out;
        if (json_escape_into(&req, texts[i]) != 0) goto out;
        if (sbuf_adds(&req, "\"}") != 0) goto out;
        if (i + 1 < n && sbuf_adds(&req, ",") != 0) goto out;
    }
    {
        char tail[64];
        snprintf(tail, sizeof(tail), "],\"max_tokens\":%d,\"stream\":false}",
                 cfg->max_tokens > 0 ? cfg->max_tokens : 512);
        if (sbuf_adds(&req, tail) != 0) goto out;
    }

    /* base_url 末尾可能带 '/'，先去掉再拼，避免 //chat/completions */
    {
        char base[CHAT_MAX_URL];
        size_t bl;
        snprintf(base, sizeof(base), "%s", cfg->base_url);
        bl = strlen(base);
        while (bl > 0 && base[bl - 1] == '/') base[--bl] = '\0';
        snprintf(url, sizeof(url), "%s/chat/completions", base);
    }

    curl = curl_easy_init();
    if (!curl) { snprintf(err, err_sz, "curl 初始化失败"); goto out; }
    snprintf(auth, sizeof(auth), "Authorization: Bearer %s", cfg->api_key);
    hdrs = curl_slist_append(hdrs, "Content-Type: application/json");
    hdrs = curl_slist_append(hdrs, auth);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, req.buf);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)req.len);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, (long)(cfg->timeout_s > 0 ? cfg->timeout_s : 30));
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    /* 板上时间没对上（1970 年）时 HTTPS 证书会报过期：先 NTP 对时，
     * 不要用 -k/关闭校验绕过。CA 文件存在才显式指定。 */
    if (cfg->ca_bundle[0]) {
        FILE *cf = fopen(cfg->ca_bundle, "r");
        if (cf) { fclose(cf); curl_easy_setopt(curl, CURLOPT_CAINFO, cfg->ca_bundle); }
    }

    rc = curl_easy_perform(curl);
    if (rc != CURLE_OK) {
        snprintf(err, err_sz, "网络请求失败：%s（先确认 WiFi 已连、NTP 已对时）",
                 curl_easy_strerror(rc));
        goto out;
    }
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    if (!resp.buf) { snprintf(err, err_sz, "服务器无响应"); goto out; }

    if (http_code != 200) {
        /* 尽量把服务端的 error.message 透出来（如 401 Key 无效、429 限流） */
        tmp = (char *)malloc(CHAT_MAX_ERR);
        if (tmp && json_find_string_value(resp.buf, "message", tmp, CHAT_MAX_ERR) == 0 && tmp[0]) {
            snprintf(err, err_sz, "HTTP %ld：%s", http_code, tmp);
        } else {
            snprintf(err, err_sz, "HTTP %ld：%s", http_code,
                     resp.len < 200 ? resp.buf : "（响应过长，已省略）");
        }
        goto out;
    }
    /* 正常路径：取 choices[0].message.content。
     * 注意 "content" 也可能先出现在 usage 等位置，这里先找 message 段：
     * 简单起见直接找第一个 content——choices 在最前，实测够用；
     * 若服务端返回结构变化，下面的 -1 会如实报错而不是编造回复。 */
    if (json_find_string_value(resp.buf, "content", reply, reply_sz) != 0) {
        snprintf(err, err_sz, "响应解析失败：未找到 content（原始响应前 200 字节：%.200s）",
                 resp.buf);
        goto out;
    }
    ret = 0;

out:
    free(tmp);
    free(req.buf);
    free(resp.buf);
    if (hdrs) curl_slist_free_all(hdrs);
    if (curl) curl_easy_cleanup(curl);
    return ret;
}

int chat_ask(const chat_cfg_t *cfg, const char *prompt,
             char *reply, size_t reply_sz,
             char *err, size_t err_sz)
{
    const char *roles[1] = { "user" };
    const char *texts[1] = { prompt };
    return chat_ask_multi(cfg, roles, texts, 1, reply, reply_sz, err, err_sz);
}
