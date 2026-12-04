#define NEWLIB_PORT_AWARE

#include "init.h"
#include "sha256.h"

#include <debug.h>
#include <errno.h>
#include <fileXio_rpc.h>
#include <hdd-ioctl.h>
#include <io_common.h>
#include <kernel.h>
#include <libcdvd-common.h>
#include <ps2sdkapi.h>
#include <sifrpc.h>
#include <stdint.h>
#include <string.h>

DISABLE_PATCHED_FUNCTIONS();
DISABLE_EXTRA_TIMERS_FUNCTIONS();
PS2_DISABLE_AUTOSTART_PTHREAD();

#define CONFIG_RETRIES 120
#define CONFIG_BLOCK_SIZE 15
#define STABLE_READ_RETRIES 3
#define HDD_MBR_SKIP_FLAG 0x01

#define SECTOR_SIZE 512u
#define TRANSFER_SECTORS 2u
#define TRANSFER_BYTES (SECTOR_SIZE * TRANSFER_SECTORS)
#define APA_HEADER_SIZE 1024u
#define APA_MAGIC_OFFSET 0x004u
#define APA_ID_OFFSET 0x010u
#define APA_MBR_MAGIC_OFFSET 0x100u
#define APA_OSD_START_OFFSET 0x130u
#define APA_OSD_SIZE_OFFSET 0x134u
#define APA_JAIL_MAGIC_OFFSET 0x0e0u
#define PC_MBR_SIGNATURE_OFFSET 0x1feu

/* Exact signed OSDMenu v1.3.0 payload embedded by the installer being undone. */
#define EXPECTED_PAYLOAD_BYTES 391960u
#define EXPECTED_PAYLOAD_SECTORS 766u
#define PAYLOAD_FULL_SECTORS 765u
#define PAYLOAD_LAST_BYTES 280u
#define PAYLOAD_SECTOR_OFFSET 0x2000u

static const unsigned char expected_payload_sha256[32] = {
    0x33, 0xd5, 0xa8, 0x80, 0x30, 0xeb, 0xcc, 0x59,
    0x46, 0xed, 0xfc, 0x1a, 0x85, 0x00, 0xfb, 0xdb,
    0x7c, 0x22, 0xae, 0xba, 0x04, 0x1f, 0x45, 0x4e,
    0xed, 0x1f, 0xb6, 0x90, 0xb1, 0x0a, 0xc1, 0x68,
};

typedef struct {
  u32 lba;
  u32 size;
} raw_read_request_t;

typedef struct {
  u32 lba;
  u32 size;
  unsigned char data[TRANSFER_BYTES];
} raw_write_packet_t;

static unsigned char header_before[APA_HEADER_SIZE] __attribute__((aligned(64)));
static unsigned char header_after[APA_HEADER_SIZE] __attribute__((aligned(64)));
static unsigned char header_scratch[APA_HEADER_SIZE] __attribute__((aligned(64)));
static unsigned char read_buffer[TRANSFER_BYTES] __attribute__((aligned(64)));
static unsigned char final_tail[SECTOR_SIZE - PAYLOAD_LAST_BYTES];
static raw_write_packet_t write_packet __attribute__((aligned(64)));
static int hdd_initialized;
static int cdvd_initialized;

static uint32_t read_le32(const unsigned char *source) {
  return (uint32_t)source[0] | ((uint32_t)source[1] << 8) |
         ((uint32_t)source[2] << 16) | ((uint32_t)source[3] << 24);
}

static uint32_t apa_checksum(const unsigned char *header) {
  uint32_t sum = 0;
  for (unsigned int i = 1; i < 256; i++)
    sum += read_le32(header + i * 4);
  return sum;
}

static int is_supported_apa_master(const unsigned char *header) {
  static const unsigned char apa_magic[4] = {0x41, 0x50, 0x41, 0x00};
  static const char mbr_id[] = "__mbr";
  static const char sce_magic[] = "Sony Computer Entertainment Inc.";
  static const unsigned char apa_jail_magic[8] = {
      0x41, 0x50, 0x41, 0x4a, 0x2d, 0x41, 0x32, 0x00};

  int has_pc_mbr_signature = header[PC_MBR_SIGNATURE_OFFSET] == 0x55 &&
                             header[PC_MBR_SIGNATURE_OFFSET + 1] == 0xaa;

  return memcmp(header + APA_MAGIC_OFFSET, apa_magic, sizeof(apa_magic)) == 0 &&
         memcmp(header + APA_ID_OFFSET, mbr_id, sizeof(mbr_id) - 1) == 0 &&
         memcmp(header + APA_MBR_MAGIC_OFFSET, sce_magic,
                sizeof(sce_magic) - 1) == 0 &&
         read_le32(header) == apa_checksum(header) &&
         (!has_pc_mbr_signature ||
          memcmp(header + APA_JAIL_MAGIC_OFFSET, apa_jail_magic,
                 sizeof(apa_jail_magic)) == 0);
}

