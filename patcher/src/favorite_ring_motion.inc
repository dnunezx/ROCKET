/* Game-cover motion adapted from Danny Nunez's LUNA Genres view (AFL-3.0). */
typedef struct {
  float x, y, z;
} FavoriteRingPoint;

typedef struct {
  float angle, radiusOffset, z, alpha, shade;
} FavoriteRingSlot;

typedef struct {
  FavoriteRingSlot current, from, target;
  float angleTarget, angleProgress, angleAge, angleDuration, age;
  int phase, favorite;
} FavoriteRingCover;

typedef struct {
  float age, progress, rotation;
} FavoriteRingEntry;

enum { FAVORITE_RING_ENTRY_FRAMES = 48 };

typedef struct {
  FavoriteRingCover covers[ROCKET_FAVORITE_SLOTS];
  int count, total, selected, fps, pendingSteps;
  FavoriteRingEntry entry;
  float descriptionAge;
  float wobble, wobbleVelocity;
  float tiltSin, tiltCos, yawSin, yawCos, rollSin, rollCos, wobbleX, wobbleY;
  FavoriteRingEntry entryFrames[FAVORITE_RING_ENTRY_FRAMES];
  int entryFrame;
} FavoriteRing;

#define FAVORITE_RING_PI 3.14159265358979323846f
#define FAVORITE_RING_TURN (2.0f * FAVORITE_RING_PI)

static float favoriteRingUnit(float value) {
  return fminf(1, fmaxf(0, value));
}

static FavoriteRingSlot favoriteRingSlot(int relative, int count) {
  static const FavoriteRingSlot slots[ROCKET_FAVORITE_SLOTS] = {
    {-3.14f,    0,  80, 1, 1},
    {-2.70f, -300,  50, 1, .5f},
    {-2.40f, -200,  50, 1, .2f},
    { 0,      500,   0, 0, 0},
    { 2.40f, -200, -50, 1, .2f},
    { 2.70f, -300,   0, 1, .5f},
  };
  static const int slotByCount[ROCKET_FAVORITE_SLOTS][ROCKET_FAVORITE_SLOTS] = {
    {0}, {0,1}, {0,1,5}, {0,1,2,5}, {0,1,2,4,5}, {0,1,2,3,4,5},
  };
  return slots[slotByCount[count - 1][relative]];
}

static float favoriteRingEase(float progress, float age, float duration, int fps) {
  int frames = (int)(duration * fps * .001f);
  float coefficient = 1 / ((frames - 5) * .33333298563957214f + 2.200000047683716f);
  float seconds = duration * .001f;
  float fraction = age / duration;
  float threshold = 1 / (seconds * 3 + 1);
  float base = fminf(seconds * .5f, 1);
  float phase = fraction < threshold ? base + fraction * (1 - base) / threshold : 1;
  return favoriteRingUnit(progress + (1 - progress) * coefficient * phase);
}

static void favoriteRingInit(FavoriteRing *ring, int total, int fps) {
  int selected = ring->selected;
  int count = total < ROCKET_FAVORITE_SLOTS ? total : ROCKET_FAVORITE_SLOTS;
  *ring = (FavoriteRing){.count = count, .total = total, .fps = fps, .descriptionAge = -1000};
  if (selected >= 0 && selected < total)
    ring->selected = selected;
  for (int i = 0; i < count; i++) {
    int offset = i > 3 && total > count ? i - count : i;
    int favorite = (ring->selected + offset + total) % total;
    int relative = i;
    if (total == count) {
      favorite = i;
      relative = (i - ring->selected + count) % count;
    }
    FavoriteRingSlot slot = favoriteRingSlot(relative, count);
    ring->covers[i] = (FavoriteRingCover){.current = slot, .from = slot, .target = slot, .favorite = favorite};
  }
}

static int favoriteRingRelative(const FavoriteRing *ring, int favorite) {
  int relative = (favorite - ring->selected + ring->total) % ring->total;
  if (ring->total <= ring->count || relative <= 2)
    return relative;
  if (relative >= ring->total - 2)
    return relative + ring->count - ring->total;
  return 3;
}

