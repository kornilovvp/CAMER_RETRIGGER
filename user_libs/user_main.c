#include "user_main.h"
#include "main.h"



///------------------------------------------------------------------------------------
//---------------------------parametrs_init-------------------------------------
#define TIM2_TICKS_PER_US  100u   // TIM2 = 100 МГц (SYSCLK 100 МГц, PSC=0) → 100 тіків на 1 мкс

volatile uint8_t  g_trigger_active  = 0;   // 1 = тригер є (імпульси йдуть), 0 = тиша
volatile uint32_t g_pulse_count     = 0;   // лічильник у поточному вікні
volatile uint32_t g_pulse_last_sec  = 0;   // скільки імпульсів було за минулу секунду
volatile uint32_t g_last_pulse_ms   = 0;   // час останнього імпульсу
uint32_t width_us = 0;

// --- DEBUG: додати «dbg» у Live Watch (IAR) і розгорнути ---
typedef struct {
    uint8_t  in1;            // PB6: 1 = замкнуто на GND (сирий стан, до перестановки біт)
    uint8_t  in2;            // PB7
    uint8_t  in3;            // PB8
    uint8_t  in4;            // PB9
    uint8_t  code;           // зібраний 4-бітний код (0..15) після мапінгу
    uint8_t  bypass;         // 1 = наскрізний режим (код 0)
    uint32_t width_us;       // обрана ширина, мкс (0 у bypass)
    uint32_t arr;            // що записано в ARR таймера
    uint32_t pulses_per_sec; // імпульсів за минулу секунду
} debug_t;
volatile debug_t dbg = {0};


   // Таблиця: [код з ніг] → ширина в µs
// ЗАПОВНИМО з твоєї таблички!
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
    g_pulse_count++;                    // +1 імпульс
    g_last_pulse_ms  = HAL_GetTick();
    g_trigger_active = 1;               // щойно був імпульс → тригер є
  }
  if (htim->Instance == TIM16) {
  
  user_timer_1ms();
  }
}








// читання піна: замкнуто на землю (Pull-up + активний низький) = 1
static inline uint8_t in_active(GPIO_TypeDef *port, uint16_t pin) {
    return (HAL_GPIO_ReadPin(port, pin) == GPIO_PIN_RESET) ? 1u : 0u;
}



///------------------------------------------------------------------------------------
//---------------------------------Bypass (код 0)--------------------------------------
// код 0 = «наскрізний» режим: PA2 просто повторює PA0, без ретригера
// (що прийшло — те й пішло; латентність копіювання ~0.3–0.5 мкс через EXTI)
static uint8_t bypass_mode = 0;

static void bypass_enter(void)
{
    GPIO_InitTypeDef gi = {0};

    // PA2 → звичайний вихід, одразу виставляємо поточний рівень входу
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_2, HAL_GPIO_ReadPin(GPIOA, GPIO_PIN_0));
    gi.Pin   = GPIO_PIN_2;
    gi.Mode  = GPIO_MODE_OUTPUT_PP;
    gi.Pull  = GPIO_NOPULL;
    gi.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &gi);

    // PA0 → EXTI по обох фронтах (AF-мультиплексор від'єднує TIM2_CH1 від піна)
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
    HAL_GPIO_DeInit(GPIOA, GPIO_PIN_0);              // знімає EXTI-конфігурацію
    __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_0);

    // PA0, PA2 → назад на AF1 (TIM2_CH1 вхід / TIM2_CH3 вихід), як у MSP
    gi.Pin       = GPIO_PIN_0 | GPIO_PIN_2;
    gi.Mode      = GPIO_MODE_AF_PP;
    gi.Pull      = GPIO_NOPULL;
    gi.Speed     = GPIO_SPEED_FREQ_LOW;
    gi.Alternate = GPIO_AF1_TIM2;
    HAL_GPIO_Init(GPIOA, &gi);
}

// наскрізне копіювання: вхід → вихід (перекриває слабкий обробник зі startup)
void EXTI0_IRQHandler(void)
{
    __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_0);
    if (GPIOA->IDR & GPIO_PIN_0) {
        GPIOA->BSRR = GPIO_PIN_2;                    // вхід високий → вихід високий
    } else {
        GPIOA->BSRR = (uint32_t)GPIO_PIN_2 << 16u;   // вхід низький → вихід низький
        g_pulse_count++;                             // діагностика — як у ретригері
        g_last_pulse_ms  = HAL_GetTick();
        g_trigger_active = 1;
    }
}




