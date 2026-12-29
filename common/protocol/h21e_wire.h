/**
 * @file h21e_wire.h
 * @brief H21E UART 与 SLE 线格式
 * @details 三个工程可共享。调用者为各字节流或连接提供独立状态。
 * @version 0.1.0
 * @date 2026-12-16
 * @author OpenAI Codex（无员工工号）
 * @copyright 项目代码，权利归项目权利人所有。
 * @par 修改记录
 * 2026-12-16 初版。
 */
#ifndef H21E_WIRE_H
#define H21E_WIRE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    H21E_UART_HEADER      = 8,
    H21E_CRC_SIZE         = 4,
    H21E_SLE_HEADER       = 16,
    H21E_BUSINESS_MIN     = 12, /**< 最短业务消息头，不含任何 MAC 标签。 */
    H21E_BUSINESS_MAX     = 256,
    H21E_TX_HEADER        = 12,
    H21E_RX_HEADER        = 8,
    H21E_UART_PAYLOAD_MAX = H21E_TX_HEADER + H21E_BUSINESS_MAX,
    H21E_UART_RAW_MAX     = H21E_UART_HEADER + H21E_UART_PAYLOAD_MAX + H21E_CRC_SIZE,
    H21E_UART_FRAME_MAX   = H21E_UART_RAW_MAX,
    H21E_SLE_FRAME_MAX    = H21E_SLE_HEADER + H21E_BUSINESS_MAX + H21E_CRC_SIZE,
    H21E_DATA_TX          = 0x10,
    H21E_COMPACT_TX       = 0x11, /**< 主控到 Client，正文为紧凑广播原字节。 */
    H21E_WINDOW_SET       = 0x12,
    H21E_PPS_START        = 0x13, /**< 主控到 Client，预约有线 PPS 输出。 */
    H21E_PPS_STOP         = 0x14, /**< 主控到 Client，停止有线 PPS 输出。 */
    H21E_PPS_STATUS       = 0x15, /**< 主控到 Client，查询有线 PPS 状态。 */
    H21E_INSTALL          = 0x16, /**< MCU 上电下发安装身份。 */
    H21E_INSTALLED        = 0x9a, /**< Server 原令牌及完整身份回显。 */
    H21E_DATA_RX          = 0x90,
    H21E_TX_RESULT        = 0x91,
    H21E_LINK_STATE       = 0x92,
    H21E_BOOT             = 0x93,
    H21E_RX_OVERRUN       = 0x94,
    H21E_WINDOW_STATE     = 0x95,
    H21E_PPS_INFO         = 0x95, /**< Client 到主控；同值在 Server 角色表示 WINDOW_STATE。 */
    H21E_COMPACT_RX       = 0x96,
    H21E_PPS_RESULT       = 0x97, /**< Client PPS 启停应答，正文为请求类型及项目状态码。 */
    H21E_RADIO_INFO       = 0x98, /**< Server 广播和扫描运行状态。 */
    H21E_SCAN_DIAG        = 0x99  /**< Server 扫描回调、过滤和转发计数，用于串口抓包。 */
};

enum {
    H21E_RADIO_INFO_LEN       = 96,
    H21E_RADIO_AWAKE          = 1U << 0,
    H21E_RADIO_ALLOWED        = 1U << 1,
    H21E_RADIO_ADVERTISING    = 1U << 2,
    H21E_RADIO_CONNECTED      = 1U << 3,
    H21E_RADIO_SERVICE_READY  = 1U << 4,
    H21E_RADIO_SCAN_REQUESTED = 1U << 5,
    H21E_RADIO_SCAN_READY     = 1U << 6,
    H21E_RADIO_SCAN_WINDOW    = 1U << 7
};

