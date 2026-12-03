// Host (Linux) replacement for the parts of the Arduino core and the Pico SDK that the reused ce_pico_* firmware files
// use. The two cores become two threads, GPIOs a table, PIO is replaced by the bus in src/host_bus.cpp.
#ifndef __PICO_SHIM_H__
#define __PICO_SHIM_H__

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <sys/types.h>

#include <atomic>
#include <mutex>

#ifndef MIN
    #define MIN(a, b)   (((a) < (b)) ? (a) : (b))
#endif

#ifndef MAX
    #define MAX(a, b)   (((a) > (b)) ? (a) : (b))
#endif

#define __not_in_flash_func(x)  x
#define __time_critical_func(x) x

//--------------------------------------------------------
// time
uint32_t millis(void);
uint32_t micros(void);
uint32_t time_us_32(void);
uint64_t time_us_64(void);
void delay(uint32_t ms);
void sleep_ms(uint32_t ms);
void sleep_us(uint64_t us);
void tight_loop_contents(void);

//--------------------------------------------------------
// cores - core 0 is the thread which runs setup() + loop(), core 1 the one from multicore_launch_core1()
int get_core_num(void);
void hostSetCoreNum(int core);          // for the threads started by the shim

static inline void __dmb(void) { std::atomic_thread_fence(std::memory_order_seq_cst); }

void multicore_reset_core1(void);
void multicore_fifo_drain(void);
void multicore_launch_core1(void (*entry)(void));
void multicore_lockout_start_blocking(void);
void multicore_lockout_end_blocking(void);
bool flash_safe_execute_core_init(void);

// core 0 has nothing to do: wait for data on its sockets or for a message from core 1, at most maxMs
void hostIdleWait(uint32_t maxMs);
void hostWake(void);

//--------------------------------------------------------
// GPIO - outputs are ignored, inputs come from a table (default H - the bus lines are active L)
#define GPIO_IN     false
#define GPIO_OUT    true

#define INPUT           0
#define OUTPUT          1
#define INPUT_PULLUP    2
#define LOW             0
#define HIGH            1

enum gpio_function { GPIO_FUNC_XIP = 0, GPIO_FUNC_SPI, GPIO_FUNC_UART, GPIO_FUNC_I2C, GPIO_FUNC_PWM, GPIO_FUNC_SIO,
                     GPIO_FUNC_PIO0, GPIO_FUNC_PIO1, GPIO_FUNC_GPCK, GPIO_FUNC_USB, GPIO_FUNC_NULL = 0x1f };
enum gpio_drive_strength { GPIO_DRIVE_STRENGTH_2MA = 0, GPIO_DRIVE_STRENGTH_4MA, GPIO_DRIVE_STRENGTH_8MA, GPIO_DRIVE_STRENGTH_12MA };

void gpio_init(uint gpio);
void gpio_set_dir(uint gpio, bool out);
void gpio_put(uint gpio, bool value);
bool gpio_get(uint gpio);
uint32_t gpio_get_all(void);
void gpio_set_function(uint gpio, int fn);
void gpio_set_drive_strength(uint gpio, int strength);
void gpio_disable_pulls(uint gpio);
void gpio_pull_up(uint gpio);
void pinMode(int pin, int mode);

void hostGpioSetInput(uint gpio, bool level);   // e.g. the variant strap

//--------------------------------------------------------
// pico_util queue - thread safe
struct queue_t {
    std::mutex* lock = nullptr;
    uint8_t* data = nullptr;
    uint elementSize = 0;
    uint count = 0;
    uint head = 0;
    uint used = 0;
};

void queue_init(queue_t* q, uint elementSize, uint count);
bool queue_is_empty(queue_t* q);
bool queue_try_add(queue_t* q, const void* data);
bool queue_try_remove(queue_t* q, void* data);

#endif
