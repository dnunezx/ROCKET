/* Copied from LUNA, Danny Nunez (dnunezx) 2026; AFL-3.0. */
static void drawClassicGlowLayer(int centerX, int centerY, int radiusX, int radiusY,
                                 int z, uint64_t centerColor) {
  int point;
  const uint64_t transparent = glassPresetColor(0x18, 0xA8, 0xF0, 0x00);

  for (point = 0; point < 16; point++) {
    int next = (point + 1) & 15;
    uint32_t phase = (uint32_t)point << 12;
    uint32_t nextPhase = (uint32_t)next << 12;
    int x1 = centerX + (discWave(phase + (8 << 11)) * radiusX) / 127;
    int y1 = centerY + (discWave(phase) * radiusY) / 127;
    int x2 = centerX + (discWave(nextPhase + (8 << 11)) * radiusX) / 127;
    int y2 = centerY + (discWave(nextPhase) * radiusY) / 127;
    gsKit_prim_triangle_gouraud(gsGlobal, centerX, centerY, x1, y1, x2, y2,
                                z, centerColor, transparent, transparent);
  }
}

void drawPSBBNFocusGlow(int left, int top, int rowRight, int textRight) {
  const int lineHeight = getFontLineHeight();
  const int glowLeft = left - 10;
  int glowRight = textRight + 18;
  int centerX;
  int centerY;
  int radiusX;
  int lobeX;
  int lastLobeX;

  if (textRight > rowRight - 12)
    textRight = rowRight - 12;
  if (glowRight > rowRight)
    glowRight = rowRight;
  if (glowRight < left + 28)
    glowRight = left + 28;
  centerX = (glowLeft + glowRight) / 2;
  centerY = top + lineHeight / 2;
  radiusX = (glowRight - glowLeft) / 2;

  // Layered radial falloff keeps the selected title luminous without a bar,
  // beam, hard edge, or visible horizontal rule.
  drawClassicGlowLayer(centerX, centerY, radiusX, lineHeight, 2,
                       glassPresetColor(0x08, 0x54, 0xA0, 0x28));

  // Overlapping radial lobes carry a consistent glow beneath every visible
  // character while retaining a completely soft, non-rectilinear silhouette.
  lastLobeX = textRight - 12;
  if (lastLobeX < left + 4)
    lastLobeX = left + 4;
  if (lastLobeX > rowRight - 30)
    lastLobeX = rowRight - 30;
  for (lobeX = left + 4; lobeX < lastLobeX; lobeX += 28)
    drawClassicGlowLayer(lobeX, centerY, 30, lineHeight * 3 / 4, 3,
                         glassPresetColor(0x28, 0xB8, 0xF0, 0x24));
  drawClassicGlowLayer(lastLobeX, centerY, 30, lineHeight * 3 / 4, 3,
                       glassPresetColor(0x28, 0xB8, 0xF0, 0x24));
  drawClassicGlowLayer(left + 4, centerY, 18, lineHeight / 2, 4,
                       glassPresetColor(0xE0, 0xFA, 0xFF, 0x40));
}
