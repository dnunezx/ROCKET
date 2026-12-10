#include "quick_play.h"
#include <string.h>
#define NEWLIB_PORT_AWARE
#include <fileio.h>
static RocketQuickPlay record;
/* The 200-row cover is reduced to about 93/107 framebuffer rows by the
 * native interlaced menu. Bilinear sampling alone cannot remove fine
 * horizontal detail before that reduction. Apply a vertical [1 4 6 4 1]/16
 * low-pass once, after validation, keeping horizontal detail and the saved
 * record intact. A rolling column preserves original samples in place. */
static void filterCoverForInterlace(uint8_t *pixels) {
  const unsigned stride=ROCKET_QUICK_PLAY_WIDTH*4;
  for(unsigned x=0;x<stride;x++) {
    unsigned a=pixels[x],b=a,c=a,d=pixels[stride+x],e=pixels[2*stride+x];
    for(unsigned y=0;y<ROCKET_QUICK_PLAY_HEIGHT;y++) {
      pixels[y*stride+x]=(a+4*b+6*c+4*d+e+8)/16;
      if(y+1==ROCKET_QUICK_PLAY_HEIGHT)break;
      a=b;b=c;c=d;d=e;
      unsigned next=y+3;
      if(next>=ROCKET_QUICK_PLAY_HEIGHT)next=ROCKET_QUICK_PLAY_HEIGHT-1;
      e=pixels[next*stride+x];
    }
  }
}
static int commit(const RocketQuickPlay *candidate,void *pixels) {
  if(candidate->payloadBytes && rocketQuickPlayHash(pixels,candidate->payloadBytes)!=candidate->coverHash)return -1;
  if(candidate->payloadBytes)filterCoverForInterlace(pixels);
  for(uint32_t i=3;i<candidate->payloadBytes;i+=4) ((uint8_t *)pixels)[i]=((uint8_t *)pixels)[i]*128u/255u;
  record=*candidate;return 0;
}
static int readAll(int fd,void *data,int size) {
  char *p=data;
  while(size) {int n=fioRead(fd,p,size);if(n<=0)return -1;p+=n;size-=n;}
  return 0;
}
int rocketQuickPlayStage(const char *path,void *pixels,uint32_t capacity) {
  RocketQuickPlay candidate;int result=-1;
  memset(&record,0,sizeof(record));
  if(!pixels||capacity<ROCKET_QUICK_PLAY_PIXELS)return -1;
  memset(pixels,0,ROCKET_QUICK_PLAY_PIXELS);
  int fd=fioOpen(path,FIO_O_RDONLY);if(fd<0)return -1;
  int size=fioLseek(fd,0,FIO_SEEK_END);fioLseek(fd,0,FIO_SEEK_SET);
  if(readAll(fd,&candidate,sizeof(candidate))||!rocketQuickPlayValid(&candidate)||
     size!=(int)(sizeof(candidate)+candidate.payloadBytes))goto done;
  if(candidate.payloadBytes && readAll(fd,pixels,candidate.payloadBytes))goto done;
  result=commit(&candidate,pixels);
done:
  fioClose(fd);return result;
}
const RocketQuickPlay *rocketQuickPlayRecord(void) {return &record;}
int rocketQuickPlayCanLaunch(void) {
  return (record.flags&(ROCKET_QUICK_PLAY_GAME|ROCKET_QUICK_PLAY_SAMPLE_RECORD))==ROCKET_QUICK_PLAY_GAME;
}
