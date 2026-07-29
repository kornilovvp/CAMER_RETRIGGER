#include "user_main.h"
#include "main.h"



///------------------------------------------------------------------------------------
//---------------------------parametrs_init-------------------------------------
#define TIM2_TICKS_PER_US  100u   // TIM2 = 100 МГц (SYSCLK 100 МГц, PSC=0) → 100 тиков на 1 мкс

volatile uint8_t  g_trigger_active  = 0;   // 1 = триггер есть (импульсы идут), 0 = тишина
volatile uint32_t g_pulse_count     = 0;   // счётчик в текущем окне
volatile uint32_t g_pulse_last_sec  = 0;   // сколько импульсов было за прошлую секунду
volatile uint32_t g_last_pulse_ms   = 0;   // время последнего импульса
uint32_t width_us = 0;

// --- DEBUG: добавить «dbg» в Live Watch (IAR) и развернуть ---
typedef struct {
    uint8_t  in1;            // PB6: 1 = замкнуто на GND (сырое состояние, до перестановки бит)
    uint8_t  in2;            // PB7
    uint8_t  in3;            // PB8
    uint8_t  in4;            // PB9
    uint8_t  code;           // собранный 4-битный код (0..15) после маппинга
    uint8_t  bypass;         // 1 = сквозной режим (код 0)
    uint32_t width_us;       // выбранная ширина, мкс (0 в bypass)
    uint32_t arr;            // что записано в ARR таймера
    uint32_t pulses_per_sec; // импульсов за прошлую секунду
} debug_t;
volatile debug_t dbg = {0};


   // Таблица: [код с ног] → ширина в µs
// ЗАПОЛНИМ из твоей таблички!
static const uint8_t width_table[16] = {
//  код: 0   1   2   3   4   5   6   7   8   9  10  11  12  13  14  15
         0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15
};


///------------------------------------------------------------------------------------
//---------------------------procedurs------------------------------------------
extern TIM_HandleTypeDef htim2;
extern TIM_HandleTypeDef htim16;
extern IWDG_HandleTypeDef hiwdg;



///------------------------------------------------------------------------------------

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
  if (htim->Instance == TIM2) {
    g_pulse_count++;                    // +1 импульс
    g_last_pulse_ms  = HAL_GetTick();
    g_trigger_active = 1;               // только что был импульс → триггер есть
  }
  if (htim->Instance == TIM16) {

  user_timer_1ms();
  }
}








// чтение пина: замкнуто на землю (Pull-up + активный низкий) = 1
static inline uint8_t in_active(GPIO_TypeDef *port, uint16_t pin) {
    return (HAL_GPIO_ReadPin(port, pin) == GPIO_PIN_RESET) ? 1u : 0u;
}



///------------------------------------------------------------------------------------
//---------------------------------Bypass (код 0)--------------------------------------
// код 0 = «сквозной» режим: PA2 просто повторяет PA0, без ретригера
// (что пришло — то и ушло; латентность копирования ~0.3–0.5 мкс через EXTI)
static uint8_t bypass_mode = 0;

static void bypass_enter(void)
{
    GPIO_InitTypeDef gi = {0};

    // PA2 → обычный выход, сразу выставляем текущий уровень входа
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_2, HAL_GPIO_ReadPin(GPIOA, GPIO_PIN_0));
    gi.Pin   = GPIO_PIN_2;
    gi.Mode  = GPIO_MODE_OUTPUT_PP;
    gi.Pull  = GPIO_NOPULL;
    gi.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &gi);

    // PA0 → EXTI по обоим фронтам.
    // ВАЖНО: сначала DeInit — HAL_GPIO_Init пишет AFR ТОЛЬКО в AF-режиме, поэтому без этого
    // на пине остаётся AF1 и вход TIM2_CH1 продолжает видеть сигнал: таймер зря
    // запускается, даёт update-IRQ (двойной счёт импульсов) и может оставить CEN=1
    // как раз в момент выхода из bypass.
    HAL_GPIO_DeInit(GPIOA, GPIO_PIN_0);
    gi.Pin  = GPIO_PIN_0;
    gi.Mode = GPIO_MODE_IT_RISING_FALLING;
    gi.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOA, &gi);

    __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_0);
    HAL_NVIC_SetPriority(EXTI0_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(EXTI0_IRQn);
}

