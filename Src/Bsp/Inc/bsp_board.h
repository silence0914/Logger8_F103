/*
 * bsp_board.h —— 板级引脚表：Logger8_F103“哪个脚干什么”的唯一描述
 *
 * 本文件源自 Meter6_RTOS_F103，按项目 8 硬件做了如下调整：
 *   - 保留 PA1/PA2/PA3 三路模拟量、PB6/PB7 I2C1、PA9/PA10 USART1、
 *     PA0 蜂鸣器、PC13 板载 LED；
 *   - 新增 W25Q64 的 SPI1 信号：PA4=CS、PA5=SCK、PA6=MISO、PA7=MOSI；
 *   - 新增按键：PB0=翻页、PB1=记录启停（EXTI 下降沿、上拉、按下接地）；
 *   - ADC 只保留 LDR/POT/NTC 三个规则通道，不再保留内部温度通道。
 *
 * 设计意图：
 *   1. 真实引脚只在 bsp_board.c 里落地；驱动/应用只认信号名 BOARD_SIG_xxx，
 *      换板或调整接线时不必全项目搜索替换。
 *   2. 用“表”而不是一堆 #define，是为了能被遍历：自检引脚重复、调试时打印
 *      整张表、以后自动生成接线图都方便。
 *   3. 这张表只负责“描述”，不负责“初始化”。真正的初始化仍由 CubeMX 生成在
 *      main.c / stm32f1xx_hal_msp.c；改引脚时两边必须同步，否则表与硬件不符。
 *
 * 当前 CubeMX 生成的 main.h 中没有引脚标签宏，因此 bsp_board.c 里直接使用
 * GPIOA/GPIO_PIN_x 等端口常量。如果以后在 CubeMX 里给引脚加上标签，只需改
 * bsp_board.c 这张表，驱动和任务代码不受影响。
 */

#ifndef LOGGER8_F103_BSP_BOARD_H
#define LOGGER8_F103_BSP_BOARD_H

#include "stm32f103xb.h"
#include "stm32f1xx_hal.h"

/* ============================================================
 * 一、信号枚举
 *
 * 按“模拟 / 执行器 / 输入 / 通信”分组，和原理图一栏一栏对得上。
 * 顺序不重要，下面 g_board_pins 用 [BOARD_SIG_xxx] 指定下标。
 * ============================================================ */
typedef enum {
    /* 模拟量：三路都是模块分压输出，0~3.3 V 直接进 ADC */
    BOARD_SIG_LDR_ADC = 0, /* PA1   ADC1_IN1，光敏模块 AO，采样 55.5 cycles */
    BOARD_SIG_POT_ADC,     /* PA2   ADC1_IN2，B5K 电位器抽头，55.5 cycles */
    BOARD_SIG_NTC_ADC,     /* PA3   ADC1_IN3，热敏模块 AO，55.5 cycles */

    /* 执行器 */
    BOARD_SIG_BUZZER,      /* PA0   有源蜂鸣器，低电平响 */
    BOARD_SIG_LED,         /* PC13  板载 LED，低电平亮（推挽输出） */

    /* 输入：按键按下接地，CubeMX 配置为上拉 + 下降沿 EXTI */
    BOARD_SIG_KEY_PAGE,    /* PB0   翻页按键，EXTI0 */
    BOARD_SIG_KEY_RECORD,  /* PB1   记录启停按键，EXTI1 */

    /* 通信 */
    BOARD_SIG_I2C_SCL,     /* PB6   I2C1_SCL → OLED 0x78 / MPU 0xD0 */
    BOARD_SIG_I2C_SDA,     /* PB7   I2C1_SDA → OLED 0x78 / MPU 0xD0 */
    BOARD_SIG_UART_TX,     /* PA9   USART1_TX → CH340 */
    BOARD_SIG_UART_RX,     /* PA10  USART1_RX ← CH340 */
    BOARD_SIG_SPI_SCK,     /* PA5   SPI1_SCK  → W25Q64 */
    BOARD_SIG_SPI_MISO,    /* PA6   SPI1_MISO → W25Q64 */
    BOARD_SIG_SPI_MOSI,    /* PA7   SPI1_MOSI → W25Q64 */
    BOARD_SIG_SPI_CS,      /* PA4   片选，普通 GPIO 输出，低电平选中 */

    BOARD_SIG_COUNT        /* 必须永远是最后一个，表的大小靠它 */
} Board_Signal;

/* ============================================================
 * 二、引脚用途
 *
 * 只是给“这张表”加一列语义，便于人读和以后做检查
 * （例如核对 PB6 是否真的被配成了 I2C 复用、PA4 是否配成普通输出）。
 * ============================================================ */
typedef enum {
    BOARD_FUNC_GPIO_OUT = 0, /* 普通推挽输出（蜂鸣器、LED、片选） */
    BOARD_FUNC_GPIO_OD,      /* 开漏输出（给以后保留，当前项目 8 未用） */
    BOARD_FUNC_GPIO_EXTI,    /* 外部中断输入（按键） */
    BOARD_FUNC_AF_UART,      /* 串口复用 */
    BOARD_FUNC_AF_I2C,       /* I2C 复用（开漏） */
    BOARD_FUNC_AF_SPI,       /* SPI 复用 */
    BOARD_FUNC_ANALOG        /* 模拟输入 */
} Board_Func;