///------------------------------------------------------------------------------------
//---------------------------------------Init---------------------------------------
void user_init()
{
  __HAL_DBGMCU_FREEZE_IWDG();                         // у дебазі (брейкпоінти) собака стоїть,
                                                      // інакше кожна зупинка = reset
  htim2.Instance->CR1 |= TIM_CR1_OPM | TIM_CR1_URS;   // URS: ??????? ???? ??????? ????????
  HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_3);

  user_proces();                                      // одразу зчитати DIP → ARR (preload)
  htim2.Instance->EGR = TIM_EGR_UG;                   // перенести ARR у тіньовий регістр,
                                                      // щоб ПЕРШИЙ імпульс вже мав правильну ширину
                                                      // (URS=1 → UG не викликає переривання)

  __HAL_TIM_CLEAR_FLAG(&htim2, TIM_FLAG_UPDATE);      // ???????? ?????? ?????? ??? ?????????????
  __HAL_TIM_ENABLE_IT(&htim2, TIM_IT_UPDATE);         // ???????? ?????? ??????? ????????
//HAL_TIM_Base_Start(&htim16);
}



///------------------------------------------------------------------------------------
//---------------------------------------Process---------------------------------------


void user_proces(void)
{


// SH-7050TA: реальний мапінг знято емпірично через dbg (16.07.2026, повна таблиця 0..15):
// позиція «1» → PB8 (IN_3), «2» → PB6 (IN_1), «4» → PB9 (IN_4), «8» → PB7 (IN_2)
uint8_t code = (in_active(IN_3_GPIO_Port, IN_3_Pin) << 0)   // PB8 = «1»
             | (in_active(IN_1_GPIO_Port, IN_1_Pin) << 1)   // PB6 = «2»
             | (in_active(IN_4_GPIO_Port, IN_4_Pin) << 2)   // PB9 = «4»
             | (in_active(IN_2_GPIO_Port, IN_2_Pin) << 3);  // PB7 = «8»

if (code == 0u) {
    // код 0 → «наскрізь»: вихід повторює вхід без ретригера
    if (!bypass_mode) { bypass_mode = 1; bypass_enter(); }
} else {
    uint8_t was_bypass = bypass_mode;
    if (was_bypass) { bypass_mode = 0; bypass_exit(); }

    width_us = width_table[code];
    __HAL_TIM_SET_AUTORELOAD(&htim2, 2u + width_us * TIM2_TICKS_PER_US);

    if (was_bypass) {
        htim2.Instance->EGR = TIM_EGR_UG;   // перший імпульс після bypass одразу з правильним ARR
    }
}

    // --- діагностика: стан тригера ---
    __disable_irq();                        // щоб ISR не «мигнув» між перевіркою і записом
    if (HAL_GetTick() - g_last_pulse_ms > 200u) {
        g_trigger_active = 0;               // 200 мс тиші → тригера нема
    }
    __enable_irq();

    // --- діагностика: імпульсів за секунду, без переповнення ---
    static uint32_t window_start = 0;
    if (HAL_GetTick() - window_start >= 1000u) {
        window_start = HAL_GetTick();       // без «догону» після пауз (брейкпоінти тощо)
        __disable_irq();                    // атомарний знімок, щоб не загубити імпульс
        g_pulse_last_sec = g_pulse_count;   // частота (Гц) за минулу секунду
        g_pulse_count    = 0;               // скид
        __enable_irq();
    }

    // --- DEBUG: актуальний стан для Live Watch ---
    dbg.in1 = in_active(IN_1_GPIO_Port, IN_1_Pin);   // PB6
    dbg.in2 = in_active(IN_2_GPIO_Port, IN_2_Pin);   // PB7
    dbg.in3 = in_active(IN_3_GPIO_Port, IN_3_Pin);   // PB8
    dbg.in4 = in_active(IN_4_GPIO_Port, IN_4_Pin);   // PB9
    dbg.code           = code;
    dbg.bypass         = bypass_mode;
    dbg.width_us       = bypass_mode ? 0u : width_us;
    dbg.arr            = htim2.Instance->ARR;
    dbg.pulses_per_sec = g_pulse_last_sec;

    // --- IWDG: головний цикл живий → скидаємо собаку (таймаут ~512 мс) ---
    HAL_IWDG_Refresh(&hiwdg);
    
/*
    // --- ІМІТАЦІЯ КАМЕРИ: 1 імпульс/сек ---
    static uint32_t sim_ms = 0;
    if (HAL_GetTick() - sim_ms >= 1000u) {
        sim_ms = HAL_GetTick();
        user_test_pulse();          // програмний старт таймера = «фронт від камери»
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
    if (!(htim2.Instance->CR1 & TIM_CR1_CEN)) {   // тільки якщо таймер вільний
        htim2.Instance->CR1 |= TIM_CR1_CEN;
    }
}