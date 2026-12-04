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
static int quickPlaySelected;
static float quickPlayBlend;
static struct { GSTEXTURE *texture; uint32_t frame; } residency[12];
static int cubeRenderTarget;
static RocketCubeNativeUI nativeUI;
#define NATIVE_UI_JOBS 24
static struct {
  int x,y,icon;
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
static int initialized;
static int labelSelected = -1;
static float labelRow, labelRowFrom, labelMoveAge;
#include "luna_cube_glass.inc"
#include "luna_disc_wave.inc"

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
  if(ui && ui->measureText && ui->drawText && ui->drawIcon && ui->lineHeight>=8 && ui->lineHeight<=32)
    nativeUI=*ui;
}

static void queueNativeUI(int x,int y,int icon,const char *text,u64 color) {
  if(nativeJobCount==NATIVE_UI_JOBS)return;
  nativeJobs[nativeJobCount].x=x;
  nativeJobs[nativeJobCount].y=rocketCubeMenuTextY(y);
  nativeJobs[nativeJobCount].icon=icon;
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
  queueNativeUI(x,y,-1,fitted,color);
}
static void prompt(int x,int top,int nativeIcon,const char *label,float opacity) {
  u64 color=GS_SETREG_RGBA(225,232,240,(int)(128*opacity));
  queueNativeUI(x,top,nativeIcon,NULL,color);
  textDraw(x+28,top,gsGlobal->Width-32,label,color);
}

static void drawQuickPlayCase(float opacity) {
  const RocketQuickPlay *record=rocketQuickPlayRecord();
  if(!(record->flags&ROCKET_QUICK_PLAY_COVER))return;
  rocketAlpha(gsGlobal,GS_SETREG_ALPHA(0,1,0,1,0),0);
  /* Align to complete scanline pairs: one row in a field-height buffer,
   * two rows in a full-height buffer. Draw only the artwork, softening its
   * top/bottom edges without adding an outline or surrounding shadow. */
  float x=468,w=140,y=2*floorf(cubeSY(105)/2+.5f);
  float bottom=2*floorf(cubeSY(305)/2+.5f),h=bottom-y;
  u64 color=GS_SETREG_RGBA(128,128,128,(int)(128*opacity));
  u64 edge=GS_SETREG_RGBA(128,128,128,(int)(64*opacity));
  float v=200*2/h;
  rocketSpriteTexture(gsGlobal,&coverTexture,x,y,0,0,x+w,y+2,140,v,6,edge);
  rocketSpriteTexture(gsGlobal,&coverTexture,x,y+2,0,v,x+w,bottom-2,140,200-v,6,color);
  rocketSpriteTexture(gsGlobal,&coverTexture,x,bottom-2,0,200-v,x+w,bottom,140,200,6,edge);
}

