/*
 * earlypump.so - LD_PRELOAD helper for test runs of unmodified builds.
 *
 * Chocolate Doom waits startup_delay (1000 ms), then throws away all queued
 * events. Whether the compositor's resize is among them is a race. With this
 * loaded the resize is always read before that point ("early"), without it the
 * stand-in compositor always delivers it after that point ("late").
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>

void SDL_Delay(uint32_t ms)
{
    void (*delay)(uint32_t) = (void (*)(uint32_t)) dlsym(RTLD_NEXT, "SDL_Delay");
    void (*pump)(void) = (void (*)(void)) dlsym(RTLD_NEXT, "SDL_PumpEvents");

    delay(ms);

    if (ms == 1000)
    {
        pump();
    }
}