/** @brief Server 广播诊断，供 H21E 控制记录在 Server 和 F407 之间传递。 */
typedef struct {
    uint8_t flags;              /**< H21E_RADIO_* 状态位。 */
    uint8_t fail_stage;         /**< 0 无失败，1 get_addr，2 set_param，3 set_data，4 start_announce。 */
    uint16_t reserved;          /**< 线上保留字节，固定为零。 */
    uint32_t attempts;          /**< 广播启动尝试次数。 */
    uint32_t ok;                /**< 广播启动成功次数。 */
    uint32_t fail;              /**< 广播启动失败次数。 */
    uint32_t last_status;       /**< 最近一次失败的 SDK 返回码。 */
    uint32_t write_calls;       /**< on_write 回调到达次数。 */
    uint32_t write_accepts;     /**< on_write 回调接受次数。 */
    uint32_t write_last_status; /**< 最近一次 on_write 的 SDK 状态。 */
    uint32_t pair_status;       /**< 最近一次配对回调状态。 */
    uint32_t auth_status;       /**< 最近一次认证回调状态。 */
    uint16_t property_handle;   /**< 服务端属性句柄。 */
    uint16_t descriptor_handle; /**< 服务端 CCC 描述符句柄，未取得时为零。 */
    uint16_t write_handle;      /**< 最近一次写请求句柄。 */
    uint16_t write_length;      /**< 最近一次写请求长度。 */
    uint8_t write_type;         /**< 最近一次写请求类型。 */
    uint8_t access;             /**< 服务端当前是否持有获准连接。 */
    uint8_t subscribed;         /**< 服务端当前是否已订阅。 */
    uint8_t auth_algo;          /**< 认证回调携带的加密算法。 */
    uint8_t auth_bond;          /**< 认证回调携带的绑定标志。 */
    uint8_t auth_integrity;     /**< 认证回调携带的完整性标志。 */
    uint8_t pair_events;        /**< 配对回调累计次数，饱和于 255。 */
    uint8_t auth_events;        /**< 认证回调累计次数，饱和于 255。 */
    uint32_t sec_status;        /**< sle_set_sec_param 返回码，零表示已受理。 */
    uint32_t clear_status;      /**< 清绑定操作返回码，零表示已受理。 */
    char build_id[32];          /**< 固件可见版本，含语义版本和编译时间。 */
} h21e_radio_info_t;

typedef enum {
    H21E_TX_LOCAL     = 0,
    H21E_TX_SUBMITTED = 1
} h21e_tx_stage_t;

typedef enum {
    H21E_SEND_REJECTED,
    H21E_SEND_PARTIAL,
    H21E_SEND_ACCEPTED
} h21e_send_outcome_t;

typedef struct {
    uint32_t token;                         /**< 请求与回执的关联令牌，异步报告按类型可为零。 */
    uint16_t length;                        /**< 当前有效字节数，不含帧头和 CRC。 */
    uint8_t type;                           /**< UART 消息类型，决定正文布局。 */
    uint8_t payload[H21E_UART_PAYLOAD_MAX]; /**< 由记录持有的有效载荷，仅读取前 length 字节。 */
    uint8_t reserved;                       /**< 内存对齐字节，线格式不发送。 */
} h21e_record_t;

typedef struct {
    size_t length;                      /**< 解析器已缓存的裸帧字节数，包含尚未消费的头部。 */
    uint8_t bytes[H21E_UART_FRAME_MAX]; /**< 尚未消费的裸帧字节，满帧即校验。 */
} h21e_uart_rx_t;

typedef struct {
    uint16_t session;    /**< 本次分段所属的会话号。 */
    uint16_t message_id; /**< 同一会话内的消息编号。 */
    uint16_t total;      /**< 重组后完整业务消息的字节数。 */
    uint16_t offset;     /**< 此段首字节在消息中的偏移。 */
    uint16_t length;     /**< 当前有效字节数，不含帧头和 CRC。 */
    uint8_t source;      /**< 业务源节点号。 */
    uint8_t destination; /**< 业务目的节点号。 */
    const uint8_t *data; /**< 只读分段视图，原帧在消费结束前须保持有效。 */
} h21e_segment_t;

/**
 * @brief 计算标准反射式 Castagnoli CRC，校验串 123456789 对应 0xE3069283。
 * @param[in] data 输入区，长度为零时可空。
 * @param[in] length 字节数。
 * @return CRC-32C 数值，可重入。
 */
