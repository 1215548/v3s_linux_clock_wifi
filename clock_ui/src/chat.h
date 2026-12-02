/*
 * v3s_chat — V3s 对话框的网络层（chat.h / chat.c）
 *
 * 目标：板子（Allwinner V3s，ARM 32-bit，Linux 5.2，老工具链 gcc 8.3）
 * 上跑一个对话框，后台调 OpenAI 兼容的对话 API，默认硅基流动
 * Qwen2.5-7B-Instruct（9B 以下永久免费）。
 *
 * 设计约束（按本项目既有教训）：
 *  - 不在板上跑本地模型：V3s 内存/CPU 跑不动 LLM，只做 HTTPS 客户端。
 *  - 只依赖 libcurl（板上已有静态 curl 8.11.1 + OpenSSL 3.4 + c-ares，
 *    见 ~/workspace/build/v3s_curl），不引入 cJSON 等新依赖：
 *    JSON 请求用手写转义拼，响应用手写解析器只取
 *    choices[0].message.content / error.message。
 *  - 中文回复在 JSON 里常以 \uXXXX 形式出现，必须解码成 UTF-8，
 *    否则 LVGL 屏上显示的是 \u4f60\u597d 这种原文（已在 mock 实测）。
 *  - Key 不进代码、不进仓库：只从 chat.conf 或环境变量读。
 *  - 历史只保留最近 3 轮（6 条消息），控制请求体和内存。
 */
#ifndef V3S_CHAT_H
#define V3S_CHAT_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CHAT_MAX_URL     256
#define CHAT_MAX_KEY     256
#define CHAT_MAX_MODEL   128
#define CHAT_MAX_CA      256
#define CHAT_MAX_SYS     512
#define CHAT_MAX_REPLY   8192
#define CHAT_MAX_ERR     512

typedef struct {
    char base_url[CHAT_MAX_URL];   /* 如 https://api.siliconflow.cn/v1 */
    char api_key[CHAT_MAX_KEY];    /* 只从配置文件/环境变量来 */
    char model[CHAT_MAX_MODEL];    /* 如 Qwen/Qwen2.5-7B-Instruct */
    char ca_bundle[CHAT_MAX_CA];   /* 板上 /etc/ssl/certs/cacert.pem */
    char system_prompt[CHAT_MAX_SYS];
    int  max_tokens;               /* 默认 512，屏小、流量省 */
    int  timeout_s;                /* 默认 30 */
} chat_cfg_t;

/* 缺省配置：硅基流动 + Qwen2.5-7B-Instruct（永久免费档）。 */
void chat_default_config(chat_cfg_t *cfg);

/*
 * 读配置文件（key=value，每行一个，# 开头为注释），再用环境变量覆盖：
 *   CHAT_API_KEY / CHAT_BASE_URL / CHAT_MODEL / CHAT_CA_BUNDLE
 * 返回 0 成功；文件不存在返回 -1（此时仍可用缺省值 + 环境变量）。
 * 支持的键：base_url, api_key, model, max_tokens, timeout_s,
 *           ca_bundle, system_prompt
 */
int chat_load_config(const char *path, chat_cfg_t *cfg);

/*
 * 多轮对话：roles[i]/texts[i] 为 "user"/"assistant" 交替的历史，
 * n 为条数（不含 system_prompt，函数内部自动把 system_prompt 放首条）。
 * 成功返回 0，reply 为解码后的 UTF-8 文本；失败返回 -1，err 说明原因。
 * stream 固定 false（非流式，先拿完整回复再显示，LVGL 端实现最简单）。
 */
int chat_ask_multi(const chat_cfg_t *cfg,
                   const char **roles, const char **texts, int n,
                   char *reply, size_t reply_sz,
                   char *err, size_t err_sz);

/* 单轮便捷版：只发一条 user 消息。 */
int chat_ask(const chat_cfg_t *cfg, const char *prompt,
             char *reply, size_t reply_sz,
             char *err, size_t err_sz);

#ifdef __cplusplus
}
#endif
#endif /* V3S_CHAT_H */
