#ifndef GREEN_SKULL_H
#define GREEN_SKULL_H


/*
 * 💀 greenskull.h 💀
 * A cursed reanimation of <stdlib.h>
 * Everything drips green ooze and reeks of memory allocation.
 * Use with caution... or end up in the heap beyond.
 */

#include <stdlib.h>

/* 🦴 Bone Math 🦴 */
#define bone_abs abs          // abs()
#define ooze_div div          // div()

/* ☠️ Soul Conversion ☠️ */
#define slime_to_double atof  // atof()
#define slime_to_int atoi     // atoi()
#define slime_to_long atol    // atol()
#define slime_to_ll atoll     // atoll()

/* 💚 Reanimated Memory 💚 */
static void *summon_bones(size_t s, size_t c);
static void* summon_goo(size_t s);
static void* reanimate_goo(void *a, size_t s);

/* ⚰️ Program Doom ⚰️ */
#define descend exit          // exit()

/* 🧬 Chaos & Randomness 🧬 */
#define bone_dice rand        // rand()
#define awaken_dice srand     // srand()
#define shuffle_bones qsort   // qsort()

#define Bone void

#endif /* GREEN_SKULL_H */
