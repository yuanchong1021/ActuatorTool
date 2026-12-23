/* USER CODE BEGIN Header */
/* you can remove the copyright */
/*
- Copyright 2020-2026 Yuntu Microelectronics Co., Ltd.
- All rights reserved.
 *
- SPDX-License-Identifier: BSD-3-Clause
- 
- @file main.c
- @brief 
- 
 */

/* USER CODE END Header */
#include "sdk_project_config.h"
/* Includes ------------------------------------------------------------------*/
/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */
typedef enum
{
    POS_INVALID = 0,    /* 无效/运动中: Data2=0, Data1=0 */
    POS_2WD,            /* Data2=1, Data1=1 */
    POS_4WD,            /* Data2=1, Data1=0 */
    POS_4WD_LOCK        /* Data2=0, Data1=1 */
} motor_pos_t;

typedef enum
{
    TEST_IDLE = 0,      /* 等待按键 */
    TEST_RUN,           /* 测试进行中 */
    TEST_PASS,          /* 全部通过, 绿灯 */
    TEST_FAIL           /* 失败, 红灯 */
} test_state_t;
/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
/* ---- 引脚定义 (见《执行器工装需求》) ---- */
#define PIN_SWA_GPIO        GPIOE
#define PIN_SWA_NUM         9U      /* PTE9: 指令 SWA (输出) */
#define PIN_SWB_GPIO        GPIOE
#define PIN_SWB_NUM         8U      /* PTE8: 指令 SWB (输出) */
#define PIN_DATA1_GPIO      GPIOB
#define PIN_DATA1_NUM       0U      /* PTB0: 位置反馈 Data1 (输入) */
#define PIN_DATA2_GPIO      GPIOB
#define PIN_DATA2_NUM       1U      /* PTB1: 位置反馈 Data2 (输入) */
#define PIN_KEY_GPIO        GPIOB
#define PIN_KEY_NUM         2U      /* PTB3: 开始测试按键 (输入) */
#define PIN_LED_G_GPIO      GPIOB
#define PIN_LED_G_NUM       4U      /* PTB4: 绿灯 (输出) */
#define PIN_LED_R_GPIO      GPIOB
#define PIN_LED_R_NUM       5U      /* PTB5: 红灯 (输出) */
#define PIN_BUZZER_GPIO     GPIOA
#define PIN_BUZZER_NUM      7U      /* PTA7: 蜂鸣器 (输出, GPIO 模拟 PWM) */

/* 按键有效电平: 0=低有效(按下接地, 内部上拉); 若硬件为高有效改为1 */
#define KEY_ACTIVE_LEVEL    0U
/* LED 有效电平: 1=高电平点亮; 若为低电平点亮改为0 */
#define LED_ON_LEVEL        1U
/* 蜂鸣器关闭电平: 原理图 Q19 为 NPN (MMBT5551), 低电平截止 */
#define BUZZER_OFF_LEVEL    0U

/* ---- 蜂鸣器 GPIO 模拟 PWM & LPTMR 时基参数 ----
 * LPTMR0: 24MHz, compare = 2999 -> 125us 中断一次
 *   - 每次中断翻转一次 PTA7 -> 周期 250us = 4kHz (50% 占空比, 匹配 KMTG1203)
 *   - 每 8 次中断 = 1ms -> 维持 1ms 系统节拍不变
 */
#define LPTMR_COMPARE_125US 2999U
#define LPTMR_TICKS_PER_MS  8U

/* ---- 指令译码 SWA/SWB ----
- 需求文档中"指令译码"表为空, 以下为暂定值, 请按实际协议修改:
-            SWA  SWB
-   2WD       1    0
-   4WD       1    1
-   4WD_LOCK  0    1
 */
#define CMD_2WD_SWA         0U
#define CMD_2WD_SWB         1U
#define CMD_4WD_SWA         0U
#define CMD_4WD_SWB         0U
#define CMD_LOCK_SWA        1U
#define CMD_LOCK_SWB        0U