static int headers_match_except_pointer(const unsigned char *before,
                                        const unsigned char *after) {
  const unsigned int mutable_end = APA_OSD_SIZE_OFFSET + 4;
  return memcmp(before + 4, after + 4, APA_OSD_START_OFFSET - 4) == 0 &&
         memcmp(before + mutable_end, after + mutable_end,
                APA_HEADER_SIZE - mutable_end) == 0;
}

static int read_raw(u32 lba, u32 sectors, unsigned char *destination) {
  raw_read_request_t request = {.lba = lba, .size = sectors};
  memset(destination, 0, sectors * SECTOR_SIZE);
  return fileXioDevctl("hdd0:", HDIOC_READSECTOR, &request, sizeof(request),
                       destination, sectors * SECTOR_SIZE);
}

static int write_raw(u32 lba, u32 sectors, const unsigned char *source) {
  write_packet.lba = lba;
  write_packet.size = sectors;
  memcpy(write_packet.data, source, sectors * SECTOR_SIZE);
  return fileXioDevctl("hdd0:", HDIOC_WRITESECTOR, &write_packet,
                       sizeof(write_packet.lba) + sizeof(write_packet.size) +
                           sectors * SECTOR_SIZE,
                       NULL, 0);
}

static int flush_hdd(void) {
  return fileXioDevctl("hdd0:", HDIOC_FLUSH, NULL, 0, NULL, 0);
}

static int read_stable_header(unsigned char *destination) {
  if (read_raw(0, 2, destination) < 0 ||
      read_raw(0, 2, header_scratch) < 0)
    return -EIO;
  return memcmp(destination, header_scratch, APA_HEADER_SIZE) == 0 ? 0 : -EIO;
}

static int inspect_payload(u32 start_sector, unsigned char digest[32],
                           int *all_zero) {
  sha256_context_t context;
  unsigned int remaining = EXPECTED_PAYLOAD_BYTES;
  u32 sector_offset = 0;

  *all_zero = 1;
  sha256_init(&context);
  while (remaining != 0) {
    u32 sectors = EXPECTED_PAYLOAD_SECTORS - sector_offset;
    if (sectors > TRANSFER_SECTORS)
      sectors = TRANSFER_SECTORS;
    if (read_raw(start_sector + sector_offset, sectors, read_buffer) < 0)
      return -EIO;

    unsigned int bytes = sectors * SECTOR_SIZE;
    if (bytes > remaining)
      bytes = remaining;
    sha256_update(&context, read_buffer, bytes);
    for (unsigned int i = 0; i < bytes; i++) {
      if (read_buffer[i] != 0) {
        *all_zero = 0;
        break;
      }
    }
    remaining -= bytes;
    sector_offset += sectors;
  }
  sha256_final(&context, digest);
  return 0;
}

static int clear_and_verify_pointer(void) {
  hddSetOsdMBR_t pointer = {.start = 0, .size = 0};
  int result = fileXioDevctl("hdd0:", HDIOC_SETOSDMBR, &pointer,
                             sizeof(pointer), NULL, 0);
  if (result < 0 || flush_hdd() < 0)
    return -EIO;
  if (read_stable_header(header_after) < 0 ||
      !is_supported_apa_master(header_after) ||
      read_le32(header_after + APA_OSD_START_OFFSET) != 0 ||
      read_le32(header_after + APA_OSD_SIZE_OFFSET) != 0 ||
      !headers_match_except_pointer(header_before, header_after))
    return -EIO;
  return 0;
}

