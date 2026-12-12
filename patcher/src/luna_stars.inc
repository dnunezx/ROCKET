/* Star layer from LUNA's Stars & Cubes wallpaper.
 * Original rendering by Danny Nunez (dnunezx), 2026; AFL-3.0. */

enum { STAR_TILE_SIZE = 16, STAR_ATLAS_WIDTH = 64, STAR_ATLAS_HEIGHT = 32, LUNA_STAR_COUNT = 58 };
_Static_assert(STAR_ATLAS_WIDTH * STAR_ATLAS_HEIGHT * 4 == ROCKET_STAR_ATLAS_BYTES,
               "The star atlas must occupy one GS page");

static GSTEXTURE starAtlas;
static struct {
  float x, y, brightness;
} starLights[LUNA_STAR_COUNT];

static int starColor(int value) {
  return value < 0 ? 0 : value > 255 ? 255 : value;
}

static void overlayStarDisc(uint8_t *pixel, int distance, int radius, const int *color,
                            int brightness, int centerAlpha) {
  if (distance >= radius)
    return;
  int alpha = centerAlpha * (radius - distance) / radius;
  int retainedAlpha = pixel[3] * (0x80 - alpha);
  int combinedAlpha = alpha + (retainedAlpha + 0x40) / 0x80;
  if (!combinedAlpha)
    return;

  int denominator = combinedAlpha * 0x80;
  for (int channel = 0; channel < 3; channel++) {
    int source = starColor(color[channel] + brightness);
    pixel[channel] = (source * alpha * 0x80 + pixel[channel] * retainedAlpha + denominator / 2) / denominator;
  }
  pixel[3] = combinedAlpha;
}

static void initStarAtlas(void) {
  static const int colors[3][3] = {{0x82, 0xAA, 0xD0}, {0xA4, 0xC4, 0xE2}, {0xC6, 0xDE, 0xF4}};
  static const int brightness[4] = {-28, -12, 12, 32};
  static const int alpha[4] = {0x80 / 7, 0x80 / 3, 0x80, 0x80 / 2};
  static const int radii[2][4] = {{128, 64, 32, 32}, {128, 77, 51, 26}};
  uint8_t *pixels = (uint8_t *)assetCache + ROCKET_STAR_ATLAS_OFFSET;

  for (int y = 0; y < STAR_TILE_SIZE; y++) {
    for (int x = 0; x < STAR_TILE_SIZE; x++) {
      int dx = (2 * x + 1 - STAR_TILE_SIZE) * 8;
      int dy = (2 * y + 1 - STAR_TILE_SIZE) * 8;
      int distance = sqrtf(dx * dx + dy * dy);
      for (int size = 0; size < 2; size++) {
        for (int layer = 0; layer < 3; layer++) {
          int row = size * STAR_TILE_SIZE + y;
          int column = layer * STAR_TILE_SIZE + x;
          uint8_t *pixel = pixels + (row * STAR_ATLAS_WIDTH + column) * 4;
          /* Keep the outer glow color in transparent texels for linear filtering. */
          for (int channel = 0; channel < 3; channel++)
            pixel[channel] = starColor(colors[layer][channel] + brightness[0]);
          for (int disc = 0; disc < 4; disc++)
            overlayStarDisc(pixel, distance, radii[size][disc], colors[layer], brightness[disc], alpha[disc]);
        }
      }
    }
  }

  starAtlas = (GSTEXTURE){
    .Width = STAR_ATLAS_WIDTH, .Height = STAR_ATLAS_HEIGHT, .PSM = GS_PSM_CT32,
    .TBW = 1, .Mem = (u32 *)pixels, .Vram = ROCKET_STAR_ATLAS_VRAM, .Filter = GS_FILTER_LINEAR,
  };
}

