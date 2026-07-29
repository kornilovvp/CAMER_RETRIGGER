# CAMER_RETRIGGER

Camera trigger pulse re-shaper on **STM32G431CBT6**. An incoming trigger pulse is re-fired
as an output pulse of selectable width — fully in hardware (TIM2 slave trigger + one-pulse
mode), no CPU in the pulse path, ~20 ns start latency.

## How it works

- **PA0** — trigger input (TIM2_CH1, rising edge). Note the board inverts the incoming signal
  (`SN74LVC1G14` Schmitt inverter), so a rising edge on PA0 is the **falling** edge of the
  camera's active-low trigger — i.e. the start of the trigger
- **PA2** — pulse output (TIM2_CH3, PWM mode 2, active-high, idles low = laser off)
- **PB6–PB9** — 4-bit DIP switch (pull-up, closed-to-GND = on):
  - position **1–15** → output pulse of **N µs** per input edge (width change applies on the fly)
  - position **0** → **bypass**: output mirrors input 1:1 via EXTI (~0.5 µs latency), no re-trigger
- Input edges arriving while an output pulse is active are ignored (no re-trigger/stretch)

Clock: HSI 16 MHz → PLL → 100 MHz (TIM2 = 100 ticks/µs). Pulse timing: delay = CCR = 2 ticks,
width = ARR − CCR + 1 ticks, ARR is written from the DIP code each main-loop pass (preload).

## Extras

- **IWDG** watchdog (~512 ms), refreshed in the main loop, frozen while debugging
- `dbg` struct (`user_libs/user_main.c`) for IAR Live Watch: raw DIP inputs, decoded code, width, ARR, pulses/sec
- ⚠️ PB8 doubles as **BOOT0** — program option bytes `nSWBOOT0=0, nBOOT0=1`, otherwise the MCU
  may boot into the system bootloader depending on the switch position

## Build

- IAR EWARM 9.32+: open `EWARM/Project.eww`, build `RIGGER_FOTOCAM`
- Peripherals: `RIGGER_FOTOCAM.ioc` (STM32CubeMX); user logic lives in `user_libs/` and
  `USER CODE` blocks — survives regeneration

Note: the DIP switch (SH-7050TA) is cross-wired on this board; the bit mapping in
`user_main.c` («1»→PB8, «2»→PB6, «4»→PB9, «8»→PB7) was measured empirically — adjust for your wiring.

Project map for AI assistants: [CLAUDE.md](CLAUDE.md).