static int erase_and_verify_payload(u32 start_sector) {
  if (read_raw(start_sector + PAYLOAD_FULL_SECTORS, 1, read_buffer) < 0)
    return -EIO;
  memcpy(final_tail, read_buffer + PAYLOAD_LAST_BYTES, sizeof(final_tail));

  memset(read_buffer, 0, sizeof(read_buffer));
  for (u32 sector = 0; sector < PAYLOAD_FULL_SECTORS;) {
    u32 sectors = PAYLOAD_FULL_SECTORS - sector;
    if (sectors > TRANSFER_SECTORS)
      sectors = TRANSFER_SECTORS;
    if (write_raw(start_sector + sector, sectors, read_buffer) < 0)
      return -EIO;
    sector += sectors;
    if ((sector & 31u) == 0 || sector == PAYLOAD_FULL_SECTORS)
      scr_printf("\r\tErasing payload sectors: %u/%u", sector,
                 EXPECTED_PAYLOAD_SECTORS);
  }

  memset(read_buffer, 0, PAYLOAD_LAST_BYTES);
  memcpy(read_buffer + PAYLOAD_LAST_BYTES, final_tail, sizeof(final_tail));
  if (write_raw(start_sector + PAYLOAD_FULL_SECTORS, 1, read_buffer) < 0 ||
      flush_hdd() < 0)
    return -EIO;

  memset(write_packet.data, 0, sizeof(write_packet.data));
  for (u32 sector = 0; sector < PAYLOAD_FULL_SECTORS;) {
    u32 sectors = PAYLOAD_FULL_SECTORS - sector;
    if (sectors > TRANSFER_SECTORS)
      sectors = TRANSFER_SECTORS;
    if (read_raw(start_sector + sector, sectors, read_buffer) < 0 ||
        memcmp(read_buffer, write_packet.data, sectors * SECTOR_SIZE) != 0)
      return -EIO;
    sector += sectors;
  }

  if (read_raw(start_sector + PAYLOAD_FULL_SECTORS, 1, read_buffer) < 0 ||
      memcmp(read_buffer, write_packet.data, PAYLOAD_LAST_BYTES) != 0 ||
      memcmp(read_buffer + PAYLOAD_LAST_BYTES, final_tail,
             sizeof(final_tail)) != 0)
    return -EIO;
  scr_printf("\r\tErasing payload sectors: %u/%u\n",
             EXPECTED_PAYLOAD_SECTORS, EXPECTED_PAYLOAD_SECTORS);
  return 0;
}

static int open_config(int mode, u32 *status) {
  for (int attempt = 0; attempt < CONFIG_RETRIES; attempt++) {
    if (sceCdOpenConfig(0, mode, 1, status) && !(*status & 0x09))
      return 0;
  }
  return -EIO;
}

static int close_config(u32 *status) {
  for (int attempt = 0; attempt < CONFIG_RETRIES; attempt++) {
    if (sceCdCloseConfig(status) && !(*status & 0x09))
      return 0;
  }
  return -EIO;
}

static int read_config(unsigned char *buffer) {
  u32 status = 0;
  if (open_config(0, &status) < 0)
    return -EIO;
  int result = -EIO;
  for (int attempt = 0; attempt < CONFIG_RETRIES; attempt++) {
    if (sceCdReadConfig(buffer, &status) && !(status & 0x09)) {
      result = 0;
      break;
    }
  }
  if (close_config(&status) < 0)
    result = -EIO;
  return result;
}

static int write_config(const unsigned char *buffer) {
  u32 status = 0;
  if (open_config(1, &status) < 0)
    return -EIO;
  int result = -EIO;
  for (int attempt = 0; attempt < CONFIG_RETRIES; attempt++) {
    if (sceCdWriteConfig(buffer, &status) && !(status & 0x09)) {
      result = 0;
      break;
    }
  }
  if (close_config(&status) < 0)
    result = -EIO;
  return result;
}

static int read_stable_config(unsigned char *buffer) {
  unsigned char first[CONFIG_BLOCK_SIZE];
  unsigned char second[CONFIG_BLOCK_SIZE];
  for (int attempt = 0; attempt < STABLE_READ_RETRIES; attempt++) {
    if (read_config(first) < 0 || read_config(second) < 0)
      continue;
    if (memcmp(first, second, CONFIG_BLOCK_SIZE) == 0) {
      memcpy(buffer, first, CONFIG_BLOCK_SIZE);
      return 0;
    }
  }
  return -EIO;
}

static int disable_and_verify_hdd_boot(void) {
  unsigned char original[CONFIG_BLOCK_SIZE];
  unsigned char updated[CONFIG_BLOCK_SIZE];
  unsigned char verified[CONFIG_BLOCK_SIZE];

  if (!sceCdInit(SCECdINoD))
    return -EIO;
  cdvd_initialized = 1;
  if (read_stable_config(original) < 0)
    return -EIO;
  memcpy(updated, original, sizeof(updated));
  updated[0] |= HDD_MBR_SKIP_FLAG;
  if (memcmp(original, updated, sizeof(updated)) != 0 &&
      write_config(updated) < 0)
    return -EIO;
  if (read_stable_config(verified) < 0 ||
      memcmp(updated, verified, sizeof(updated)) != 0)
    return -EIO;
  return 0;
}