/* ---- 时间参数 (单位 ms, 由 LPTMR 中断时基计时) ---- */
#define KEY_DEBOUNCE_MS     30U     /* 按键消抖 */
#define FB_STABLE_MS        50U     /* 位置反馈需连续稳定的时间 */
#define STEP_WAIT_MS        300U    /* 到位后等待时间, 再发送下一个状态 */
#define STEP_TIMEOUT_MS     10000U  /* 单步到位超时, 超时判失败 */
#define BUZZER_ALARM_MS     4000U   /* 测试失败时蜂鸣器鸣叫时长 (ms) */
#define BUZZER_ALARM_TEST     1000U
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */
/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
/* USER CODE BEGIN PV */
/* 测试序列: 2WD -> 4WD -> 4WD_LOCK -> 4WD -> 2WD */
static const motor_pos_t s_testSeq[] =
{
    POS_2WD, POS_4WD, POS_4WD_LOCK, POS_4WD, POS_2WD
};
#define TEST_STEP_CNT   ((uint8_t)(sizeof(s_testSeq) / sizeof(s_testSeq[0])))

static volatile uint32_t s_tickMs        = 0U;    /* 1ms 系统节拍 */
static volatile uint8_t  s_subTick       = 0U;    /* 125us 子节拍计数 (满 8 次为 1ms) */
static volatile bool     s_buzzerEn      = false; /* 蜂鸣器 PWM 输出使能 */
static volatile uint8_t  s_buzzerLevel   = 0U;    /* 蜂鸣器当前引脚电平 */
static volatile uint32_t s_buzzerTimerMs = 0U;    /* 蜂鸣器定时关闭倒计时 (ms, 0=持续响或已停) */
/* USER CODE END PV */

/* Private function declare --------------------------------------------------*/
/* USER CODE BEGIN PFDC */
static uint32_t Tick_Get(void);
static void Delay_Ms(uint32_t ms);
static bool Key_Pressed(void);
static motor_pos_t Motor_ReadFeedback(void);
static void Motor_SendCmd(motor_pos_t target);
static void Led_Set(bool green, bool red);
static void Buzzer_Stop(void);
static void Buzzer_BeepMs(uint32_t durationMs);
static void Test_Run(void);
/* USER CODE END PFDC */
static void Board_Init(void);

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
/**
 * @brief LPTMR0 比较匹配中断服务函数, 125us 触发一次 (24MHz, compare=2999)
 *        1) 蜂鸣器使能时翻转 PTA7, 输出 4kHz 50% 占空比方波
 *        2) 每 8 次中断 (1ms) 累加一次 s_tickMs 并处理蜂鸣器定时关闭
 */
void lpTMR0_IRQHandler(void)
{
    if (lpTMR_DRV_GetCompareFlag(0U))
    {
        lpTMR_DRV_ClearCompareFlag(0U);

        /* 1. GPIO 模拟 4kHz PWM 驱动蜂鸣器 */
        if (s_buzzerEn)
        {
            s_buzzerLevel ^= 1U;
            PINS_DRV_WritePin(PIN_BUZZER_GPIO, PIN_BUZZER_NUM, s_buzzerLevel);
        }

        /* 2. 8 * 125us = 1ms 系统节拍 + 蜂鸣器非阻塞定时关闭 */
        s_subTick++;
        if (s_subTick >= LPTMR_TICKS_PER_MS)
        {
            s_subTick = 0U;
            s_tickMs++;

            if (s_buzzerEn && (s_buzzerTimerMs > 0U))
            {
                s_buzzerTimerMs--;
                if (s_buzzerTimerMs == 0U)
                {
                    s_buzzerEn = false;
                    s_buzzerLevel = BUZZER_OFF_LEVEL;
                    PINS_DRV_WritePin(PIN_BUZZER_GPIO, PIN_BUZZER_NUM, BUZZER_OFF_LEVEL);
                }
            }
        }
    }
}

static uint32_t Tick_Get(void)
{
    return s_tickMs;
}

