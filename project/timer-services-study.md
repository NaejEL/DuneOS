# Merging the two timer services (MEASURE-01 study)

Question: can the FreeRTOS timer service task and the `esp_timer` task become one, returning about 2.3 KB of RAM?
Verdict: **not built**: not simple and not safe without a board. What it needs is below.

## What exists (CardPuter build, ESP-IDF 6.0.1)

| | FreeRTOS timer service | `esp_timer` |
|---|---|---|
| Task | "Tmr Svc", priority 1 (`FREERTOS_TIMER_TASK_PRIORITY`), stack `FREERTOS_TIMER_TASK_STACK_DEPTH=2048`, queue of 10 | "esp_timer", stack `ESP_TIMER_TASK_STACK_SIZE=3584`, interrupt level 1 (`ESP_TIMER_INTERRUPT_LEVEL`), systimer backend |
| Users in this tree | `osal_timer_*` (`osal_freertos.c`) behind `duneos/osal.h`: the supervisor, `btn_irq.c`, `drv_usb.c`, `osal_pthread.c` | ESP-IDF's own: the WiFi/BT blobs and the PHY calibration, `esp_event`, the task watchdog's periodic check, light sleep, sntp |

The 2.3 KB is the two stacks' difference plus the queue and TCB of one task, as the owner estimated it; the figure
is not measured and the saving depends on which of the two stacks stays (3584 B is the larger).

## Why it is not a small change

1. The `esp_timer` task cannot be dropped: the WiFi blob and `esp_event` create `esp_timer`s and ESP-IDF starts
   its task in `esp_timer_init()` at boot (`CONFIG_ESP_TIMER_*` has no off switch while those components link).
2. The FreeRTOS timer service cannot be dropped either: `configUSE_TIMERS` is set by the port, and the OSAL timer
   contract (ADR 078, "the callback runs in the RTOS timer-service context, a task") is what four DuneOS callers
   rely on, among them USB detach timing and the button debounce.
3. So the merge is: reimplement `osal_timer_*` on `esp_timer` (task dispatch), then set
   `configUSE_TIMERS` to 0, which also removes `xTimerPendFunctionCall`; any ESP-IDF component that calls it (not listed here: the
   IDF tree has to be searched) would not link. A smaller change is lowering `FREERTOS_TIMER_TASK_STACK_DEPTH`
   after `dbt`'s stack accounting says what the four callbacks need: it saves less than 1 KB and needs the timer
   callbacks' worst depth, which a board run of the callbacks (USB detach, button debounce, supervisor restart
   delay) measures with the watchpoint armed.

## What it needs before it can be built

- A decision on 3 above: callbacks on the `esp_timer` task (shared stack; one callback may block the Wi-Fi timers)
  or a stack-shrink only.
- The callbacks' worst stack depth from a board (the canary guard and `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK`
  name an overflow in one run), and a board run per board, because the change alters how deep timer callbacks recurse
  (the LEG-37 rule: a change of that kind runs on the board before it reaches `main`).
- The measurement kernel's census (`measure-*.yaml`, `measure: task` lines) gives the real stack use of both
  tasks' neighbours; its first run settles the 2.3 KB.