static int favoriteRingTryMove(FavoriteRing *ring, int direction) {
  int selected = (ring->selected + direction + ring->total) % ring->total;
  if (ring->total > ring->count) {
    int incoming = (selected + 2 * direction + ring->total) % ring->total;
    FavoriteRingCover *back = NULL;
    int present = 0;
    for (int i = 0; i < ring->count; i++) {
      FavoriteRingCover *cover = &ring->covers[i];
      if (cover->favorite == incoming)
        present = 1;
      if (cover->target.alpha == 0)
        back = cover;
    }
    if (!present) {
      // Reuse the hidden sprite only after its previous cover has faded out.
      if (!back || back->current.alpha > .01f)
        return 0;
      back->favorite = incoming;
    }
  }
  ring->selected = selected;
  ring->descriptionAge = -1000;
  for (int i = 0; i < ring->count; i++) {
    FavoriteRingCover *cover = &ring->covers[i];
    cover->from = cover->current;
    int relative = favoriteRingRelative(ring, cover->favorite);
    cover->target = favoriteRingSlot(relative, ring->count);
    float delta = cover->target.angle - cover->current.angle;
    if (direction > 0) {
      while (delta > 0)
        delta -= FAVORITE_RING_TURN;
    } else {
      while (delta < 0)
        delta += FAVORITE_RING_TURN;
    }
    cover->target.angle = cover->current.angle + delta;
    int crossesBack = fabsf(delta) > FAVORITE_RING_PI;
    cover->angleTarget = crossesBack ? cover->current.angle + .5f * delta : cover->target.angle;
    cover->phase = crossesBack ? 1 : 2;
    cover->angleDuration = crossesBack ? 350 : 500;
    cover->angleAge = cover->angleProgress = cover->age = 0;
  }
  return 1;
}

static void favoriteRingMove(FavoriteRing *ring, int direction) {
  if (ring->total < 2)
    return;
  ring->pendingSteps += direction;
  if (ring->pendingSteps > ring->total)
    ring->pendingSteps = ring->total;
  if (ring->pendingSteps < -ring->total)
    ring->pendingSteps = -ring->total;
  if (ring->pendingSteps && favoriteRingTryMove(ring, ring->pendingSteps > 0 ? 1 : -1))
    ring->pendingSteps += ring->pendingSteps > 0 ? -1 : 1;
}

static void favoriteRingSetOrientation(FavoriteRing *ring) {
  float tilt = -1.4f + .5f * (1 - ring->entry.rotation);
  ring->tiltSin = sinf(tilt);
  ring->tiltCos = cosf(tilt);
  ring->yawSin = sinf(-.3f);
  ring->yawCos = cosf(-.3f);
  ring->rollSin = -ring->yawSin;
  ring->rollCos = ring->yawCos;
}

static void favoriteRingStepEntrance(FavoriteRing *ring, float tick) {
  FavoriteRingEntry *entry = &ring->entry;
  if (entry->rotation == 1)
    return;

  // Save each rendered step so Back can rewind the easing from any frame.
  ring->entryFrames[ring->entryFrame++] = *entry;
  // LUNA runs its menu entrance at 25% of the authored duration.
  for (int step = 0; step < 4; step++) {
    entry->age += tick;
    entry->progress = favoriteRingEase(entry->progress, entry->age, 1000, ring->fps);
    if (entry->age > 500)
      entry->rotation = favoriteRingEase(entry->rotation, entry->age - 500, 1000, ring->fps);
  }
  // End the ease once the remaining motion is subpixel.
  if ((entry->progress >= .998f && entry->rotation >= .998f) ||
      ring->entryFrame == FAVORITE_RING_ENTRY_FRAMES)
    entry->progress = entry->rotation = 1;
}

static int favoriteRingStepExit(FavoriteRing *ring) {
  if (ring->entryFrame == 0)
    return 0;
  ring->entry = ring->entryFrames[--ring->entryFrame];
  favoriteRingSetOrientation(ring);
  return ring->entryFrame != 0;
}