/** @brief 基于 1ms 中断节拍的延时 */
static void Delay_Ms(uint32_t ms)
{
    uint32_t t0 = Tick_Get();

    while ((uint32_t)(Tick_Get() - t0) < ms)
    {
    }
}

/** @brief 带消抖的按键检测, 返回一次有效按下(等待释放后才返回) */
static bool Key_Pressed(void)
{
    if (PINS_DRV_ReadPin(PIN_KEY_GPIO, PIN_KEY_NUM) != KEY_ACTIVE_LEVEL)
    {
        return false;
    }
    Delay_Ms(KEY_DEBOUNCE_MS);
    if (PINS_DRV_ReadPin(PIN_KEY_GPIO, PIN_KEY_NUM) != KEY_ACTIVE_LEVEL)
    {
        return false;
    }
    /* 等待释放, 避免重复触发 */
    while (PINS_DRV_ReadPin(PIN_KEY_GPIO, PIN_KEY_NUM) == KEY_ACTIVE_LEVEL)
    {
    }
    return true;
}

/** @brief 读取电机位置反馈 (Data2=PTB1, Data1=PTB0) */
static motor_pos_t Motor_ReadFeedback(void)
{
    uint32_t d1 = PINS_DRV_ReadPin(PIN_DATA1_GPIO, PIN_DATA1_NUM) ? 1U : 0U;
    uint32_t d2 = PINS_DRV_ReadPin(PIN_DATA2_GPIO, PIN_DATA2_NUM) ? 1U : 0U;

    if ((d2 == 0U) && (d1 == 0U))
    {
        return POS_2WD;
    }
    if ((d2 == 0U) && (d1 == 1U))
    {
        return POS_4WD;
    }
    if ((d2 == 1U) && (d1 == 0U))
    {
        return POS_4WD_LOCK;
    }
    return POS_INVALID;
}

/** @brief 通过 SWA/SWB 输出目标位置指令 */
static void Motor_SendCmd(motor_pos_t target)
{
    uint8_t a = 0U;
    uint8_t b = 0U;

    switch (target)
    {
        case POS_2WD:      a = CMD_2WD_SWA;  b = CMD_2WD_SWB;  break;
        case POS_4WD:      a = CMD_4WD_SWA;  b = CMD_4WD_SWB;  break;
        case POS_4WD_LOCK: a = CMD_LOCK_SWA; b = CMD_LOCK_SWB; break;
        default: break;
    }
    PINS_DRV_WritePin(PIN_SWA_GPIO, PIN_SWA_NUM, a);
    PINS_DRV_WritePin(PIN_SWB_GPIO, PIN_SWB_NUM, b);
}

static void Led_Set(bool green, bool red)
{
    PINS_DRV_WritePin(PIN_LED_G_GPIO, PIN_LED_G_NUM, green ? LED_ON_LEVEL : (uint8_t)!LED_ON_LEVEL);
    PINS_DRV_WritePin(PIN_LED_R_GPIO, PIN_LED_R_NUM, red   ? LED_ON_LEVEL : (uint8_t)!LED_ON_LEVEL);
}

/** @brief 立即关闭蜂鸣器并拉低引脚 (确保 NPN 截止) */
static void Buzzer_Stop(void)
{
    s_buzzerEn = false;
    s_buzzerTimerMs = 0U;
    s_buzzerLevel = BUZZER_OFF_LEVEL;
    PINS_DRV_WritePin(PIN_BUZZER_GPIO, PIN_BUZZER_NUM, BUZZER_OFF_LEVEL);
}

/** @brief 启动蜂鸣器鸣叫指定时长 (ms); durationMs=0 表示持续鸣叫 */
static void Buzzer_BeepMs(uint32_t durationMs)
{
    s_buzzerEn = false;
    s_buzzerTimerMs = durationMs;
    s_buzzerEn = true;
}

/**
 * @brief 执行完整测试流程. 每发一个目标位置, 等反馈稳定到位后再等待,
 *        任一步超时则失败. 全部通过亮绿灯, 否则亮红灯并鸣叫 3s 后停止.
 */
