/**
 * @file message_service.c
 * @brief 局域网留言服务客户端实现
 *
 * 对接 xiaozhi-message-service 的 REST API。链接依赖：http_client + cJSON（build.sh 已含）。
 * 所有失败都返回中文友好提示，避免设备端对话卡死或报错给小孩听。
 */

#include "message_service.h"
#include "http_client.h"
#include "plog.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdint.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/prctl.h>

/* cJSON */
#include "cJSON.h"

/* 平台配置接口（libapconfig） */
extern int get_config(const char *key, char *value, int value_size);
extern int set_config(const char *key, const char *value, int value_size);
extern void sync_config(void);

#define MSG_KEY_URL        "MSG_SERVICE_URL"
#define MSG_KEY_APIKEY     "MSG_SERVICE_KEY"
#define MSG_DEFAULT_READER "child"

/* 生成 client_msg_id: child-<epoch>-<4位随机> */
static void make_client_msg_id(char *buf, size_t size)
{
    unsigned int r = (unsigned int)rand() & 0xFFFF;
    snprintf(buf, size, "child-%u-%04x", (unsigned int)time(NULL), r);
}

int msg_service_get_url(char *buf, int size)
{
    if (!buf || size <= 0)
        return -1;
    buf[0] = '\0';
    if (get_config(MSG_KEY_URL, buf, size) <= 0 || buf[0] == '\0')
        return -1;
    return 0;
}

int msg_service_get_key(char *buf, int size)
{
    if (!buf || size <= 0)
        return -1;
    buf[0] = '\0';
    if (get_config(MSG_KEY_APIKEY, buf, size) <= 0 || buf[0] == '\0')
        return -1;
    return 0;
}

int msg_service_set_url(const char *url)
{
    if (!url)
        return -1;
    if (set_config(MSG_KEY_URL, url, (int)strlen(url)) < 0)
        return -1;
    sync_config();
    PLOG_I("MSG", "留言服务地址已保存: %s", url);
    return 0;
}

int msg_service_set_key(const char *key)
{
    if (!key)
        return -1;
    if (set_config(MSG_KEY_APIKEY, key, (int)strlen(key)) < 0)
        return -1;
    sync_config();
    PLOG_I("MSG", "留言服务 API Key 已保存");
    return 0;
}

/* 读取配置并组装 base url + X-API-Key 头。失败返回 -1，out 填中文提示。 */
static int prepare(char *base, int base_size, char *hdr, int hdr_size, char *out, int out_size)
{
    char url[256], key[256];
    if (msg_service_get_url(url, sizeof(url)) < 0)
    {
        snprintf(out, out_size, "留言服务还没配置好，请爸爸妈妈先在设置里填服务地址");
        return -1;
    }
    if (msg_service_get_key(key, sizeof(key)) < 0)
    {
        snprintf(out, out_size, "留言服务缺少密钥，请爸爸妈妈先在设置里填 API Key");
        return -1;
    }
    snprintf(base, base_size, "%s", url);
    snprintf(hdr, hdr_size, "X-API-Key: %s\r\n", key);
    return 0;
}