static void bypass_exit(void)
{
    GPIO_InitTypeDef gi = {0};

    HAL_NVIC_DisableIRQ(EXTI0_IRQn);
    HAL_GPIO_DeInit(GPIOA, GPIO_PIN_0);              // снимает EXTI-конфигурацию
    __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_0);

    // PA0, PA2 → обратно на AF1 (TIM2_CH1 вход / TIM2_CH3 выход), как в MSP
    gi.Pin       = GPIO_PIN_0 | GPIO_PIN_2;
    gi.Mode      = GPIO_MODE_AF_PP;
    gi.Pull      = GPIO_NOPULL;
    gi.Speed     = GPIO_SPEED_FREQ_LOW;
    gi.Alternate = GPIO_AF1_TIM2;
    HAL_GPIO_Init(GPIOA, &gi);
}

// сквозное копирование: вход → выход (перекрывает слабый обработчик из startup)
void EXTI0_IRQHandler(void)
{
    __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_0);
    if (GPIOA->IDR & GPIO_PIN_0) {
        GPIOA->BSRR = GPIO_PIN_2;                    // вход высокий → выход высокий
    } else {
        GPIOA->BSRR = (uint32_t)GPIO_PIN_2 << 16u;   // вход низкий → выход низкий
        g_pulse_count++;                             // диагностика — как в ретригере
        g_last_pulse_ms  = HAL_GetTick();
        g_trigger_active = 1;
    }
}




///------------------------------------------------------------------------------------
//---------------------------------------Init---------------------------------------
void user_init()
{
  __HAL_DBGMCU_FREEZE_IWDG();                         // в отладке (брейкпоинты) собака стоит,
                                                      // иначе каждая остановка = reset
  htim2.Instance->CR1 |= TIM_CR1_OPM | TIM_CR1_URS;   // OPM: один импульс на запуск;
                                                      // URS: прерывание только по переполнению
                                                      // (UG и slave-reset его не вызывают)
  HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_3);

  user_proces();                                      // сразу считать DIP → ARR (preload)
  htim2.Instance->EGR = TIM_EGR_UG;                   // перенести ARR в теневой регистр,
                                                      // чтобы ПЕРВЫЙ импульс уже имел правильную ширину
                                                      // (URS=1 → UG не вызывает прерывания)

  __HAL_TIM_CLEAR_FLAG(&htim2, TIM_FLAG_UPDATE);      // сбросить флаг update после UG,
  __HAL_TIM_ENABLE_IT(&htim2, TIM_IT_UPDATE);         // иначе первое же прерывание будет ложным
//HAL_TIM_Base_Start(&htim16);
}



///------------------------------------------------------------------------------------
//---------------------------------------Process---------------------------------------