static void finish(int success) __attribute__((noreturn));

static void finish(int success) {
  if (cdvd_initialized)
    sceCdInit(SCECdEXIT);
  if (hdd_initialized)
    fileXioDevctl("dev9x:", DDIOC_OFF, NULL, 0, NULL, 0);
  if (success)
    scr_printf("\n\tDone. Payload, pointer, and HDD boot are disabled.\n");
  else
    scr_printf("\n\tFailed. No unverified success was reported.\n");

  int delay = 0x05000000;
  while (delay--)
    asm("nop\nnop\nnop\nnop");
  Exit(0);
  while (1)
    SleepThread();
}

int main(void) {
  iox_stat_t mbr_status;
  unsigned char first_digest[32];
  unsigned char second_digest[32];
  int first_zero;
  int second_zero;

  init_scr();
  scr_setCursor(0);
  scr_clear();
  scr_printf(".\n\n\tOSDMenu HDD bootstrap complete disabler\n\n");
  scr_printf("\tThis clears the pointer, erases the exact v1.3.0\n");
  scr_printf("\tpayload, and disables HDD MBR boot in NVRAM.\n\n");

  if (initModules() < 0) {
    scr_printf("\tFailed to initialize HDD modules.\n");
    finish(0);
  }
  hdd_initialized = 1;

  if (read_stable_header(header_before) < 0 ||
      !is_supported_apa_master(header_before)) {
    scr_printf("\tAPA master header is invalid or unstable.\n");
    finish(0);
  }

  memset(&mbr_status, 0, sizeof(mbr_status));
  if (fileXioGetStat("hdd0:__mbr", &mbr_status) < 0 ||
      (u32)mbr_status.size < PAYLOAD_SECTOR_OFFSET ||
      EXPECTED_PAYLOAD_SECTORS >
          (u32)mbr_status.size - PAYLOAD_SECTOR_OFFSET) {
    scr_printf("\tThe __mbr payload area is not safe for this operation.\n");
    finish(0);
  }

  u32 expected_start = (u32)mbr_status.private_5 + PAYLOAD_SECTOR_OFFSET;
  u32 current_start = read_le32(header_before + APA_OSD_START_OFFSET);
  u32 current_size = read_le32(header_before + APA_OSD_SIZE_OFFSET);
  if ((current_start == 0) != (current_size == 0) ||
      (current_start != 0 &&
       (current_start != expected_start ||
        current_size != EXPECTED_PAYLOAD_SECTORS))) {
    scr_printf("\tThe active pointer is not the expected OSDMenu payload.\n");
    finish(0);
  }

  scr_printf("\tVerifying the complete installed payload twice...\n");
  if (inspect_payload(expected_start, first_digest, &first_zero) < 0 ||
      inspect_payload(expected_start, second_digest, &second_zero) < 0 ||
      memcmp(first_digest, second_digest, sizeof(first_digest)) != 0 ||
      first_zero != second_zero) {
    scr_printf("\tPayload reads failed or were not stable.\n");
    finish(0);
  }

  int payload_matches =
      memcmp(first_digest, expected_payload_sha256,
             sizeof(expected_payload_sha256)) == 0;
  if (!payload_matches && !first_zero) {
    scr_printf("\tPayload hash is not the exact installer payload.\n");
    finish(0);
  }

  if (current_start != 0) {
    scr_printf("\tClearing and verifying osdStart/osdSize...\n");
    if (clear_and_verify_pointer() < 0) {
      scr_printf("\tFailed to clear or verify the OSD MBR pointer.\n");
      finish(0);
    }
  } else {
    memcpy(header_after, header_before, sizeof(header_after));
    scr_printf("\tOSD MBR pointer is already clear.\n");
  }

  if (!first_zero) {
    if (erase_and_verify_payload(expected_start) < 0) {
      scr_printf("\n\tPayload erase/readback verification failed.\n");
      (void)disable_and_verify_hdd_boot();
      finish(0);
    }
  } else {
    scr_printf("\tPayload bytes are already erased.\n");
  }

  scr_printf("\tDisabling and verifying HDD MBR boot in NVRAM...\n");
  if (disable_and_verify_hdd_boot() < 0) {
    scr_printf("\tNVRAM write/readback verification failed.\n");
    finish(0);
  }

  finish(1);
  return 0;
}
