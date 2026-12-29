/**
 * @file cmt_frame.h
 * @brief CMT2300A 固定 60 字节无线封装
 * @details 由后续 CMT 驱动调用，封装层不访问射频寄存器。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef CMT_FRAME_H
#define CMT_FRAME_H

#include <stdbool.h>
#include <stdint.h>

enum {
    CMT_FRAME_SIZE    = 60,
    CMT_FRAGMENT_SIZE = 48,
    CMT_MESSAGE_MIN   = 28,
    CMT_MESSAGE_MAX   = 256
};

typedef struct {
    uint16_t session;    /**< 传输所属会话。 */
    uint16_t message_id; /**< 同一消息的各片共用的编号。 */
    uint8_t source;      /**< 发送节点号。 */
    uint8_t destination; /**< 接收节点号。 */
} cmt_address_t;

typedef struct {
    cmt_address_t address;           /**< 随本片复制的会话与路由信息。 */
    uint8_t index;                   /**< 片序号，从零起且小于 count。 */
    uint8_t count;                   /**< 本消息总片数。 */
    uint8_t length;                  /**< 本片的有效正文字节数。 */
    uint8_t reserved;                /**< 内存描述符保留字节，线格式不发送。 */
    uint8_t data[CMT_FRAGMENT_SIZE]; /**< 本片持有的业务数据，尾片允许不足一片。 */
} cmt_fragment_t;

/**
 * @brief 从通用业务消息构建指定序号的 CMT 分片。
 * @param[in] address 会话和逻辑消息号非零，源地址 0 至 3。
 * @param[in] message 通用业务消息，至少 length 字节。
 * @param[in] length 通用消息长度，28 至 256 字节。
 * @param[in] index 从零开始的分片序号。
 * @param[out] frame 与输入不重叠的 60 字节输出。
 * @retval true 有效结构已生成。
 * @retval false 参数无效，输出未写入。
 * @note 可重入。
 */
bool cmt_encode_frame(const cmt_address_t *address, const uint8_t *message,
                      uint16_t length, uint8_t index, uint8_t frame[CMT_FRAME_SIZE]);

/**
 * @brief 解析定长帧并验证 CRC、尾部补零和可成立的消息长度。
 * @param[in] frame 已由调用者验证接收长度为 60 字节。
 * @param[out] fragment 匹配的有效分片，失败时保持原内容。
 * @return 解析成功时为 true。可重入。
 */
bool cmt_decode_frame(const uint8_t frame[CMT_FRAME_SIZE], cmt_fragment_t *fragment);

#endif
