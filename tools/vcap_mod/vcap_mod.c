/* vcap_mod.c -- tc-compiler standard mods_abi.h plugin for live window/video DMA capture.
 *
 * Window: [0xFFFF00A0, 0xFFFF00C0) (8 x 32-bit slots, right after gfx [0xFFFF0060, 0xFFFF00A0)).
 * Maps /dev/shm/tc_frame (written by tools/tc_vcap_feed.py) and DMAs 32-bit 0x00RRGGBB
 * pixels directly into guest RAM via comp_base / comp_size from TcModsDesc.
 *
 * Register map (local slot = off - 40):
 *   +0x00 MAGIC   (RO) 0x56434150 ("VCAP")
 *   +0x04 CMD     (WO) 1 = DMA if new frame, 2 = force DMA
 *   +0x08 STATUS  (RO) 1 = copied, 0 = no new frame, >=0xFFFF0000 = error
 *   +0x0C DST     (RW) guest RAM destination address (e.g. Pixel32 framebuffer)
 *   +0x10 WIDTH   (RO) current frame width (pixels)
 *   +0x14 HEIGHT  (RO) current frame height (pixels)
 *   +0x18 SEQ     (RO) latest frame sequence number in shared memory
 *   +0x1C RAM_SZ  (RO) guest RAM size in bytes (comp_size)
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mods_abi.h"

#define VCAP_BASE      0xFFFF00A0u
#define VCAP_END       0xFFFF00C0u
#define VCAP_SLOT_BASE ((VCAP_BASE - TC_MODS_WINDOW_BASE) / 4u)
#define VCAP_MAGIC     0x56434150u /* "VCAP" */
#define SHM_MAGIC      0x42464354u /* "TCFB" */
#define SHM_PATH       "/dev/shm/tc_frame"
#define MAX_PIXELS     (1024u * 768u)

typedef struct {
  uint32_t magic;
  uint32_t width;
  uint32_t height;
  uint32_t seq;
  uint32_t pixels[];
} ShmFrame;

static struct {
  int fd;
  ino_t ino;
  size_t map_size;
  const ShmFrame *shm;

  uint32_t dst_addr;
  uint32_t status;
  uint32_t last_seq;
  bool big_endian;
} g = {.fd = -1, .big_endian = true};

static void unmap_shm(void) {
  if (g.shm && g.map_size > 0)
    munmap((void *)g.shm, g.map_size);
  if (g.fd >= 0)
    close(g.fd);
  g.shm = NULL;
  g.map_size = 0;
  g.fd = -1;
  g.ino = 0;
}

static int ensure_shm(void) {
  struct stat sb;
  if (stat(SHM_PATH, &sb) != 0 || sb.st_size < 16) {
    unmap_shm();
    return -1;
  }
  if (g.shm && g.ino == sb.st_ino && (size_t)sb.st_size == g.map_size)
    return 0;
  unmap_shm();
  int fd = open(SHM_PATH, O_RDONLY);
  if (fd < 0)
    return -1;
  void *p = mmap(NULL, (size_t)sb.st_size, PROT_READ, MAP_SHARED, fd, 0);
  if (p == MAP_FAILED) {
    close(fd);
    return -1;
  }
  g.fd = fd;
  g.ino = sb.st_ino;
  g.map_size = (size_t)sb.st_size;
  g.shm = (const ShmFrame *)p;
  return 0;
}

static int dma_write_u32(uint64_t comp_base, uint64_t comp_size,
                         uint32_t dst_addr, const uint32_t *src,
                         uint32_t count) {
  if (!comp_base || !src)
    return -1;
  if ((dst_addr & 3u) != 0)
    return -1;
  uint64_t bytes = (uint64_t)count * 4u;
  if ((uint64_t)dst_addr + bytes > comp_size)
    return -1;
  uint8_t *ram = (uint8_t *)(uintptr_t)comp_base;
  if (g.big_endian) {
    /* TC big-endian RAM stores word at guest_addr at host offset (comp_size - 4 - guest_addr). */
    for (uint32_t i = 0; i < count; ++i) {
      uint64_t host_off = comp_size - 4u - ((uint64_t)dst_addr + (uint64_t)i * 4u);
      memcpy(ram + host_off, &src[i], 4);
    }
  } else {
    memcpy(ram + dst_addr, src, (size_t)bytes);
  }
  return 0;
}

static uint32_t vcap_read(uint64_t comp_base, uint64_t comp_size,
                          uint32_t off) {
  (void)comp_base;
  if (off < VCAP_SLOT_BASE)
    return 0;
  uint32_t local = off - VCAP_SLOT_BASE;
  switch (local) {
  case 0: return VCAP_MAGIC;
  case 2: return g.status;
  case 3: return g.dst_addr;
  case 4:
    return (ensure_shm() == 0 && g.shm->magic == SHM_MAGIC) ? g.shm->width : 0u;
  case 5:
    return (ensure_shm() == 0 && g.shm->magic == SHM_MAGIC) ? g.shm->height : 0u;
  case 6:
    return (ensure_shm() == 0 && g.shm->magic == SHM_MAGIC) ? g.shm->seq : 0u;
  case 7:
    return (uint32_t)comp_size;
  default:
    return 0u;
  }
}

static void vcap_write(uint64_t comp_base, uint64_t comp_size, uint32_t off,
                       uint32_t val) {
  if (off < VCAP_SLOT_BASE)
    return;
  uint32_t local = off - VCAP_SLOT_BASE;
  switch (local) {
  case 3:
    g.dst_addr = val;
    break;
  case 1: { /* CMD */
    if (val != 1u && val != 2u) {
      g.status = 0xFFFF00FFu;
      break;
    }
    if (ensure_shm() != 0 || g.shm->magic != SHM_MAGIC) {
      g.status = 0u;
      break;
    }
    uint32_t w = g.shm->width;
    uint32_t h = g.shm->height;
    uint32_t seq = g.shm->seq;
    if (w == 0 || h == 0 || (uint64_t)w * (uint64_t)h > MAX_PIXELS) {
      g.status = 0xFFFF0002u;
      break;
    }
    size_t need = 16u + (size_t)w * (size_t)h * 4u;
    if (need > g.map_size) {
      g.status = 0xFFFF0003u;
      break;
    }
    if (val == 1u && seq == g.last_seq) {
      g.status = 0u;
      break;
    }
    if (dma_write_u32(comp_base, comp_size, g.dst_addr, g.shm->pixels, w * h) != 0) {
      g.status = 0xFFFF0004u;
      break;
    }
    g.last_seq = seq;
    g.status = 1u;
    break;
  }
  default:
    break;
  }
}

static const TcModsDesc g_desc = {
    .name = "vcap",
    .author = "lovelyKoishi",
    .description = "Live host window/video DMA capture (/dev/shm/tc_frame)",
    .version = "1.0.0",
    .addr_base = VCAP_BASE,
    .addr_end = VCAP_END,
    .write = vcap_write,
    .read = vcap_read,
};

TC_MODS_EXPORT const TcModsDesc *tc_mods_desc_v1(const TcModsEngine *engine) {
  g.dst_addr = 0;
  g.status = 0;
  g.last_seq = 0;
  g.big_endian = true;
  if (engine && engine->get_config_string) {
    const char *e = engine->get_config_string("mods", "vcap_endian");
    if (e && strcmp(e, "little") == 0)
      g.big_endian = false;
  }
  return &g_desc;
}
