//
// Created by wangm on 2026/12/16.
//

#ifndef METER6_RTOS_F103_ERROR_CODE_H
#define METER6_RTOS_F103_ERROR_CODE_H

typedef enum {
    ERR_OK            = 0,  /* 成功 */
    ERR_NOT_FOUND     = 1,  /* 对象不存在 */
    ERR_MALLOC_FAIL   = 2,  /* malloc 失败 */
    ERR_NOT_RUNNING   = 3,  /* 任务未运行 */
    ERR_PARAM_INVALID = 4,  /* 参数非法（空指针、越界、非法值） */
    ERR_TIMEOUT       = 5,  /* 操作超时 */
    ERR_BUSY          = 6,  /* 资源忙 / 状态不允许 */
    ERR_IO            = 7,  /* 底层 I/O 读写错误 */
    ERR_FULL          = 8,  /* 队列/缓冲区/存储已满 */
    ERR_EMPTY         = 9,  /* 队列/缓冲区为空 */
    ERR_ALREADY_EXIST = 10, /* 对象已存在 */
    ERR_NOT_SUPPORT   = 11, /* 功能不支持 / 未实现 */
    ERR_PERMISSION    = 12, /* 权限不足 */
    ERR_CHECKSUM      = 13, /* 校验失败（CRC/奇偶校验等） */
    ERR_STATE         = 14, /* 状态机非法状态/非法转换 */
    ERR_RESOURCE      = 15, /* 资源不足（句柄、信号量等） */
    ERR_OVERFLOW      = 16, /* 数值/缓冲区溢出 */
    ERR_UNKNOWN       = 17  /* 未知错误 */
} ErrorCode;

#endif //METER6_RTOS_F103_ERROR_CODE_H
