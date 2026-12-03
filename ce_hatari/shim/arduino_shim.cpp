// host shim - time, cores as threads, GPIO table, queues. See include/pico_shim.h
#include <Arduino.h>

#include <chrono>
#include <thread>
#include <set>
#include <poll.h>
#include <unistd.h>
#include <sys/eventfd.h>

static const auto startTime = std::chrono::steady_clock::now();

uint64_t time_us_64(void)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - startTime).count();
}

uint32_t time_us_32(void)   { return (uint32_t) time_us_64(); }
uint32_t micros(void)       { return (uint32_t) time_us_64(); }
uint32_t millis(void)       { return (uint32_t) (time_us_64() / 1000); }

void sleep_us(uint64_t us)  { std::this_thread::sleep_for(std::chrono::microseconds(us)); }
void sleep_ms(uint32_t ms)  { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
void delay(uint32_t ms)     { sleep_ms(ms); }
void tight_loop_contents(void) { std::this_thread::yield(); }

//--------------------------------------------------------
static thread_local int coreNum = 0;

int get_core_num(void)          { return coreNum; }
void hostSetCoreNum(int core)   { coreNum = core; }

void multicore_reset_core1(void) {}
void multicore_fifo_drain(void) {}
void multicore_lockout_start_blocking(void) {}
void multicore_lockout_end_blocking(void) {}
bool flash_safe_execute_core_init(void) { return true; }

void multicore_launch_core1(void (*entry)(void))
{
    std::thread([entry]() {
        hostSetCoreNum(1);
        entry();
    }).detach();
}

//--------------------------------------------------------
// core 0 idle wait - on the pico core 0 just spins in its loop, here it sleeps till a socket has data, core 1 sends
// something, or maxMs passes
static int wakeFd = -1;
static std::once_flag wakeOnce;
#define MAX_POLL_FDS_GUARD  16
// open sockets, maintained by ethernet_shim.cpp (core 0 only). Never freed - the device threads still run while the
// process exits, a static destructor would pull it from under them.
std::set<int>& hostSocketFds = *new std::set<int>();

static void wakeInit(void)
{
    std::call_once(wakeOnce, []() { wakeFd = eventfd(0, EFD_NONBLOCK); });
}

void (*hostWakeHook)(void) = nullptr;

void hostWake(void)
{
    wakeInit();
    uint64_t one = 1;
    ssize_t r = write(wakeFd, &one, sizeof(one));
    (void) r;
}

void hostIdleWait(uint32_t maxMs)
{
    wakeInit();

    struct pollfd fds[MAX_POLL_FDS_GUARD];
    nfds_t n = 0;

    fds[n].fd = wakeFd;
    fds[n].events = POLLIN;
    n++;

    for(int fd : hostSocketFds) {
        if(n >= (nfds_t) MAX_POLL_FDS_GUARD) {
            break;
        }
        fds[n].fd = fd;
        fds[n].events = POLLIN;
        n++;
    }

    poll(fds, n, (int) maxMs);

    uint64_t val;
    ssize_t r = read(wakeFd, &val, sizeof(val));    // clear the wake
    (void) r;
}

//--------------------------------------------------------
// GPIO - inputs default H
static std::atomic<uint32_t> gpioInputs{0xffffffff};

void gpio_init(uint) {}
void gpio_set_dir(uint, bool) {}
void gpio_put(uint, bool) {}
void gpio_set_function(uint, int) {}
void gpio_set_drive_strength(uint, int) {}
void gpio_disable_pulls(uint) {}
void gpio_pull_up(uint) {}
void pinMode(int, int) {}

bool gpio_get(uint gpio)        { return (gpioInputs.load() >> (gpio & 31)) & 1; }
uint32_t gpio_get_all(void)     { return gpioInputs.load(); }

void hostGpioSetInput(uint gpio, bool level)
{
    uint32_t bit = 1u << (gpio & 31);
    if(level) gpioInputs |= bit;
    else      gpioInputs &= ~bit;
}

//--------------------------------------------------------
void queue_init(queue_t* q, uint elementSize, uint count)
{
    q->lock = new std::mutex();
    q->data = new uint8_t[elementSize * count];
    q->elementSize = elementSize;
    q->count = count;
    q->head = 0;
    q->used = 0;
}

bool queue_is_empty(queue_t* q)
{
    std::lock_guard<std::mutex> lk(*q->lock);
    return q->used == 0;
}

bool queue_try_add(queue_t* q, const void* data)
{
    {
        std::lock_guard<std::mutex> lk(*q->lock);
        if(q->used >= q->count) {
            return false;
        }

        uint idx = (q->head + q->used) % q->count;
        memcpy(q->data + idx * q->elementSize, data, q->elementSize);
        q->used++;
    }

    hostWake();     // core 0 might be in hostIdleWait()
    if(hostWakeHook) {
        hostWakeHook();     // core 1 might wait too (cartridge: host_cart_bus.cpp)
    }
    return true;
}

bool queue_try_remove(queue_t* q, void* data)
{
    std::lock_guard<std::mutex> lk(*q->lock);
    if(q->used == 0) {
        return false;
    }

    memcpy(data, q->data + q->head * q->elementSize, q->elementSize);
    q->head = (q->head + 1) % q->count;
    q->used--;
    return true;
}
