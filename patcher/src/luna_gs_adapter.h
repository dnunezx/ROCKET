#ifndef ROCKET_LUNA_GS_ADAPTER_H
#define ROCKET_LUNA_GS_ADAPTER_H

#include <gsKit.h>
#include <gsInline.h>
#include <stdint.h>

/* The copied LUNA renderer keeps its GS calls. These small adapters write
 * those same packets into OSDSYS's current buffer without owning its input. */
static void *rocketHeap(GSGLOBAL *, int, int, int);
static void rocketAlpha(GSGLOBAL *, uint64_t, int);
static void rocketSprite(GSGLOBAL *, float, float, float, float, int, uint64_t);
static void rocketSpriteTexture(GSGLOBAL *, GSTEXTURE *, float, float, float, float,
                                float, float, float, float, int, uint64_t);
static void rocketTriangle(GSGLOBAL *, float, float, float, float, float, float,
                            int, uint64_t, uint64_t, uint64_t);
static void rocketQueue(GSGLOBAL *);
static void rocketFinish(void);
static void rocketFree(GSGLOBAL *, GSTEXTURE *);
static int rocketFloatY(const GSGLOBAL *, float);
static int bindTextureSafe(GSGLOBAL *, GSTEXTURE *);

#define gsKit_heap_alloc rocketHeap
#define gsKit_set_primalpha rocketAlpha
#define gsKit_prim_sprite rocketSprite
#undef gsKit_prim_sprite_texture
#define gsKit_prim_sprite_texture rocketSpriteTexture
#undef gsKit_prim_triangle_gouraud
#define gsKit_prim_triangle_gouraud rocketTriangle
#define gsKit_queue_exec rocketQueue
#define gsKit_finish rocketFinish
#define gsKit_TexManager_free rocketFree
#define gsKit_float_to_int_y rocketFloatY
#define dmaKit_wait_fast rocketFinish
#define LUNA_GIF_TAG_AD(n) ((uint64_t)(n) | (1ULL << 15) | (1ULL << 60))

#endif
