/* ROCKET adapter for LUNA's glass renderer and focus glow.
 * Original LUNA rendering: Danny Nunez (dnunezx), 2026; AFL-3.0.
 * The copied passes remain in luna_*.inc; only framebuffer/packet ownership
 * differs. All asset allocation and decoding happen before OSDSYS starts.
 */
#include "cube_menu.h"
#include "quick_play.h"
#include "luna_gs_adapter.h"
#include <kernel.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* PS2SDK DMA entry points; gsKit already supplies the channel constants. */
extern int dma_channel_wait(int channel, int timeout);
extern int dma_channel_send_normal(int channel, void *data, int qwc, int flags, int spr);

#define PACKET_REGS 96
#define ENV_REGS 32
static u64 packet[2*(PACKET_REGS+1)] __attribute__((aligned(64)));
static u64 pending[2*66] __attribute__((aligned(64)));
static u64 drawEnv[2*(ENV_REGS+1)] __attribute__((aligned(64)));
static int packetCount, pendingCount, envSize, rocketFramebufferHeight;
static u64 nativeFrame;
static GSGLOBAL nativeGs;
static GSTEST nativeTest;
static GSCLAMP nativeClamp;
static GSGLOBAL *gsGlobal = &nativeGs;
static u32 *assetCache;
static u32 nextVram;
static uint32_t frameSerial, clockMs;
static GSTEXTURE coverTexture;
static GSTEXTURE favoriteTextures[ROCKET_FAVORITE_SLOTS];
static int favoriteTextureOwners[ROCKET_FAVORITE_SLOTS];
static int quickPlaySelected;
static float quickPlayBlend;
static RocketCubeMenuPage previousPage;
static struct { GSTEXTURE *texture; uint32_t frame; } residency[12];
static int cubeRenderTarget;
static RocketCubeNativeUI nativeUI;
#define NATIVE_UI_JOBS 24
static struct {
  int x,y;
  u64 color;
  char text[256];
} nativeJobs[NATIVE_UI_JOBS];
static int nativeJobCount;
static void flushAll(void);
static void uploadTexture(GSTEXTURE *texture);

static void sendPacket(const uint64_t *data, int qwords) {
  dma_channel_wait(DMA_CHANNEL_GIF, 0);
  FlushCache(0);
  dma_channel_send_normal(DMA_CHANNEL_GIF, (void *)data, qwords, 0, 0);
  dma_channel_wait(DMA_CHANNEL_GIF, 0);
}

static void flushPacket(void) {
  if (!packetCount) return;
  packet[0] = LUNA_GIF_TAG_AD(packetCount); packet[1] = GIF_AD;
  sendPacket(packet, packetCount+1); packetCount = 0;
}
static void emit(u64 reg, u64 value) {
  if (packetCount == PACKET_REGS) flushPacket();
  packet[2+packetCount*2] = value; packet[3+packetCount*2] = reg; packetCount++;
}
static void flushPending(void) {
  int count = pendingCount; pendingCount = 0;
  for (int i = 0; i < count; i++) emit(pending[3+i*2], pending[2+i*2]);
}
static void flushAll(void) { flushPending(); flushPacket(); }
static void *rocketHeap(GSGLOBAL *g, int count, int bytes, int type) {
  (void)g; (void)bytes; (void)type;
  flushPending();
  pendingCount = count; return pending;
}
static void rocketAlpha(GSGLOBAL *g, uint64_t blend, int pabe) {
  flushPending(); g->PrimAlpha = blend; g->PABE = pabe;
  emit(GS_ALPHA_2, blend); emit(GS_PABE, pabe);
}
static int rocketFloatY(const GSGLOBAL *g, float y) {
  if (cubeRenderTarget < 0) y *= rocketFramebufferHeight/(float)g->Height;
  int value = (int)(y*16)+g->OffsetY;
  return value < 0 ? 0 : value > 65535 ? 65535 : value;
}
static void xy(float x, float y, int z) {
  emit(GS_XYZ2, GS_SETREG_XYZ2(gsKit_float_to_int_x(gsGlobal,x),rocketFloatY(gsGlobal,y),z));
}
static void rocketSprite(GSGLOBAL *g, float x1,float y1,float x2,float y2,int z,u64 color) {
  flushPending();
  emit(GS_PRIM, 6 | (g->PrimAlphaEnable?64:0) | 512);
  emit(GS_RGBAQ, color); xy(x1,y1,z); xy(x2,y2,z);
}