static void favoriteRingStep(FavoriteRing *ring) {
  float tick = 1000.0f / ring->fps;
  favoriteRingStepEntrance(ring, tick);
  ring->descriptionAge += tick;
  ring->wobbleVelocity = fminf(.02f, ring->wobbleVelocity + .001f);
  ring->wobble = fmodf(ring->wobble + ring->wobbleVelocity, FAVORITE_RING_TURN);

  favoriteRingSetOrientation(ring);
  ring->wobbleX = .04f * cosf(ring->wobble);
  ring->wobbleY = .02f * sinf(ring->wobble);

  for (int i = 0; i < ring->count; i++) {
    FavoriteRingCover *cover = &ring->covers[i];
    cover->age += tick;
    if (cover->phase) {
      cover->angleAge += tick;
      cover->angleProgress = cover->phase == 1 ?
          favoriteRingUnit(cover->angleAge / cover->angleDuration) :
          favoriteRingEase(cover->angleProgress, cover->angleAge, cover->angleDuration, ring->fps);
      cover->current.angle = cover->from.angle + (cover->angleTarget - cover->from.angle) * cover->angleProgress;
      if (cover->angleProgress >= .998f) {
        cover->current.angle = cover->angleTarget;
        if (cover->phase == 1) {
          cover->from.angle = cover->angleTarget;
          cover->angleTarget = cover->target.angle;
          cover->angleAge = cover->angleProgress = 0;
          cover->angleDuration = 200;
          cover->phase = 2;
        } else {
          cover->phase = 0;
        }
      }
    }

    float momentum = favoriteRingEase(0, cover->age, 700, ring->fps);
    cover->current.radiusOffset += (cover->target.radiusOffset - cover->current.radiusOffset) * momentum;
    cover->current.z += (cover->target.z - cover->current.z) * momentum;
    float colorProgress = favoriteRingUnit(cover->age / 500);
    cover->current.alpha = cover->from.alpha + (cover->target.alpha - cover->from.alpha) * colorProgress;
    cover->current.shade = cover->from.shade + (cover->target.shade - cover->from.shade) * colorProgress;
  }
  if (ring->pendingSteps && favoriteRingTryMove(ring, ring->pendingSteps > 0 ? 1 : -1))
    ring->pendingSteps += ring->pendingSteps > 0 ? -1 : 1;
}

static FavoriteRingPoint favoriteRingTransform(const FavoriteRing *ring, FavoriteRingPoint point, int decoration) {
  if (decoration) {
    float wobbleSin = sinf(ring->wobbleX), wobbleCos = cosf(ring->wobbleX);
    float y = point.y * wobbleCos - point.z * wobbleSin;
    point.z = point.y * wobbleSin + point.z * wobbleCos;
    point.y = y;
    wobbleSin = sinf(ring->wobbleY);
    wobbleCos = cosf(ring->wobbleY);
    float x = point.x * wobbleCos + point.z * wobbleSin;
    point.z = -point.x * wobbleSin + point.z * wobbleCos;
    point.x = x;
  }

  float x = point.x * ring->rollCos - point.y * ring->rollSin;
  float y = point.x * ring->rollSin + point.y * ring->rollCos;
  point = (FavoriteRingPoint){x, y * ring->tiltCos - point.z * ring->tiltSin,
                              y * ring->tiltSin + point.z * ring->tiltCos};
  float travel = 1 - ring->entry.progress;
  return (FavoriteRingPoint){
    point.x * ring->yawCos + point.z * ring->yawSin - 100 * travel,
    point.y + 80 + 920 * travel,
    -point.x * ring->yawSin + point.z * ring->yawCos - 1000 - 1500 * travel,
  };
}

static FavoriteRingPoint favoriteRingSlotPosition(const FavoriteRing *ring, FavoriteRingSlot slot) {
  float radius = 1000 + slot.radiusOffset;
  return favoriteRingTransform(ring, (FavoriteRingPoint){
    -radius * sinf(slot.angle), radius * cosf(slot.angle), slot.z,
  }, 0);
}

static FavoriteRingPoint favoriteRingCoverPosition(const FavoriteRing *ring, int index) {
  return favoriteRingSlotPosition(ring, ring->covers[index].current);
}

static float favoriteRingFrontDepth(void) {
  FavoriteRing resting = {.entry = {.progress = 1, .rotation = 1}};
  favoriteRingSetOrientation(&resting);
  return favoriteRingSlotPosition(&resting, favoriteRingSlot(0, 1)).z;
}

static float favoriteRingTitleAlpha(float age) {
  if (age < 600)
    return 0;
  if (age >= 1000)
    return 1;
  return fabsf(fmodf(age - 600, 80) / 40 - 1);
}

static float favoriteRingRightBracket(float age) {
  static const float positions[] = {1,-.9f,-.2f,-.9f,-.2f,-.9f,1};
  if (age < 0 || age >= 600)
    return 1;
  int segment = (int)(age / 100);
  return positions[segment] + (positions[segment + 1] - positions[segment]) * (age - segment * 100) / 100;
}

static int favoriteRingCanPlay(const FavoriteRing *ring) {
  if (ring->entry.age < 1000 || ring->pendingSteps)
    return 0;
  for (int i = 0; i < ring->count; i++) {
    const FavoriteRingCover *cover = &ring->covers[i];
    if (cover->favorite == ring->selected)
      return cover->current.shade > .8f && fabsf(cover->current.angle - cover->target.angle) < .12f;
  }
  return 0;
}