void user_proces(void)
{


// SH-7050TA: реальный маппинг снят эмпирически через dbg (16.07.2026, полная таблица 0..15):
// позиция «1» → PB8 (IN_3), «2» → PB6 (IN_1), «4» → PB9 (IN_4), «8» → PB7 (IN_2)
uint8_t code = (in_active(IN_3_GPIO_Port, IN_3_Pin) << 0)   // PB8 = «1»
             | (in_active(IN_1_GPIO_Port, IN_1_Pin) << 1)   // PB6 = «2»
             | (in_active(IN_4_GPIO_Port, IN_4_Pin) << 2)   // PB9 = «4»
             | (in_active(IN_2_GPIO_Port, IN_2_Pin) << 3);  // PB7 = «8»

if (code == 0u) {
    // код 0 → «насквозь»: выход повторяет вход без ретригера
    if (!bypass_mode) { bypass_mode = 1; bypass_enter(); }
} else {
    uint8_t was_bypass = bypass_mode;
    if (was_bypass) { bypass_mode = 0; bypass_exit(); }

    width_us = width_table[code];
    uint32_t arr_new = 2u + width_us * TIM2_TICKS_PER_US;

    // У ARR включён preload (ARPE=1): запись ложится в теневой регистр только по update-событию,
    // то есть в КОНЦЕ следующего импульса. Из-за этого первый импульс после смены DIP
    // шёл бы ещё старой шириной. При съёмке «один кадр = один импульс» это выглядит
    // как «регулировка не работает»: результат всегда на один кадр позади.
    // Поэтому если ARR изменился и таймер свободен (CEN=0) — переносим его сразу
    // через UG (URS=1 → прерывания не будет). Во время импульса UG не трогаем,
    // иначе он сбросит счётчик и испортит уже идущий импульс.
    if (was_bypass || htim2.Instance->ARR != arr_new) {
        __HAL_TIM_SET_AUTORELOAD(&htim2, arr_new);
        if (!(htim2.Instance->CR1 & TIM_CR1_CEN)) {
            htim2.Instance->EGR = TIM_EGR_UG;
        }
    }
}

    // --- диагностика: состояние триггера ---
    __disable_irq();                        // чтобы ISR не «мигнул» между проверкой и записью
    if (HAL_GetTick() - g_last_pulse_ms > 200u) {
        g_trigger_active = 0;               // 200 мс тишины → триггера нет
    }
    __enable_irq();

    // --- диагностика: импульсов за секунду, без переполнения ---
    static uint32_t window_start = 0;
    if (HAL_GetTick() - window_start >= 1000u) {
        window_start = HAL_GetTick();       // без «догона» после пауз (брейкпоинты и т.п.)
        __disable_irq();                    // атомарный снимок, чтобы не потерять импульс
        g_pulse_last_sec = g_pulse_count;   // частота (Гц) за прошлую секунду
        g_pulse_count    = 0;               // сброс
        __enable_irq();
    }

    // --- DEBUG: актуальное состояние для Live Watch ---
    dbg.in1 = in_active(IN_1_GPIO_Port, IN_1_Pin);   // PB6
    dbg.in2 = in_active(IN_2_GPIO_Port, IN_2_Pin);   // PB7
    dbg.in3 = in_active(IN_3_GPIO_Port, IN_3_Pin);   // PB8
    dbg.in4 = in_active(IN_4_GPIO_Port, IN_4_Pin);   // PB9
    dbg.code           = code;
    dbg.bypass         = bypass_mode;
    dbg.width_us       = bypass_mode ? 0u : width_us;
    dbg.arr            = htim2.Instance->ARR;        // preload-регистр (что запрошено)
    dbg.pulses_per_sec = g_pulse_last_sec;

    // --- IWDG: главный цикл жив → сбрасываем собаку (таймаут ~512 мс) ---
    HAL_IWDG_Refresh(&hiwdg);

/*
    // --- ИМИТАЦИЯ КАМЕРЫ: 1 импульс/сек ---
    static uint32_t sim_ms = 0;
    if (HAL_GetTick() - sim_ms >= 1000u) {
        sim_ms = HAL_GetTick();
        user_test_pulse();          // программный старт таймера = «фронт от камеры»
    }
*/
}



///------------------------------------------------------------------------------------
//---------------------------------Timer---------------------------------------------
void user_timer_1ms()
{

}
//------------------------------------------------------------------------------



void user_test_pulse(void)
{
    if (!(htim2.Instance->CR1 & TIM_CR1_CEN)) {   // только если таймер свободен
        htim2.Instance->CR1 |= TIM_CR1_CEN;
    }
}