static void rocketTriangle(GSGLOBAL *g,float x1,float y1,float x2,float y2,float x3,float y3,
                           int z,u64 c1,u64 c2,u64 c3) {
  flushPending(); emit(GS_PRIM,3|8|(g->PrimAlphaEnable?64:0)|512);
  emit(GS_RGBAQ,c1);xy(x1,y1,z);emit(GS_RGBAQ,c2);xy(x2,y2,z);emit(GS_RGBAQ,c3);xy(x3,y3,z);
}
static u32 floatBits(float value) { u32 result; memcpy(&result,&value,4); return result; }
static void st(float u,float v) { emit(GS_ST,(u64)floatBits(u)|((u64)floatBits(v)<<32)); }

static int bindTextureSafe(GSGLOBAL *g,GSTEXTURE *t) {
  (void)g;
  if (!t->Vram) {
    t->TBW = (t->Width+63)/64;
    u32 bytes = (t->TBW*64*t->Height*4+8191)&~8191U;
    if (nextVram+bytes > ROCKET_CUBE_COVER_VRAM) return 0;
    t->Vram = nextVram; nextVram += bytes;
  }
  for (int i=0;i<12;i++) {
    if (residency[i].texture && residency[i].texture != t) continue;
    residency[i].texture=t;
    if (residency[i].frame != frameSerial) {
      uploadTexture(t); residency[i].frame=frameSerial;
    }
    return 1;
  }
  return 0;
}
static void rocketSpriteTexture(GSGLOBAL *g,GSTEXTURE *t,float x1,float y1,float u1,float v1,
                                float x2,float y2,float u2,float v2,int z,u64 color) {
  if (!bindTextureSafe(g,t)) return;
  flushPending();
  int tw=0,th=0;while((1<<tw)<t->Width)tw++;while((1<<th)<t->Height)th++;
  emit(GS_TEXFLUSH,0);
  emit(GS_TEX0_2,GS_SETREG_TEX0(t->Vram/256,t->TBW,t->PSM,tw,th,1,0,0,0,0,0,0));
  int linear=t->Filter==GS_FILTER_LINEAR;
  emit(GS_TEX1_2,GS_SETREG_TEX1(1,0,linear,linear,0,0,0));
  emit(GS_CLAMP_2,GS_SETREG_CLAMP(1,1,0,0,0,0));
  emit(GS_PRIM,6|16|(g->PrimAlphaEnable?64:0)|512);
  emit(GS_RGBAQ,(color&0xffffffffULL)|((u64)floatBits(1)<<32));
  st(u1/(1<<tw),v1/(1<<th));xy(x1,y1,z);
  st(u2/(1<<tw),v2/(1<<th));xy(x2,y2,z);
}
static void uploadTexture(GSTEXTURE *t) {
  flushAll();
  emit(GS_BITBLTBUF,GS_SETREG_BITBLTBUF(0,0,0,t->Vram/256,t->TBW,t->PSM));
  emit(GS_TRXPOS,0);emit(GS_TRXREG,GS_SETREG_TRXREG(t->Width,t->Height));emit(GS_TRXDIR,0);
  flushPacket();
  const u8 *pixels=(const u8 *)t->Mem;
  int remaining=t->Width*t->Height/4;
  while(remaining) {
    int count=remaining>8192?8192:remaining;
    packet[0]=(u64)count|(1ULL<<15)|(2ULL<<58);packet[1]=0;
    sendPacket(packet,1);sendPacket((const u64 *)pixels,count);
    pixels+=count*16;remaining-=count;
  }
}
static void rocketQueue(GSGLOBAL *g) { (void)g;flushAll(); }
static void rocketFinish(void) { flushAll(); }
static void rocketFree(GSGLOBAL *g,GSTEXTURE *t) { (void)g;(void)t; }

#include "luna_cube_motion.inc"
static CubeMenu menu;
static float starReflection[CUBE_COUNT];
static int initialized;
enum { MAIN_MENU_MOVE_MS = 150 };
static struct {
  int count, visible, selected, firstRow;
  float offset, offsetFrom, focus, focusFrom, moveAge;
} mainScroll;
#include "luna_cube_glass.inc"
#include "luna_disc_wave.inc"
#include "luna_stars.inc"