/* ============================================================
 * 三、表项
 *
 * 没有 sig 字段：数组下标就是 Board_Signal，少一个字段就少一处
 * 能写错的地方。代价是 g_board_pins[] 必须按枚举顺序排——
 * 这一点由 bsp_board.c 里的指定初始化（[BOARD_SIG_xxx] = ...）保证。
 * ============================================================ */
typedef struct {
    GPIO_TypeDef* port;
    uint16_t pin;
    Board_Func func;
    const char* name; /* 调试打印用，建议带上“信号/引脚/外设” */
} Board_PinDef;

/* 表本体在 bsp_board.c 里；这里是声明 */
extern const Board_PinDef g_board_pins[BOARD_SIG_COUNT];

/* ============================================================
 * 四、访问函数（static inline：和宏一样零开销，但有类型检查）
 * ============================================================ */
static inline const Board_PinDef* Board_Def(Board_Signal sig) {
    return &g_board_pins[sig];
}

static inline GPIO_TypeDef* Board_Port(Board_Signal sig) {
    return g_board_pins[sig].port;
}

static inline uint16_t Board_PinOf(Board_Signal sig) {
    return g_board_pins[sig].pin;
}

static inline Board_Func Board_FuncOf(Board_Signal sig) {
    return g_board_pins[sig].func;
}

static inline const char* Board_Name(Board_Signal sig) {
    return g_board_pins[sig].name;
}

/* 信号名 → 枚举（调试/配置表用；找不到返回 BOARD_SIG_COUNT） */
Board_Signal Board_SigFromName(const char* name);

/* ============================================================
 * 五、板级常量
 *
 * 极性、量程这类“这块板特有的数字”集中在这里，
 * 不要散落在各个驱动里，否则改一处忘一处。
 * ============================================================ */
#define BOARD_BUZZER_ON_STATE    GPIO_PIN_RESET /* 有源蜂鸣器低电平触发 */
#define BOARD_LED_ON_STATE       GPIO_PIN_RESET /* 板载 LED 低电平亮 */
#define BOARD_KEY_ACTIVE_STATE   GPIO_PIN_RESET /* 按键按下接地，低电平有效 */

/* 按键消抖时间，提供给 DRV_Button_Init 使用 */
#define BOARD_KEY_DEBOUNCE_MS    20u

/* 三路外部模拟量，共 3 个 ADC Rank */
#define BOARD_LDR_ADC_CHANNEL    ADC_CHANNEL_1  /* PA1 */
#define BOARD_LDR_ADC_RANK       0
#define BOARD_POT_ADC_CHANNEL    ADC_CHANNEL_2  /* PA2 */
#define BOARD_POT_ADC_RANK       1
#define BOARD_NTC_ADC_CHANNEL    ADC_CHANNEL_3  /* PA3 */
#define BOARD_NTC_ADC_RANK       2

#define BOARD_ADC_CHANNEL_COUNT  3u

#define BOARD_ADC_MAX            4095u          /* 12 位 ADC 满量程 */

/* 采样时间：三路外部模拟量统一 55.5 cycles */
#define BOARD_ADC_SAMPLE_CYCLES_EXT   55.5f

#define BOARD_OLED_I2C_ADDR_8BIT    0x78u       /* SSD1306，7 位 0x3C */
#define BOARD_MPU6050_I2C_ADDR_8BIT 0xD0u       /* MPU6050/MPU6500 兼容片，7 位 0x68 */
#define BOARD_UART_BAUDRATE         115200u
#define BOARD_MPU6050_PERIOD_MS     100u        /* 驱动读取周期，来自 KICKOFF §4.3 */

/* 阈值/回差：均用 ×10 的定点数，写代码时不用浮点 */
#define BOARD_THR_MIN_X10        200u           /* 温度阈值下限 20.0 °C */
#define BOARD_THR_MAX_X10        500u           /* 温度阈值上限 50.0 °C */
#define BOARD_THR_HYST_X10       5u             /* 温度报警回差 0.5 °C */
#define BOARD_TILT_ON_X10        300u           /* 倾斜报警开启阈值 30.0° */
#define BOARD_TILT_OFF_X10       250u           /* 倾斜报警解除阈值 25.0° */

/* W25Q64（SPI1）关键参数，P3 驱动直接引用 */
#define BOARD_W25Q64_JEDEC_ID        0xEF4017u  /* 期望 EF 40 17 */
#define BOARD_W25Q64_PAGE_SIZE       256u
#define BOARD_W25Q64_SECTOR_SIZE     4096u
#define BOARD_W25Q64_SECTOR_COUNT    2048u      /* 8 MB / 4 KB */
#define BOARD_W25Q64_ERASE_TIMEOUT_MS 500u      /* 扇区擦除忙等超时 */
#define BOARD_W25Q64_CS_ACTIVE_STATE GPIO_PIN_RESET /* 片选低电平选中 */

/* ============================================================
 * 六、自检
 *
 * 在 App_Init()（调度器启动前）调一次，防止表里两只脚写成同一个：
 *   返回值 0 = 通过；否则返回“出问题的信号 id + 1”（0 留给“通过”）。
 * 只查表和逻辑，不读硬件寄存器。
 * ============================================================ */
int Board_SelfCheck(void);

#endif /* LOGGER8_F103_BSP_BOARD_H */
