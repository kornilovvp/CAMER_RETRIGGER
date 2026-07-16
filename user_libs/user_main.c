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
static uint32_t sel_ms = 0;
static uint32_t sim_ms = 0;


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
//---------------------------------------Init---------------------------------------
void user_init()
{
  htim2.Instance->CR1 |= TIM_CR1_OPM | TIM_CR1_URS;   // URS: ??????? ???? ??????? ????????
  HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_3);

  user_proces();                                      // одразу зчитати DIP → ARR (preload)
  htim2.Instance->EGR = TIM_EGR_UG;                   // перенести ARR у тіньовий регістр,
                                                      // щоб ПЕРШИЙ імпульс вже мав правильну ширину
                                                      // (URS=1 → UG не викликає переривання)

  HAL_NVIC_EnableIRQ(TIM2_IRQn);
  __HAL_TIM_CLEAR_FLAG(&htim2, TIM_FLAG_UPDATE);      // ???????? ?????? ?????? ??? ?????????????
  __HAL_TIM_ENABLE_IT(&htim2, TIM_IT_UPDATE);         // ???????? ?????? ??????? ????????
//HAL_TIM_Base_Start(&htim16);
}



///------------------------------------------------------------------------------------
//---------------------------------------Process---------------------------------------


void user_proces(void)
{


// SH-7050TA за схемою розведений дзеркально:
// позиція «1» → PB9 (IN_4), «2» → PB8 (IN_3), «4» → PB7 (IN_2), «8» → PB6 (IN_1)
uint8_t code = (in_active(IN_4_GPIO_Port, IN_4_Pin) << 0)   // PB9 = «1»
             | (in_active(IN_3_GPIO_Port, IN_3_Pin) << 1)   // PB8 = «2»
             | (in_active(IN_2_GPIO_Port, IN_2_Pin) << 2)   // PB7 = «4»
             | (in_active(IN_1_GPIO_Port, IN_1_Pin) << 3);  // PB6 = «8»

width_us = width_table[code];
__HAL_TIM_SET_AUTORELOAD(&htim2, 2u + width_us * TIM2_TICKS_PER_US);

    // --- діагностика: стан тригера ---
    if (HAL_GetTick() - g_last_pulse_ms > 200u) {
        g_trigger_active = 0;               // 200 мс тиші → тригера нема
    }

    // --- діагностика: імпульсів за секунду, без переповнення ---
    static uint32_t window_start = 0;
    if (HAL_GetTick() - window_start >= 1000u) {
        window_start   += 1000u;
        g_pulse_last_sec = g_pulse_count;   // частота (Гц) за минулу секунду
        g_pulse_count    = 0;               // скид
    }
    
/*    
    // --- ІМІТАЦІЯ КАМЕРИ: 1 імпульс/сек ---
    
    if (HAL_GetTick() - sim_ms >= 1000u) {
        sim_ms = HAL_GetTick();
        user_test_pulse();          // програмний старт таймера = «фронт від камери»
    }
    
  //  user_test_pulse();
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