int uiBorrowBackgroundWorkPages(GSTEXTURE *pages) {
  for(int i=0;i<2;i++) {
    memset(&pages[i],0,sizeof(pages[i]));pages[i].Width=ROCKET_CUBE_WORK_WIDTH;
    pages[i].Height=ROCKET_CUBE_WORK_HEIGHT;
    pages[i].PSM=GS_PSM_CT32;pages[i].TBW=ROCKET_CUBE_WORK_WIDTH/64;
    pages[i].Vram=ROCKET_CUBE_WORK_VRAM+i*ROCKET_CUBE_WORK_BYTES;
  }
  return 1;
}
static int getFontLineHeight(void) { return nativeUI.lineHeight*2; }
static u64 glassPresetColor(int r,int g,int b,int alpha) {
  int light=r>g?r:g;if(b>light)light=b;light=light*240/255;
  return GS_SETREG_RGBA(light,light,light,alpha);
}
#include "luna_focus_glow.inc"

int rocketCubeMenuStageAssets(void *destination,uint32_t capacity) {
  if(!destination || ((uintptr_t)destination&63) || capacity<ROCKET_CUBE_ASSET_BYTES)return -1;
  assetCache=destination;memset(assetCache,0,ROCKET_CUBE_ASSET_BYTES);
  return 0;
}
int rocketCubeMenuRelocateAssets(void *destination,uint32_t capacity) {
  if(!assetCache||!destination||((uintptr_t)destination&63)||capacity<ROCKET_CUBE_ASSET_BYTES)return -1;
  memmove(destination,assetCache,ROCKET_CUBE_ASSET_BYTES);assetCache=destination;return 0;
}
void *rocketCubeMenuCoverPixels(void) {return assetCache?(u8 *)assetCache+ROCKET_CUBE_BASE_ASSET_BYTES:NULL;}
void *rocketCubeMenuFavoriteEntries(void) {
  return assetCache ? (u8 *)assetCache + ROCKET_CUBE_BASE_ASSET_BYTES + ROCKET_QUICK_PLAY_PIXELS : NULL;
}
void rocketCubeMenuSetQuickPlay(int selected) {quickPlaySelected=selected!=0;}

void rocketCubeMenuCaptureDrawEnv(const void *data) {
  envSize=0;if(!data)return;
  const u64 *p=data;int count=p[0]&0x7fff;
  if(count<4||count>ENV_REGS||((p[0]>>58)&3)||((p[0]>>60)&15)!=1||(p[1]&15)!=14)return;
  u64 scissor=0;int found=0;
  for(int i=0;i<count;i++) {
    u64 reg=p[3+i*2]&255,value=p[2+i*2];
    if(reg==GS_FRAME_1){nativeFrame=value;found|=1;}
    if(reg==GS_SCISSOR_1){scissor=value;found|=2;}
  }
  int psm=(nativeFrame>>24)&63;
  if(found!=3||((nativeFrame>>16)&63)!=10||(psm!=0&&psm!=1)||
      (scissor&2047)||((scissor>>32)&2047)||((scissor>>16)&2047)!=639)return;
  rocketFramebufferHeight=((scissor>>48)&2047)+1;
  if(rocketFramebufferHeight!=224&&rocketFramebufferHeight!=256&&rocketFramebufferHeight!=448&&rocketFramebufferHeight!=512)return;
  if((nativeFrame&511)*8192+640*rocketFramebufferHeight*4>0x300000)return;
  memcpy(drawEnv,p,(count+1)*16);envSize=count+1;
}
int rocketCubeMenuReady(void) { return envSize && assetCache; }
int rocketCubeMenuTextY(int y) { return y/2; }

void rocketCubeMenuSetNativeUI(const RocketCubeNativeUI *ui) {
  memset(&nativeUI,0,sizeof(nativeUI));
  if(ui && ui->measureText && ui->drawText && ui->lineHeight>=8 && ui->lineHeight<=32)
    nativeUI=*ui;
}

static void queueNativeUI(int x,int y,const char *text,u64 color) {
  if(nativeJobCount==NATIVE_UI_JOBS)return;
  nativeJobs[nativeJobCount].x=x;
  nativeJobs[nativeJobCount].y=rocketCubeMenuTextY(y);
  nativeJobs[nativeJobCount].color=color;
  snprintf(nativeJobs[nativeJobCount].text,sizeof(nativeJobs[0].text),"%s",text?text:"");
  nativeJobCount++;
}

static int textWidth(const char *text) {
  return nativeUI.measureText(text);
}
static void textDraw(int x,int y,int right,const char *text,u64 color) {
  char fitted[256];snprintf(fitted,sizeof(fitted),"%s",text);
  int length=strlen(fitted);
  if(textWidth(fitted)>right-x) {
    while(length>0) {fitted[--length]=0;if(textWidth(fitted)+textWidth("...")<=right-x)break;}
    if(length+3<(int)sizeof(fitted))strcat(fitted,"...");
  }
  queueNativeUI(x,y,fitted,color);
}