static float starWave(uint32_t elapsed, uint32_t period, uint32_t offset) {
  static const int sine[32] = {0, 25, 49, 71, 90, 106, 117, 125, 127, 125, 117, 106, 90, 71, 49, 25,
                              0, -25, -49, -71, -90, -106, -117, -125, -127, -125, -117, -106, -90, -71, -49, -25};
  uint32_t phase = (((elapsed + offset) % period) << 16) / period;
  int index = phase >> 11;
  float p0 = sine[(index + 31) & 31], p1 = sine[index];
  float p2 = sine[(index + 1) & 31], p3 = sine[(index + 2) & 31];
  float t = (phase & 2047) / 2048.0f;
  return 0.5f * (2.0f * p1 + t * (p2 - p0 + t * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3 +
                                                t * (-p0 + 3.0f * p1 - 3.0f * p2 + p3))));
}

static void drawStarSprite(float x, float y, int radius, int layer, int alpha) {
  float u = layer * STAR_TILE_SIZE;
  float v = (radius - 4) * STAR_TILE_SIZE;
  emit(GS_RGBAQ, GS_SETREG_RGBA(0x80, 0x80, 0x80, alpha) | ((u64)floatBits(1) << 32));
  st(u / STAR_ATLAS_WIDTH, v / STAR_ATLAS_HEIGHT);
  xy(x - radius, y - radius, 0);
  st((u + STAR_TILE_SIZE - 1) / STAR_ATLAS_WIDTH, (v + STAR_TILE_SIZE - 1) / STAR_ATLAS_HEIGHT);
  xy(x + radius, y + radius, 0);
}

static void drawLunaStars(uint32_t elapsed, float fade) {
  static const unsigned speeds[3] = {4, 8, 13};
  int width = gsGlobal->Width, height = gsGlobal->Height;
  float scroll[3];
  for (int layer = 0; layer < 3; layer++)
    scroll[layer] = (float)(((uint64_t)elapsed * speeds[layer]) % (width * 1000)) / 1000.0f;

  if (!starAtlas.Mem)
    initStarAtlas();

  /* Refresh the shared GS page after OSDSYS draws, then bind once for all stars. */
  uploadTexture(&starAtlas);
  cubeBind(&starAtlas, 0, 0);
  flushPending();
  emit(GS_PRIM, 6 | 16 | 64 | 512);
  const float sceneHeightScale = 480.0f / height;
  for (int i = 0; i < LUNA_STAR_COUNT; i++) {
    int layer = i % 3;
    float x = (i * 97 + i * i * 13 + 31) % width + scroll[layer];
    float y = (i * 53 + i * i * 7 + 19) % height + starWave(elapsed, 7000 + layer * 1300, i * 113) * (layer + 1) / 160.0f;
    if (x >= width)
      x -= width;

    int twinkle = (int)(starWave(elapsed, 2600 + layer * 900, i * 173) / 14.0f);
    int radius = layer == 2 && i % 5 == 0 ? 5 : 4;
    float brightness = (0x20 + layer * 0x12 + twinkle) * 1.35f * fade;
    starLights[i].x = x;
    starLights[i].y = y * sceneHeightScale;
    starLights[i].brightness = brightness / 128;
    int alpha = (int)brightness;
    drawStarSprite(x, y, radius, layer, alpha);
    if (x < radius)
      drawStarSprite(x + width, y, radius, layer, alpha);
    else if (x > width - radius)
      drawStarSprite(x - width, y, radius, layer, alpha);
  }
}

static float lunaStarLightAt(const CubeGlass *cube) {
  const float centerX = cube->left + cube->width * .5f;
  const float centerY = cube->top + cube->height * .5f;
  const float scaleX = 1 / (cube->width * .5f + 14);
  const float scaleY = 1 / (cube->height * .5f + 14);
  float light = 0;
  for (int i = 0; i < LUNA_STAR_COUNT; i++) {
    float dx = fabsf(starLights[i].x - centerX);
    if (dx > 320)
      dx = 640 - dx;
    dx *= scaleX;
    const float dy = (starLights[i].y - centerY) * scaleY;
    const float falloff = 1 - dx * dx - dy * dy;
    if (falloff > 0)
      light = fmaxf(light, falloff * falloff * starLights[i].brightness);
  }
  return light;
}