uint32_t h21e_crc32c(const uint8_t *data, size_t length);

/**
 * @brief 将 UART 记录编码为裸帧：头 + 载荷 + CRC32C。
 * @param[in] record 非空输入记录。
 * @param[out] frame 至少 H21E_UART_FRAME_MAX 字节且与输入不重叠。
 * @return 写入长度。正文过长时返回 0。可重入。
 * @note 帧内允许 0x00，不再追加分隔符；接收端按版本、长度和 CRC 扫描分帧。
 */
size_t h21e_encode_uart(const h21e_record_t *record, uint8_t *frame);

/**
 * @brief 构造模组启动记录，通知主控作废上一运行的发送令牌。
 * @param[out] record 应在串口可用后主动发送。
 * @note 可重入。
 */
void h21e_make_boot(h21e_record_t *record);

/**
 * @brief 构造一次 DATA_TX 提交的模组处理结果。
 * @param[out] record UART 应答记录，与请求缓冲独立。
 * @param[in] token 原请求令牌，必须非零。
 * @param[in] outcome 本地拒绝、部分或全部提交结果。
 * @note 状态 0 为提交成功，1 为提交失败。不代表空口确认或业务提交。
 */
void h21e_make_tx_result(h21e_record_t *record, uint32_t token, h21e_send_outcome_t outcome);

/**
 * @brief 组装 Server 广播诊断记录。
 * @param[out] record 输出记录，令牌为零。
 * @param[in] info 非空诊断快照。
 */
void h21e_make_radio_info(h21e_record_t *record, const h21e_radio_info_t *info);

/**
 * @brief 校验并解析 Server 广播诊断记录。
 * @param[in] record 收到的 H21E UART 记录。
 * @param[out] info 非空解析结果；失败时不修改。
 * @return 类型、长度和令牌匹配时为 true。
 */
bool h21e_parse_radio_info(const h21e_record_t *record, h21e_radio_info_t *info);

/**
 * @brief 喂入串口单字节，按帧头、长度和 CRC32C 扫描裸帧。
 * @param[in,out] receiver 初次使用需清零，由一个执行上下文独占。
 * @param[in] byte 输入字节。
 * @param[out] record 非空输出，只有返回 true 时写入。
 * @retval true 已通过版本、长度和 CRC 校验。
 * @retval false 尚未收齐或无效帧。
 */
bool h21e_receive_uart(h21e_uart_rx_t *receiver, uint8_t byte, h21e_record_t *record);

/**
 * @brief 串口 DMA 或 UART 报告断字节时清空当前接收缓冲。
 * @param[in,out] receiver 由接收执行上下文独占。
 */
void h21e_uart_gap(h21e_uart_rx_t *receiver);

/**
 * @brief 编码与重组共用同一套业务长度、偏移和非空正文检查。
 * @param[in] segment 只在本次调用中借用。空指针或空正文无效。
 * @return 分段完全落在业务消息范围内时返回 true，不改变分段或调用者的状态。
 */
bool h21e_segment_valid(const h21e_segment_t *segment);

/**
 * @brief 编码一条连接态 SLE 分段，按有效长度写入。
 * @param[in] segment 描述符及正文，需与输出区独立。
 * @param[out] frame 调用者分配的输出区。
 * @param[in] capacity 输出区容量，也用于限制协商后的 SSAP 有效长度。
 * @return 完整值长度，非法或容量不足时为 0。可重入。
 */
size_t h21e_encode_segment(const h21e_segment_t *segment, uint8_t *frame, size_t capacity);

/**
 * @brief 校验 SLE 值并返回指向原帧正文的只读视图。
 * @param[in] frame 输入值，成功后须保持有效直至视图使用完毕。
 * @param[in] length SDK 提供的实际值长度。
 * @param[out] segment 非空输出，失败时不修改。
 * @return 解析成功为 true。可重入。
 */
bool h21e_decode_segment(const uint8_t *frame, size_t length, h21e_segment_t *segment);

#endif