static void drawQuickPlayCase(float opacity) {
  const float left = 424, centerY = 224;
  const float right = left + ROCKET_QUICK_PLAY_WIDTH;
  const float halfHeight = ROCKET_QUICK_PLAY_HEIGHT * .5f;
  /* Align to complete scanline pairs: one row in a field-height buffer,
   * two rows in a full-height buffer. Draw only the artwork, softening its
   * top/bottom edges without adding an outline or surrounding shadow. */
  float top = 2 * roundf(cubeSY(centerY - halfHeight) * .5f);
  float bottom = 2 * roundf(cubeSY(centerY + halfHeight) * .5f);
  float v = ROCKET_QUICK_PLAY_HEIGHT * 2 / (bottom - top);
  u64 color = GS_SETREG_RGBA(128,128,128,(int)(128 * opacity));
  u64 edge = GS_SETREG_RGBA(128,128,128,(int)(64 * opacity));
  rocketAlpha(gsGlobal, GS_SETREG_ALPHA(0,1,0,1,0), 0);
  rocketSpriteTexture(gsGlobal, &coverTexture, left, top, 0, 0,
                      right, top + 2, ROCKET_QUICK_PLAY_WIDTH, v, 6, edge);
  rocketSpriteTexture(gsGlobal, &coverTexture, left, top + 2, 0, v,
                      right, bottom - 2, ROCKET_QUICK_PLAY_WIDTH, ROCKET_QUICK_PLAY_HEIGHT - v, 6, color);
  rocketSpriteTexture(gsGlobal, &coverTexture, left, bottom - 2, 0, ROCKET_QUICK_PLAY_HEIGHT - v,
                      right, bottom, ROCKET_QUICK_PLAY_WIDTH, ROCKET_QUICK_PLAY_HEIGHT, 6, edge);
}

#include "favorite_ring_motion.inc"

static FavoriteRing favoriteRing;
static float favoriteRingFrontDistance;

void rocketCubeMenuOpenFavorites(void) {
  int pal = rocketFramebufferHeight == 256 || rocketFramebufferHeight == 512;
  favoriteRingInit(&favoriteRing, rocketGamesFavoriteCount(), pal ? 50 : 60);
  for (int i = 0; i < ROCKET_FAVORITE_SLOTS; i++)
    favoriteTextureOwners[i] = -1;
}

void rocketCubeMenuMoveFavorite(int direction) {
  if (favoriteRing.entry.age >= 1000)
    favoriteRingMove(&favoriteRing, direction);
}

int rocketCubeMenuSelectedFavorite(void) { return favoriteRing.selected; }
int rocketCubeMenuFavoriteCanPlay(void) { return favoriteRingCanPlay(&favoriteRing); }

static void drawFavoriteRingTrack(float opacity) {
  enum { SEGMENTS = 40, RINGS = 4 };
  static const float radii[RINGS] = {866, 933, 953, 1014};
  static const float brightness[RINGS] = {0, 1, .85f, 0};
  FavoriteRingPoint center = favoriteRingTransform(&favoriteRing, (FavoriteRingPoint){0,0,0}, 1);
  FavoriteRingPoint axisX = favoriteRingTransform(&favoriteRing, (FavoriteRingPoint){1,0,0}, 1);
  FavoriteRingPoint axisY = favoriteRingTransform(&favoriteRing, (FavoriteRingPoint){0,1,0}, 1);
  float screen[RINGS][SEGMENTS + 1][3];
  for (int segment = 0; segment <= SEGMENTS; segment++) {
    float phase = segment * (FAVORITE_RING_TURN / SEGMENTS);
    float x = cosf(phase), y = sinf(phase);
    float sx = (axisX.x - center.x) * x + (axisY.x - center.x) * y;
    float sy = (axisX.y - center.y) * x + (axisY.y - center.y) * y;
    float sz = (axisX.z - center.z) * x + (axisY.z - center.z) * y;
    for (int ring = 0; ring < RINGS; ring++) {
      float radius = radii[ring];
      float scale = 500 / (600 - center.z - sz * radius);
      screen[ring][segment][0] = 320 + (center.x + radius * sx) * scale;
      screen[ring][segment][1] = cubeSY(240 - (center.y + radius * sy) * scale);
      screen[ring][segment][2] = .67f + .33f * favoriteRingUnit((sz + 1) * .5f);
    }
  }

  // Additive blue light with soft inner and outer edges, drawn in the ring plane.
  rocketAlpha(gsGlobal, GS_SETREG_ALPHA(0,2,0,1,0), 0);
  for (int ring = 0; ring < RINGS - 1; ring++) {
    emit(GS_PRIM, 4 | 8 | 64 | 512);
    for (int segment = 0; segment <= SEGMENTS; segment++) {
      for (int edge = ring; edge <= ring + 1; edge++) {
        const float *vertex = screen[edge][segment];
        int alpha = (int)(100 * opacity * brightness[edge] * vertex[2]);
        emit(GS_RGBAQ, GS_SETREG_RGBA(48,140,226,alpha));
        xy(vertex[0], vertex[1], 2);
      }
    }
  }
  rocketAlpha(gsGlobal, GS_SETREG_ALPHA(0,1,0,1,0), 0);
}

