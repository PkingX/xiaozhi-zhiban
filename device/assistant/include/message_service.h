/**
 * @file message_service.h
 * @brief 局域网留言服务客户端（对接 xiaozhi-message-service）
 *
 * 通过 HTTP 与局域网内的留言服务通信，供 MCP 工具调用：
 * - 拉取未读留言（并原子标记已读）
 * - 查询未读数
 * - 新增留言（孩子口述）
 * - 配置服务地址 / API Key（持久化到设备 config.bin）
 *
 * 服务地址和 key 通过平台配置键读取：MSG_SERVICE_URL / MSG_SERVICE_KEY
 */

#ifndef MESSAGE_SERVICE_H
#define MESSAGE_SERVICE_H

/* 设备端读取留言时使用的固定 reader 标识（家长写 receiver=child 或 all 即可被读到） */
#define MSG_DEFAULT_READER "child"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 读取留言服务地址（get_config "MSG_SERVICE_URL"）
 * @param buf 输出缓冲
 * @param size 缓冲大小
 * @return 0 成功且非空，-1 未配置
 */
int msg_service_get_url(char *buf, int size);

/**
 * @brief 读取 API Key（get_config "MSG_SERVICE_KEY"）
 */
int msg_service_get_key(char *buf, int size);

/**
 * @brief 设置服务地址并落盘（set_config + sync_config）
 */
int msg_service_set_url(const char *url);

/**
 * @brief 设置 API Key 并落盘
 */
int msg_service_set_key(const char *key);

/**
 * @brief 拉取未读留言（consume=1 会标记已读）
 * @param reader 读取方标识（设备建议固定 "child"）
 * @param consume 1=拉取后标记已读
 * @param out 输出人类可读文本（如 "爸爸留言：...；妈妈留言：..."），供 LLM 播报
 * @param out_size 输出缓冲大小
 * @param out_count 输出本次条数（可为 NULL）
 * @return 0 成功（含"暂无留言"也为 0），-1 失败（out 中为错误提示）
 */
int msg_service_list(const char *reader, int consume, char *out, int out_size, int *out_count);

/**
 * @brief 查询未读留言数
 * @return 0 成功，数值经 out_count 返回；-1 失败
 */
int msg_service_count(const char *reader, int *out_count);

/**
 * @brief 新增一条留言
 * @param sender_name 署名（如"孩子"）
 * @param receiver 接收方（如"parent"）
 * @param content 留言内容
 * @param out 输出提示文本
 * @param out_size 输出缓冲大小
 * @return 0 成功，-1 失败
 */
int msg_service_add(const char *sender_name, const char *receiver, const char *content,
                    char *out, int out_size);

/* ---- 新留言屏幕提示 (后台轮询 + 主线程消费) ---- */

/**
 * @brief 启动新留言轮询线程（幂等）。线程每 interval_sec 秒查一次未读数，
 *        数量新增时把待提示数 +1 累加到内部标志，供主线程在 Idle 态取用。
 * @param interval_sec 轮询间隔秒数（<=0 用默认 30）
 */
void msg_notify_start(int interval_sec);

/** 停止轮询线程（幂等） */
void msg_notify_stop(void);

/**
 * @brief 读取轮询线程最近查到的未读数（非阻塞，读共享标志）。
 * @param out_ok 输出：是否至少成功查询过一次（0=尚未查到/服务未配置，勿提示）
 * @return 当前未读留言数
 */
int msg_notify_get_unread(int *out_ok);

/**
 * @brief 把可见未读数清零（孩子已播放留言时调用，主线程去重状态随之复位）
 */
void msg_notify_clear(void);

#ifdef __cplusplus
}
#endif

#endif /* MESSAGE_SERVICE_H */