void rocketCubeMenuDraw(int selected,int count,int alpha,int popup,RocketCubeLabel label,
                         int confirmIcon,int versionIcon,int menuAvailable) {
  if(!rocketCubeMenuReady() || !nativeUI.drawText)return;
  nativeJobCount=0;
  memset(&nativeGs,0,sizeof(nativeGs));memset(&nativeTest,0,sizeof(nativeTest));memset(&nativeClamp,0,sizeof(nativeClamp));
  nativeGs.Width=640;nativeGs.Height=rocketFramebufferHeight<=300?rocketFramebufferHeight*2:rocketFramebufferHeight;
  nativeGs.OffsetX=nativeGs.OffsetY=2048*16;
  nativeGs.Mode=nativeGs.Height==512?GS_MODE_PAL:GS_MODE_NTSC;
  nativeGs.Interlace=GS_INTERLACED;nativeGs.PrimContext=1;nativeGs.PSM=(nativeFrame>>24)&63;
  nativeGs.ScreenBuffer[0]=(nativeFrame&511)*8192;nativeGs.Test=&nativeTest;nativeGs.Clamp=&nativeClamp;
  nativeGs.PrimAlphaEnable=GS_SETTING_ON;nativeTest.ZTE=1;nativeTest.ZTST=1;
  cubeRenderTarget=-1;frameSerial++;
  int items=count<CUBE_COUNT?count:CUBE_COUNT;if(items<1)items=1;
  float fps=nativeGs.Mode==GS_MODE_PAL?50:60;
  clockMs=(uint32_t)(frameSerial*(1000.0f/fps));
  if(!initialized) {
    nextVram=ROCKET_CUBE_MATERIAL_VRAM;memset(residency,0,sizeof(residency));
    coverTexture=(GSTEXTURE){0};coverTexture.Width=140;coverTexture.Height=200;
    coverTexture.PSM=GS_PSM_CT32;coverTexture.Mem=rocketCubeMenuCoverPixels();
    coverTexture.Filter=GS_FILTER_LINEAR;coverTexture.Vram=ROCKET_CUBE_COVER_VRAM;coverTexture.TBW=3;
    cubeIcePixels=(u32 (*)[ROCKET_CUBE_MATERIAL_PIXELS])assetCache;
    cubeInit(&menu,clockMs,selected%items,fps);menu.itemCount=items;
    cubeMaterialInit();initialized=1;
  }
  menu.itemCount=items;
  if(menu.selected!=selected%items)cubeMove(&menu,selected%items-menu.selected);
  cubeStep(&menu,clockMs);
  if(labelSelected<0)labelRow=selected;
  if(labelSelected!=selected){labelRowFrom=labelRow;labelMoveAge=0;labelSelected=selected;}
  labelMoveAge=fminf(150,labelMoveAge+1000/fps);
  labelRow=labelRowFrom+(selected-labelRowFrom)*cubeClamp(labelMoveAge/150);
  const RocketQuickPlay *record=rocketQuickPlayRecord();
  unsigned coverFlags=ROCKET_QUICK_PLAY_GAME|ROCKET_QUICK_PLAY_COVER;
  float target=quickPlaySelected&&!popup&&(record->flags&coverFlags)==coverFlags?1:0;
  float change=1000/fps/240;
  quickPlayBlend=target?fminf(1,quickPlayBlend+change):fmaxf(0,quickPlayBlend-change);
  float card=cubeSmooth(quickPlayBlend);
  emit(GS_XYOFFSET_2,GS_SETREG_XYOFFSET(nativeGs.OffsetX,nativeGs.OffsetY));
  cubeTarget(-1);rocketAlpha(gsGlobal,GS_SETREG_ALPHA(0,1,0,1,0),0);
  /* OSDSYS has already drawn its native animated background. Preserve it;
   * the glass passes sample that framebuffer for their refraction. */
  float fade=cubeClamp(alpha/128.0f);
  if(!popup) {
    CubeGlass cubes[CUBE_COUNT];int order[CUBE_COUNT];CubeVec camera={0,0,0};
    float scene[CUBE_COUNT][3];
    static const float anchors[CUBE_COUNT][2]={{594,86},{365,100},{590,270},{365,310},{585,360},{400,380},{350,235}};
    for(int i=0;i<items;i++) {
      cubeSceneScale=1;cubeSceneOffsetX=cubeSceneOffsetY=0;
      CubePoint center=cubeProject(cubePosition(i,menu.phase[i]),camera);
      scene[i][0]=1-.55f*card;
      scene[i][1]=card*(anchors[i][0]-.45f*center.x);
      scene[i][2]=card*(anchors[i][1]-.45f*center.y);
      cubeSceneScale=scene[i][0];cubeSceneOffsetX=scene[i][1];cubeSceneOffsetY=scene[i][2];
      cubeGlassBuild(&cubes[i],i,&menu,camera,fade*(1-.3f*card));order[i]=i;
    }
    for(int i=1;i<items;i++){int index=order[i],j=i;while(j>0&&cubes[order[j-1]].depth<cubes[index].depth){order[j]=order[j-1];j--;}order[j]=index;}
    for(int i=0;i<items;i++) {
      int n=order[i];cubeSceneScale=scene[n][0];cubeSceneOffsetX=scene[n][1];cubeSceneOffsetY=scene[n][2];
      cubeGlassDraw(&cubes[n],camera);
    }
    cubeSceneScale=1;cubeSceneOffsetX=cubeSceneOffsetY=0;
    cubeRestoreGlassState();
    if(card>.001f)drawQuickPlayCase(fade*card);
    textDraw(32,(int)cubeSY(20),444,"ROCKET",GS_SETREG_RGBA(185,210,235,(int)(128*fade)));
    int top=(int)cubeSY(167),step=getFontLineHeight();
    int bottom=(int)cubeSY(374);
    int visible=(bottom-top)/step;if(visible<1)visible=1;
    if(visible>6)visible=6;
    int first=selected>=visible?selected-visible+1:0;
    int left=32,right=444;
    int textRight=left+textWidth(label(selected));if(textRight>right)textRight=right;
    drawPSBBNFocusGlow(left,top+(int)(step*fmaxf(0,fminf(visible-1,labelRow-first))),right+12,textRight);
    for(int i=first;i<count&&i<first+visible;i++) {
      int current=i==selected;
      textDraw(left,top+(i-first)*step,right,label(i),GS_SETREG_RGBA(current?240:188,current?250:188,current?255:188,
        (int)(128*fade*(current?1:.65f))));
    }
    int y=gsGlobal->Height-getFontLineHeight()-12;
    const char *action=quickPlaySelected?(rocketQuickPlayCanLaunch()?"Play":"Open LUNA"):"Open";
    prompt(quickPlaySelected?100:140,y,confirmIcon,action,fade);
    if(menuAvailable)prompt(315,y,1,"Menu",fade);
    prompt(475,y,versionIcon,"Version",fade);
  }
  flushAll();sendPacket(drawEnv,envSize);
  for(int i=0;i<nativeJobCount;i++) {
    if(nativeJobs[i].icon>=0)
      nativeUI.drawIcon(nativeJobs[i].icon,nativeJobs[i].x,nativeJobs[i].y,(nativeJobs[i].color>>24)&255);
    else
      nativeUI.drawText(nativeJobs[i].x,nativeJobs[i].y,nativeJobs[i].text,nativeJobs[i].color);
  }
}