static void drawFavoriteRingCovers(float opacity) {
  int order[ROCKET_FAVORITE_SLOTS];
  FavoriteRingPoint positions[ROCKET_FAVORITE_SLOTS];
  for (int i = 0; i < favoriteRing.count; i++) {
    positions[i] = favoriteRingCoverPosition(&favoriteRing, i);
    int next = i;
    while (next > 0 && positions[order[next - 1]].z > positions[i].z) {
      order[next] = order[next - 1];
      next--;
    }
    order[next] = i;
  }
  for (int i = 0; i < favoriteRing.count; i++) {
    int index = order[i];
    FavoriteRingPoint point = positions[index];
    FavoriteRingSlot slot = favoriteRing.covers[index].current;
    float distance = 600 - point.z;
    if (slot.alpha <= .01f || distance < 64)
      continue;
    float scale = 500 / distance;
    float size = fminf(1, favoriteRingFrontDistance / distance);
    if (size > .9995f)
      size = 1;
    float x = 320 + point.x * scale;
    float y = cubeSY(240 - point.y * scale);
    float width = ROCKET_RING_COVER_WIDTH * size, height = ROCKET_RING_COVER_HEIGHT * size;
    float left = x - width * .5f, top = y - height * .5f;
    if (size == 1) {
      left = roundf(left);
      top = 2 * roundf(top * .5f); // Align both interlaced fields to the same cover rows.
    }
    float right = left + width, bottom = top + height;
    int alpha = (int)(128 * opacity * slot.alpha);
    GSTEXTURE *cover = &favoriteTextures[index];
    int favorite = favoriteRing.covers[index].favorite;
    if (favoriteTextureOwners[index] != favorite) {
      cover->Mem = (u32 *)rocketGamesFavoritePixels(favorite);
      if (cover->Mem) {
        const RocketRingFavorite *entry = rocketGamesFavorite(favorite);
        cover->Width = entry->coverWidth;
        cover->Height = entry->coverHeight;
        cover->TBW = (cover->Width + 63) / 64;
      }
      favoriteTextureOwners[index] = favorite;
    }
    if (cover->Mem) {
      int shade = (int)(128 * slot.shade);
      float inset = cover->Width == ROCKET_RING_COVER_WIDTH ? 0 : .5f;
      rocketSpriteTexture(gsGlobal, cover, left, top, inset, inset, right, bottom,
                          cover->Width-inset, cover->Height-inset, 4,
                          GS_SETREG_RGBA(shade,shade,shade,alpha));
    } else {
      rocketSprite(gsGlobal, left, top, right, bottom, 4, GS_SETREG_RGBA(18,38,68,alpha));
    }
  }
}

static void favoriteRingCenteredText(int y, const char *label, u64 color) {
  int width = textWidth(label);
  if (width > 520)
    width = 520;
  textDraw((640-width)/2, y, (640+width)/2, label, color);
}

static void drawFavoriteRingBracket(float x, float centerY, int side, float fade) {
  u64 color = GS_SETREG_RGBA(128,206,255,(int)(100*fade));
  float halfHeight = cubeSY(12);
  float top = centerY - halfHeight, bottom = centerY + halfHeight;
  float end = x + side * 8;
  rocketSprite(gsGlobal,x-1,top,x+1,bottom,6,color);
  rocketSprite(gsGlobal,fminf(x,end),top,fmaxf(x,end),top+cubeSY(3),6,color);
  rocketSprite(gsGlobal,fminf(x,end),bottom-cubeSY(3),fmaxf(x,end),bottom,6,color);
}