static void Test_Run(void)
{
    test_state_t result = TEST_PASS;
    uint8_t step;

    Led_Set(false, false);
    Buzzer_Stop();

    for (step = 0U; step < TEST_STEP_CNT; step++)
    {
        motor_pos_t target = s_testSeq[step];
        uint32_t tStart;
        uint32_t tStable = 0U;
        bool stable = false;
        bool arrived = false;

        Motor_SendCmd(target);
        tStart = Tick_Get();

        while ((uint32_t)(Tick_Get() - tStart) < STEP_TIMEOUT_MS)
        {
            if (Motor_ReadFeedback() == target)
            {
                if (!stable)
                {
                    stable = true;
                    tStable = Tick_Get();
                }
                else if ((uint32_t)(Tick_Get() - tStable) >= FB_STABLE_MS)
                {
                    arrived = true;
                    break;
                }
            }
            else
            {
                stable = false;     /* 反馈抖动/未到位, 重新计时 */
            }
        }

        if (!arrived)
        {
            result = TEST_FAIL;
            break;
        }

        /* 电机到达指定位置后等待, 再发送下一个状态 */
        if ((step + 1U) < TEST_STEP_CNT)
        {
            Delay_Ms(STEP_WAIT_MS);
        }
    }

    if (result == TEST_PASS)
    {
        Led_Set(true, false);               /* 绿灯: 测试通过 */
        Buzzer_Stop();
        //Buzzer_BeepMs(BUZZER_ALARM_MS);     /* 蜂鸣器响 3s 后自动停止 */
    }
    else
    {
        Led_Set(false, true);               /* 红灯: 测试失败 */
        Buzzer_BeepMs(BUZZER_ALARM_MS);     /* 蜂鸣器响 3s 后自动停止 */
    }
}
/* USER CODE END 0 */


/**
 * @brief  The application entry point.
 * @retval int
 */
int main(void)
{
    /* USER CODE BEGIN 1 */
    /* USER CODE END 1 */
    Board_Init();
    /* USER CODE BEGIN 2 */
    Led_Set(false, false);
    Buzzer_Stop();
    Motor_SendCmd(POS_2WD);         /* 上电默认输出 2WD 指令电平 */

    lpTMR_DRV_ClearCompareFlag(0U);
    /* 设置 125us 中断周期 (若已在 YCT 中将 LPTMR_Config 的 compare 改为 2999, 此行可省略) */
    lpTMR_DRV_SetCompareValueByCount(0U, LPTMR_COMPARE_125US);
    lpTMR_DRV_SetInterrupt(0U, true);
    INT_SYS_EnableIRQ(lpTMR0_IRQn);
    lpTMR_DRV_StartCounter(0U);     /* 启动 125us 中断时基 (4kHz PWM + 1ms 节拍) */
    /* USER CODE END 2 */

    /* Infinite loop */
    /* USER CODE BEGIN WHILE */
    while (1)
    {
        /* USER CODE END WHILE */
        /* USER CODE BEGIN 3 */
        if (Key_Pressed())          /* 点按开始测试 (结束后再按可重测) */
        {
            Test_Run();
        }
    }
    /* USER CODE END 3 */
}

static void Board_Init(void)
{
    CLOCK_SYS_Init(g_clockManConfigsArr,CLOCK_MANAGER_CONFIG_CNT,g_clockManCallbacksArr,CLOCK_MANAGER_CALLBACK_CNT);
    if(STATUS_SUCCESS != CLOCK_SYS_UpdateConfiguration(CLOCK_MANAGER_ACTIVE_INDEX,CLOCK_MANAGER_POLICY_AGREEMENT))
    {
        /* USER CODE BEGIN ERROR_HANDLER 1 */
        SystemSoftwareReset();
        /* USER CODE END ERROR_HANDLER 1 */
    }
    INT_SYS_ConfigInit();
    lpTMR_DRV_Init(0,&LPTMR_Config,false);
    PINS_DRV_Init(NUM_OF_CONFIGURED_PINS0,g_pin_mux_InitConfigArr0);
}

/* USER CODE BEGIN 4 */
/* USER CODE END 4 */