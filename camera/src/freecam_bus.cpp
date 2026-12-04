// freecam_bus.cpp - the same objects as freecam_bus.c, for the DLL build.
//
// build_menu.sh compiles its own modules as C++ (so the C sources share its headers and
// flags), so the hand-over is built here as C++ too. The two files are the same code; this
// one is what the game build uses, the .c is what the unit tests build, and they are kept
// identical below the comment. Both exist so that neither build depends on the other's
// language rules for the volatile ints.

#include "freecam_bus.h"

// Deliberately plain objects, not atomics: this file is C99 with no includes of its own
// so the test build and the game build compile the same thing. See the header.
static volatile int g_request = FC_BUS_NONE;
static volatile int g_published = FC_BUS_NONE;
static volatile int g_generation = 0;

void fc_bus_request(int on)
{
    g_request = on ? 1 : 0;
}

int fc_bus_take_request(void)
{
    const int want = g_request;
    if (want == FC_BUS_NONE) return FC_BUS_NONE;
    g_request = FC_BUS_NONE;
    return want ? 1 : 0;
}

void fc_bus_publish(int attached)
{
    g_published = attached ? 1 : 0;
    ++g_generation;
}

int fc_bus_published(void)
{
    return g_published;
}

int fc_bus_generation(void)
{
    return g_generation;
}

void fc_bus_reset(void)
{
    g_request = FC_BUS_NONE;
    g_published = FC_BUS_NONE;
    g_generation = 0;
}

const char *fc_bus_state_text(int request, int published, int pending)
{
    if (pending) return "pending";
    if (published == FC_BUS_NONE) return "waiting for the camera";
    if (request != FC_BUS_NONE && request != published) return "pending";
    return published ? "on" : "off";
}