static void drawFavoritesRing(float fade) {
  float opacity = fade * favoriteRingUnit(favoriteRing.entry.age / 1000);
  drawFavoriteRingTrack(opacity);
  drawFavoriteRingCovers(opacity);

  const RocketRingFavorite *favorite = rocketGamesFavorite(favoriteRing.selected);
  u64 titleColor = GS_SETREG_RGBA(225,232,240,(int)(128*fade));
  int titleY = (int)cubeSY(330);
  if (favorite) {
    float age = favoriteRing.descriptionAge;
    float tint = fade * favoriteRingTitleAlpha(age);
    float halfWidth = fminf(278,fmaxf(70,textWidth(favorite->title)*.5f+15));
    if (age >= 0) {
      // Native text starts at the line's top. Center the brackets on that line.
      float bracketY = titleY + getFontLineHeight() * .5f;
      drawFavoriteRingBracket(320-halfWidth,bracketY,1,fade);
      drawFavoriteRingBracket(320+halfWidth*favoriteRingRightBracket(age),bracketY,-1,fade);
    }
    if (tint > 0)
      favoriteRingCenteredText(titleY, favorite->title, GS_SETREG_RGBA(225,232,240,(int)(128*tint)));
    char position[28];
    snprintf(position,sizeof(position),"%d / %d",favoriteRing.selected+1,favoriteRing.total);
    favoriteRingCenteredText(titleY+getFontLineHeight(),position,titleColor);
  } else {
    favoriteRingCenteredText(titleY,"Add favorites in LUNA",titleColor);
  }

}

static void stepMainMenuScroll(int selected, int count, int visible, float elapsed, int pageChanged) {
  int first = mainScroll.firstRow;
  if (first > count - visible)
    first = count - visible;
  // LUNA keeps the current window until selection crosses one of its edges.
  if (selected < first)
    first = selected;
  else if (selected >= first + visible)
    first = selected - visible + 1;

  if (pageChanged || count != mainScroll.count || visible != mainScroll.visible) {
    mainScroll.offsetFrom = first;
    mainScroll.focusFrom = selected;
    mainScroll.moveAge = MAIN_MENU_MOVE_MS;
  } else if (selected != mainScroll.selected) {
    mainScroll.offsetFrom = mainScroll.offset;
    mainScroll.focusFrom = mainScroll.focus;
    mainScroll.moveAge = 0;
  }
  mainScroll.count = count;
  mainScroll.visible = visible;
  mainScroll.selected = selected;
  mainScroll.firstRow = first;
  mainScroll.moveAge = fminf(MAIN_MENU_MOVE_MS, mainScroll.moveAge + elapsed);
  float progress = mainScroll.moveAge / MAIN_MENU_MOVE_MS;
  mainScroll.offset = mainScroll.offsetFrom + (first - mainScroll.offsetFrom) * progress;
  mainScroll.focus = mainScroll.focusFrom + (selected - mainScroll.focusFrom) * progress;
}

static float mainRowVisibility(float slot, int visible) {
  return cubeClamp(fminf(slot + 1, visible - slot));
}

