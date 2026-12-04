#include <fcntl.h>
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#include <iopcontrol.h>
#include <iopheap.h>
#include <kernel.h>
#include <loadfile.h>
#include <ps2sdkapi.h>
#include <sbv_patches.h>
#include <sifrpc.h>

#define DELAY_ATTEMPTS 20

#define IRX_DEFINE(mod)                                                       \
  extern unsigned char mod##_irx[] __attribute__((aligned(16)));              \
  extern uint32_t size_##mod##_irx

#define IRX_LOAD(mod, arg_len, arg_string)                                    \
  ret = SifExecModuleBuffer(mod##_irx, size_##mod##_irx, arg_len, arg_string, \
                            &iopret);                                          \
  if (ret < 0 || iopret == 1)                                                 \
    return -1;

IRX_DEFINE(iomanX);
IRX_DEFINE(fileXio);
IRX_DEFINE(ps2dev9);
IRX_DEFINE(ps2atad);
IRX_DEFINE(ps2hdd_osd);

int initModules(void) {
  int ret;
  int iopret;

  sceSifInitRpc(0);
  while (!SifIopReset("", 0)) {
  }
  while (!SifIopSync()) {
  }
  sceSifInitRpc(0);
  sbv_patch_enable_lmb();
  sbv_patch_disable_prefix_check();

  IRX_LOAD(iomanX, 0, NULL);
  IRX_LOAD(fileXio, 0, NULL);
  IRX_LOAD(ps2dev9, 0, NULL);
  IRX_LOAD(ps2atad, 0, NULL);
  IRX_LOAD(ps2hdd_osd, 0, NULL);

  fileXioInit();
  for (int attempt = 0; attempt < DELAY_ATTEMPTS; attempt++) {
    ret = fileXioDopen("hdd0:");
    if (ret >= 0) {
      fileXioDclose(ret);
      return 0;
    }
    ret = 0x01000000;
    while (ret--)
      asm("nop\nnop\nnop\nnop");
  }
  return -1;
}
