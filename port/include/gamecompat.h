/* The Savage Empire's own declarations for the runtime's compat.h (runtime/include/compat.h
   includes this file, force-included into every game source compiled for the host). Ultima VI's
   port/include/gamecompat.h is the model (its music driver's entries); Savage Empire's drivers
   (the VGA driver, STRAX.DRV) will add theirs here as they are rewritten in C. */
#ifndef PORT_GAMECOMPAT_H
#define PORT_GAMECOMPAT_H

/* STRAX.DRV's AdLib entry (port/sys/strax.c): SRC_S/music.c's LoadSoundDriver takes its driver's
   entries from there (its host branch) */
#include "../sys/strax.h"

#endif