int msg_service_list(const char *reader, int consume, char *out, int out_size, int *out_count)
{
    if (!reader || !reader[0])
        reader = MSG_DEFAULT_READER;
    if (out_count)
        *out_count = 0;

    char base[256], hdr[512];
    if (prepare(base, sizeof(base), hdr, sizeof(hdr), out, out_size) < 0)
        return -1;

    /* 构造请求 URL：base 允许带或不带末尾斜杠 */
    char url[512];
    size_t blen = strlen(base);
    const char *sep = (blen > 0 && base[blen - 1] == '/') ? "" : "/";
    snprintf(url, sizeof(url), "%s%smessages?reader=%s&limit=10&consume=%d",
             base, sep, reader, consume ? 1 : 0);

    http_response_t resp;
    memset(&resp, 0, sizeof(resp));
    int rc = http_get(url, hdr, &resp);
    if (rc != 0 || resp.status_code != 200 || !resp.body)
    {
        PLOG_W("MSG", "拉取留言失败: rc=%d status=%d", rc, resp.status_code);
        snprintf(out, out_size, "留言服务暂时连不上，稍后再试一次吧");
        http_response_free(&resp);
        return -1;
    }

    cJSON *root = cJSON_Parse(resp.body);
    if (!root)
    {
        snprintf(out, out_size, "留言服务返回的内容看不懂，稍后再试");
        http_response_free(&resp);
        return -1;
    }

    cJSON *ok = cJSON_GetObjectItem(root, "ok");
    if (!cJSON_IsTrue(ok))
    {
        snprintf(out, out_size, "读取留言失败了，稍后再试");
        cJSON_Delete(root);
        http_response_free(&resp);
        return -1;
    }

    cJSON *text = cJSON_GetObjectItem(root, "text");
    cJSON *cnt = cJSON_GetObjectItem(root, "count");
    int n = cJSON_IsNumber(cnt) ? cnt->valueint : 0;
    if (out_count)
        *out_count = n;

    if (n <= 0 || !cJSON_IsString(text) || !text->valuestring || text->valuestring[0] == '\0')
    {
        snprintf(out, out_size, "现在没有新的留言哦");
    }
    else
    {
        /* text 形如 "爸爸留言：xxx；妈妈留言：yyy"，直接交给 LLM 播报 */
        snprintf(out, out_size, "%s", text->valuestring);
    }

    cJSON_Delete(root);
    http_response_free(&resp);
    return 0;
}

int msg_service_count(const char *reader, int *out_count)
{
    if (!reader || !reader[0])
        reader = MSG_DEFAULT_READER;
    if (out_count)
        *out_count = 0;

    char base[256], hdr[512], out[128];
    if (prepare(base, sizeof(base), hdr, sizeof(hdr), out, sizeof(out)) < 0)
        return -1;

    char url[512];
    size_t blen = strlen(base);
    const char *sep = (blen > 0 && base[blen - 1] == '/') ? "" : "/";
    snprintf(url, sizeof(url), "%s%smessages/count?reader=%s", base, sep, reader);

    http_response_t resp;
    memset(&resp, 0, sizeof(resp));
    int rc = http_get(url, hdr, &resp);
    if (rc != 0 || resp.status_code != 200 || !resp.body)
    {
        PLOG_W("MSG", "查询留言数失败: rc=%d status=%d", rc, resp.status_code);
        http_response_free(&resp);
        return -1;
    }

    cJSON *root = cJSON_Parse(resp.body);
    if (!root)
    {
        http_response_free(&resp);
        return -1;
    }
    cJSON *cnt = cJSON_GetObjectItem(root, "count");
    if (out_count && cJSON_IsNumber(cnt))
        *out_count = cnt->valueint;
    cJSON_Delete(root);
    http_response_free(&resp);
    return 0;
}

int msg_service_add(const char *sender_name, const char *receiver, const char *content,
                    char *out, int out_size)
{
    if (!content || !content[0])
    {
        snprintf(out, out_size, "留言内容是空的，没有发出去");
        return -1;
    }
    if (!sender_name || !sender_name[0])
        sender_name = "孩子";
    if (!receiver || !receiver[0])
        receiver = "parent";

    char base[256], hdr[512];
    if (prepare(base, sizeof(base), hdr, sizeof(hdr), out, out_size) < 0)
        return -1;

    char url[512];
    size_t blen = strlen(base);
    const char *sep = (blen > 0 && base[blen - 1] == '/') ? "" : "/";
    snprintf(url, sizeof(url), "%s%smessages", base, sep);

    /* 组装 header：X-API-Key + Content-Type */
    char full_hdr[600];
    snprintf(full_hdr, sizeof(full_hdr), "%sContent-Type: application/json\r\n", hdr);

    char cmid[64];
    make_client_msg_id(cmid, sizeof(cmid));

    /* 用 cJSON 构造 body，转义中文与引号 */
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "client_msg_id", cmid);
    cJSON_AddStringToObject(body, "sender", "device:GS705B");
    cJSON_AddStringToObject(body, "sender_name", sender_name);
    cJSON_AddStringToObject(body, "receiver", receiver);
    cJSON_AddStringToObject(body, "content", content);
    char *body_str = cJSON_PrintUnformatted(body);
    if (!body_str)
    {
        cJSON_Delete(body);
        snprintf(out, out_size, "留言打包失败，没有发出去");
        return -1;
    }

    http_response_t resp;
    memset(&resp, 0, sizeof(resp));
    int rc = http_post(url, full_hdr, body_str, &resp);
    free(body_str);
    cJSON_Delete(body);

    if (rc != 0 || resp.status_code != 201 || !resp.body)
    {
        PLOG_W("MSG", "发送留言失败: rc=%d status=%d", rc, resp.status_code);
        snprintf(out, out_size, "留言没发出去，稍后再试一次吧");
        http_response_free(&resp);
        return -1;
    }

    cJSON *root = cJSON_Parse(resp.body);
    if (root && cJSON_IsTrue(cJSON_GetObjectItem(root, "ok")))
        snprintf(out, out_size, "留言已经发出去啦");
    else
        snprintf(out, out_size, "留言发送好像出了点问题，稍后再试");
    if (root)
        cJSON_Delete(root);
    http_response_free(&resp);
    return 0;
}

