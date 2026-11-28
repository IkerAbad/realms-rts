#pragma once

// Macros de perfilado. Sin REALMS_TRACY se reducen a nada: coste cero en el binario.

#if defined(REALMS_TRACY)
#include <tracy/Tracy.hpp>
#define REALMS_PROFILE_ZONE() ZoneScoped
#define REALMS_PROFILE_ZONE_NAMED(name) ZoneScopedN(name)
#define REALMS_PROFILE_FRAME() FrameMark
#else
#define REALMS_PROFILE_ZONE()
#define REALMS_PROFILE_ZONE_NAMED(name)
#define REALMS_PROFILE_FRAME()
#endif