int rocketCubeMenuDraw(int selected,int count,int alpha,int popup,RocketCubeLabel label,
                         RocketCubeMenuPage page,int lunaStars) {
  if(!rocketCubeMenuReady() || !nativeUI.drawText)return 0;
  if (page == ROCKET_CUBE_MENU_GAMES_EXIT) {
    if (!favoriteRingStepExit(&favoriteRing))
      return 0;
    page = ROCKET_CUBE_MENU_GAMES;
  } else if (page == ROCKET_CUBE_MENU_GAMES) {
    favoriteRingStep(&favoriteRing);
  }
  nativeJobCount=0;
  memset(&nativeGs,0,sizeof(nativeGs));memset(&nativeTest,0,sizeof(nativeTest));memset(&nativeClamp,0,sizeof(nativeClamp));
  nativeGs.Width=640;nativeGs.Height=rocketFramebufferHeight<=300?rocketFramebufferHeight*2:rocketFramebufferHeight;
  nativeGs.OffsetX=nativeGs.OffsetY=2048*16;
  nativeGs.Mode=nativeGs.Height==512?GS_MODE_PAL:GS_MODE_NTSC;
  nativeGs.Interlace=GS_INTERLACED;nativeGs.PrimContext=1;nativeGs.PSM=(nativeFrame>>24)&63;
  nativeGs.ScreenBuffer[0]=(nativeFrame&511)*8192;nativeGs.Test=&nativeTest;nativeGs.Clamp=&nativeClamp;
  nativeGs.PrimAlphaEnable=GS_SETTING_ON;nativeTest.ZTE=1;nativeTest.ZTST=1;
  cubeRenderTarget=-1;frameSerial++;
  int gamesPage = page == ROCKET_CUBE_MENU_GAMES;
  int items = gamesPage ? ROCKET_FAVORITE_SLOTS : CUBE_COUNT;
  float fps=nativeGs.Mode==GS_MODE_PAL?50:60;
  float elapsed = 1000.0f / fps;
  clockMs=(uint32_t)(frameSerial*(1000.0f/fps));
  if(!initialized) {
    favoriteRingFrontDistance = 600 - favoriteRingFrontDepth();
    nextVram=ROCKET_CUBE_MATERIAL_VRAM;memset(residency,0,sizeof(residency));
    coverTexture=(GSTEXTURE){0};coverTexture.Width=ROCKET_QUICK_PLAY_WIDTH;coverTexture.Height=ROCKET_QUICK_PLAY_HEIGHT;
    coverTexture.PSM=GS_PSM_CT32;coverTexture.Mem=rocketCubeMenuCoverPixels();
    coverTexture.Filter=GS_FILTER_LINEAR;coverTexture.Vram=ROCKET_CUBE_COVER_VRAM;coverTexture.TBW=ROCKET_QUICK_PLAY_TBW;
    for (int i = 0; i < ROCKET_FAVORITE_SLOTS; i++) {
      int surface = i / ROCKET_RING_COVERS_PER_WORK_SURFACE;
      int surfaceSlot = i % ROCKET_RING_COVERS_PER_WORK_SURFACE;
      u32 coverBase = surface < 2 ? ROCKET_CUBE_WORK_VRAM + surface * ROCKET_CUBE_WORK_BYTES +
                                   ROCKET_RING_CUBE_WORK_BYTES : ROCKET_CUBE_COVER_VRAM;
      favoriteTextures[i] = (GSTEXTURE){
        .PSM = GS_PSM_CT32, .Filter = GS_FILTER_LINEAR,
        .Vram = coverBase + surfaceSlot * ROCKET_RING_COVER_VRAM_BYTES,
      };
    }
    cubeIcePixels=(u32 (*)[ROCKET_CUBE_MATERIAL_PIXELS])assetCache;
    cubeInit(&menu,clockMs,selected%items,fps);menu.itemCount=items;
    cubeMaterialInit();initialized=1;
  }
  menu.itemCount=items;
  if(menu.selected!=selected%items)cubeMove(&menu,selected%items-menu.selected);
  cubeStep(&menu,clockMs);
  int top = (int)cubeSY(167), step = getFontLineHeight();
  int first = 0, past = items, visible = 0;
  if (!gamesPage) {
    visible = ((int)cubeSY(374) - top) / step;
    if (visible < 1) visible = 1;
    if (visible > CUBE_COUNT - 1) visible = CUBE_COUNT - 1;
    if (visible > count) visible = count;
    stepMainMenuScroll(selected, count, visible, elapsed, page != previousPage);
    first = (int)mainScroll.offset;
    // Allow an extra row while the old and new edge rows pass each other.
    past = (int)ceilf(mainScroll.offset) + visible;
    if (past > count) past = count;
  }
  if (page != previousPage || popup)
    memset(starReflection, 0, sizeof(starReflection));
  previousPage = page;
  const RocketQuickPlay *record=rocketQuickPlayRecord();
  unsigned coverFlags=ROCKET_QUICK_PLAY_GAME|ROCKET_QUICK_PLAY_COVER;
  int showCover = quickPlaySelected && !popup && (record->flags & coverFlags) == coverFlags;
  float change = elapsed / 240;
  quickPlayBlend = showCover ? fminf(1, quickPlayBlend + change) : fmaxf(0, quickPlayBlend - change);
  float card=cubeSmooth(quickPlayBlend);
  emit(GS_XYOFFSET_2,GS_SETREG_XYOFFSET(nativeGs.OffsetX,nativeGs.OffsetY));
  cubeTarget(-1);rocketAlpha(gsGlobal,GS_SETREG_ALPHA(0,1,0,1,0),0);
  float fade=cubeClamp(alpha/128.0f);
  int starsVisible = lunaStars && fade > 0;
  /* Layer the stars over the native orbs before the glass samples the framebuffer. */
  if (starsVisible)
    drawLunaStars(clockMs, fade);
  if(!popup) {
    CubeGlass cubes[CUBE_COUNT];int order[CUBE_COUNT];CubeVec camera={0,0,0};
    float scene[CUBE_COUNT][3];
    // Keep the scrolling cubes visible beside the Quick Play cover.
    static const float quickPlayAnchorX[CUBE_COUNT] = {424,365,420,365,422,400,350};
    static const float favoriteAnchors[ROCKET_FAVORITE_SLOTS][2] = {
      {95,115}, {228,62}, {495,83}, {556,167}, {82,293}, {524,326},
    };
    int sceneCount = past - first;
    for (int i = 0; i < sceneCount; i++) {
      int row = first + i;
      int path = row % CUBE_COUNT;
      float opacity = fade * (1 - .3f * card);
      cubeSceneScale=1;cubeSceneOffsetX=cubeSceneOffsetY=0;
      CubePoint center=cubeProject(cubePosition(path,menu.phase[path]),camera);
      if (gamesPage) {
        scene[i][0] = .34f;
        scene[i][1] = favoriteAnchors[i][0] - .34f*center.x;
        scene[i][2] = favoriteAnchors[i][1] - .34f*center.y;
        opacity *= .58f;
      } else {
        float slot = row - mainScroll.offset;
        float centerY = (top + (slot + .5f) * step) * (480.0f / gsGlobal->Height);
        scene[i][0] = 1 - .55f * card;
        scene[i][1] = card * (quickPlayAnchorX[path] - .45f * center.x);
        scene[i][2] = centerY - scene[i][0] * center.y;
        opacity *= mainRowVisibility(slot, visible);
      }
      cubeSceneScale=scene[i][0];cubeSceneOffsetX=scene[i][1];cubeSceneOffsetY=scene[i][2];
      cubeGlassBuild(&cubes[i],path,&menu,camera,opacity);order[i]=i;
      float light = starsVisible && cubes[i].fade > 0 ? lunaStarLightAt(&cubes[i]) : 0;
      /* Ease the response across frames as the stars and cubes pass each other. */
      starReflection[path] += (light - starReflection[path]) * (elapsed / 220);
      cubes[i].starLight = starReflection[path];
    }
    for(int i=1;i<sceneCount;i++){int index=order[i],j=i;while(j>0&&cubes[order[j-1]].depth<cubes[index].depth){order[j]=order[j-1];j--;}order[j]=index;}
    int workWidth = gamesPage ? ROCKET_RING_CUBE_WORK_WIDTH : ROCKET_CUBE_WORK_WIDTH;
    int workHeight = gamesPage ? ROCKET_RING_CUBE_WORK_HEIGHT : ROCKET_CUBE_WORK_HEIGHT;
    for(int i=0;i<sceneCount;i++) {
      int n=order[i];cubeSceneScale=scene[n][0];cubeSceneOffsetX=scene[n][1];cubeSceneOffsetY=scene[n][2];
      cubeGlassDraw(&cubes[n],camera,workWidth,workHeight);
    }
    cubeSceneScale=1;cubeSceneOffsetX=cubeSceneOffsetY=0;
    cubeRestoreGlassState();
    if (!gamesPage && card > .001f)
      drawQuickPlayCase(fade * card);
    int headerY = (int)cubeSY(20);
    u64 headerColor = GS_SETREG_RGBA(185,210,235,(int)(128*fade));
    textDraw(32,headerY,444,gamesPage?"Favorites":"ROCKET",headerColor);
    if (gamesPage) {
      drawFavoritesRing(fade);
    } else {
      int left=32,right=444;
      int textRight=left+textWidth(label(selected));if(textRight>right)textRight=right;
      int focusY = top + (int)roundf(step * (mainScroll.focus - mainScroll.offset));
      drawPSBBNFocusGlow(left,focusY,right+12,textRight);
      for (int i = first; i < past; i++) {
        float slot = i - mainScroll.offset;
        int current=i==selected;
        int y = top + (int)roundf(step * slot);
        int opacity = (int)(128 * fade * mainRowVisibility(slot, visible) * (current ? 1 : .65f));
        if (opacity > 0)
          textDraw(left,y,right,label(i),GS_SETREG_RGBA(current?240:188,current?250:188,current?255:188,opacity));
      }
    }
  }
  flushAll();sendPacket(drawEnv,envSize);
  for(int i=0;i<nativeJobCount;i++)
    nativeUI.drawText(nativeJobs[i].x,nativeJobs[i].y,nativeJobs[i].text,nativeJobs[i].color);
  return 1;
}