/* ==================== 新留言屏幕提示: 后台轮询模块 ====================
 * 设计: 独立线程每 interval_sec 秒查一次未读数, 数量新增时把增量累加到
 *       g_pending; 主线程在 Idle 态用 msg_notify_take() 取走并推字幕+表情。
 *       轮询线程只碰自己的标志位, 不碰屏幕/状态机, 规避线程安全与 20s HTTP 阻塞。
 */
static pthread_t g_notify_thread;
static volatile int g_notify_running = 0;
static int g_notify_interval_sec = 30;
static pthread_mutex_t g_notify_mutex = PTHREAD_MUTEX_INITIALIZER;
static int g_notify_unread = 0;     /* 最近一次查到的未读数(0=无) */
static int g_notify_ok = 0;         /* 至少成功查过一次(区分"没查到"和"确实0条") */

static void *msg_notify_thread_func(void *arg)
{
    (void)arg;
    prctl(PR_SET_NAME, "msg_notify", 0, 0, 0);

    /* 每 1 秒检查退出标志, 便于快速停机(轮询间隔最大 30s) */
    int elapsed = g_notify_interval_sec;
    while (g_notify_running)
    {
        if (elapsed >= g_notify_interval_sec)
        {
            elapsed = 0;
            int n = -1;
            if (msg_service_count(MSG_DEFAULT_READER, &n) == 0 && n >= 0)
            {
                pthread_mutex_lock(&g_notify_mutex);
                g_notify_unread = n;
                g_notify_ok = 1;
                pthread_mutex_unlock(&g_notify_mutex);
                PLOG_D("MSG", "轮询未读数=%d", n);
            }
            /* 查询失败: 保留上次结果, 不覆盖为 0, 避免误判"留言已读" */
        }
        sleep(1);
        elapsed++;
    }
    return NULL;
}

void msg_notify_start(int interval_sec)
{
    if (g_notify_running)
        return;
    if (interval_sec <= 0)
        interval_sec = 30;
    g_notify_interval_sec = interval_sec;
    pthread_mutex_lock(&g_notify_mutex);
    g_notify_unread = 0;
    g_notify_ok = 0;
    pthread_mutex_unlock(&g_notify_mutex);

    g_notify_running = 1;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 32 * 1024);
    if (pthread_create(&g_notify_thread, &attr, msg_notify_thread_func, NULL) != 0)
    {
        PLOG_E("MSG", "新留言轮询线程创建失败, 屏幕提示停用");
        g_notify_running = 0;
    }
    else
    {
        PLOG_I("MSG", "新留言轮询线程已启动, 间隔 %ds", g_notify_interval_sec);
    }
    pthread_attr_destroy(&attr);
}

void msg_notify_stop(void)
{
    if (!g_notify_running)
        return;
    g_notify_running = 0;
    pthread_join(g_notify_thread, NULL);
    PLOG_I("MSG", "新留言轮询线程已停止");
}

int msg_notify_get_unread(int *out_ok)
{
    pthread_mutex_lock(&g_notify_mutex);
    int n = g_notify_unread;
    if (out_ok)
        *out_ok = g_notify_ok;
    pthread_mutex_unlock(&g_notify_mutex);
    return n;
}

void msg_notify_clear(void)
{
    /* 孩子已播放留言: 立即把可见未读数清零, 主线程去重状态随之复位 */
    pthread_mutex_lock(&g_notify_mutex);
    g_notify_unread = 0;
    pthread_mutex_unlock(&g_notify_mutex);
}
