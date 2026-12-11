#include "favorite_png.h"
#include "cube_menu.h"
#include <png.h>
#include <string.h>

typedef struct {
  const uint8_t *data;
  size_t remaining;
} FavoritePngInput;

typedef struct {
  uint8_t *next;
  size_t remaining;
} FavoritePngWork;

static void readPng(png_structp png, png_bytep output, png_size_t size) {
  FavoritePngInput *input = png_get_io_ptr(png);
  if (size > input->remaining)
    png_error(png, "Truncated PNG");
  memcpy(output, input->data, size);
  input->data += size;
  input->remaining -= size;
}

static png_voidp allocatePng(png_structp png, png_alloc_size_t size) {
  FavoritePngWork *work = png_get_mem_ptr(png);
  if (size > work->remaining)
    return NULL;
  size_t aligned = ((size_t)size + 15u) & ~(size_t)15u;
  if (aligned < size || aligned > work->remaining)
    return NULL;
  void *result = work->next;
  work->next += aligned;
  work->remaining -= aligned;
  return result;
}

static void freePng(png_structp png, png_voidp data) {
  // The entire boot-time arena is reused for each cover.
  (void)png;
  (void)data;
}

static void pngFailed(png_structp png, png_const_charp message) {
  (void)message;
  png_longjmp(png, 1);
}

static void pngWarning(png_structp png, png_const_charp message) {
  (void)png;
  (void)message;
}

static void resizeFavoriteCover(const uint8_t *image, unsigned width, unsigned height, uint8_t *pixels) {
  const unsigned outWidth = ROCKET_RING_COVER_WIDTH, outHeight = ROCKET_RING_COVER_HEIGHT;
  const unsigned area = width * height;
  // In this integer grid every source texel spans outWidth by outHeight units.
  // Weight the partial texels at each edge so small type stays even when reduced.
  for (unsigned y = 0; y < outHeight; y++) {
    unsigned top = y * height, bottom = top + height;
    for (unsigned x = 0; x < outWidth; x++) {
      unsigned left = x * width, right = left + width;
      unsigned sum[4] = {0};
      for (unsigned row = top / outHeight; row * outHeight < bottom; row++) {
        unsigned rowTop = row * outHeight, rowBottom = rowTop + outHeight;
        unsigned vertical = (bottom < rowBottom ? bottom : rowBottom) - (top > rowTop ? top : rowTop);
        unsigned column = left / outWidth;
        const uint8_t *pixel = image + (row * width + column) * 4;
        for (; column * outWidth < right; column++, pixel += 4) {
          unsigned columnLeft = column * outWidth, columnRight = columnLeft + outWidth;
          unsigned horizontal = (right < columnRight ? right : columnRight) - (left > columnLeft ? left : columnLeft);
          unsigned weight = horizontal * vertical;
          for (int channel = 0; channel < 4; channel++)
            sum[channel] += pixel[channel] * weight;
        }
      }

      for (int channel = 0; channel < 3; channel++)
        *pixels++ = (sum[channel] + area / 2) / area;
      unsigned alpha = (sum[3] + area / 2) / area;
      *pixels++ = (alpha * 128 + 127) / 255;
    }
  }
}

int rocketDecodeFavoritePng(const void *data, size_t size, void *work, size_t workSize, uint8_t *pixels) {
  if (!data || size < 8 || png_sig_cmp(data, 0, 8) || !work || ((uintptr_t)work & 15) || !pixels)
    return -1;

  FavoritePngInput input = {data, size};
  FavoritePngWork scratch = {work, workSize};
  png_structp png = png_create_read_struct_2(PNG_LIBPNG_VER_STRING, NULL, pngFailed, pngWarning,
                                            &scratch, allocatePng, freePng);
  if (!png)
    return -1;
  png_infop info = png_create_info_struct(png);
  if (!info || setjmp(png_jmpbuf(png))) {
    png_destroy_read_struct(&png, &info, NULL);
    return -1;
  }

  png_set_read_fn(png, &input, readPng);
  png_set_user_limits(png, 2048, 2048);
  png_set_chunk_cache_max(png, 16);
  png_set_chunk_malloc_max(png, 128 * 1024);
  png_set_keep_unknown_chunks(png, PNG_HANDLE_CHUNK_NEVER, NULL, 0);
  png_read_info(png, info);

  unsigned width = png_get_image_width(png, info), height = png_get_image_height(png, info);
  int color = png_get_color_type(png, info), depth = png_get_bit_depth(png, info);
  int transparent = png_get_valid(png, info, PNG_INFO_tRNS);
  if (depth == 16)
    png_set_strip_16(png);
  if (color == PNG_COLOR_TYPE_PALETTE)
    png_set_palette_to_rgb(png);
  if (color == PNG_COLOR_TYPE_GRAY && depth < 8)
    png_set_expand_gray_1_2_4_to_8(png);
  if (color == PNG_COLOR_TYPE_GRAY || color == PNG_COLOR_TYPE_GRAY_ALPHA)
    png_set_gray_to_rgb(png);
  if (transparent)
    png_set_tRNS_to_alpha(png);
  else if (!(color & PNG_COLOR_MASK_ALPHA))
    png_set_filler(png, 255, PNG_FILLER_AFTER);
  png_set_interlace_handling(png);
  png_read_update_info(png, info);

  size_t stride = png_get_rowbytes(png, info);
  png_bytep *rows = allocatePng(png, height * sizeof(*rows));
  uint8_t *image = allocatePng(png, stride * height);
  if (stride != width * 4 || !rows || !image)
    png_error(png, "PNG exceeds the cover workspace");
  for (unsigned row = 0; row < height; row++)
    rows[row] = image + row * stride;

  png_read_image(png, rows);
  png_read_end(png, NULL);
  resizeFavoriteCover(image, width, height, pixels);
  png_destroy_read_struct(&png, &info, NULL);
  return 0;
}
