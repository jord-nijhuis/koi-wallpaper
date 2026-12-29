#pragma once
// Damped 2D wave equation, independent of display size. The lattice widens
// with the pond aspect so cells stay square in physical space. A one-cell
// border mirrors each bank, so the normal derivative is zero even at corners.
enum { WATER = 80, WATER_MAX = 256, STRIDE = WATER_MAX + 2 };
static float water[2][WATER + 2][STRIDE];
static unsigned current, half_step;
static int water_x = WATER;
static inline void set_aspect(float a) {
    float wx = floorf(WATER * a + .5f);
    water_x = wx > WATER_MAX ? WATER_MAX : (wx < WATER ? WATER : (int)wx);
}
static void reset_water(void) {
    memset(water, 0, sizeof water);
    current = half_step = 0;
}

static void impulse(Point source, float strength) {
    float cx = (source.x - (.5f - .5f * aspect)) / aspect * water_x + .5f;
    float cy = source.y * WATER + .5f;
    for (int y = (int)cy - 6; y <= (int)cy + 6; y++) {
        if (y < 1 || y > WATER)
            continue;
        for (int x = (int)cx - 6; x <= (int)cx + 6; x++) {
            if (x < 1 || x > water_x)
                continue;
            float dx = x - cx, dy = y - cy;
            water[current][y][x] += .42f * strength * expf(-.19f * (dx * dx + dy * dy));
        }
    }
}

static void propagate(void) {
    float (*h)[STRIDE] = water[current], (*next)[STRIDE] = water[current ^ 1];
    for (int i = 1; i <= WATER; i++) {
        h[i][0] = h[i][1];
        h[i][water_x + 1] = h[i][water_x];
    }
    for (int i = 1; i <= water_x; i++) {
        h[0][i] = h[1][i];
        h[WATER + 1][i] = h[WATER][i];
    }
    // Half a cell per 60 Hz step. Damping both time levels lets even
    // overlapping reflected waves settle back to the undisturbed surface.
    const float loss = .993f;
    for (int y = 1; y <= WATER; y++)
        for (int x = 1; x <= water_x; x++) {
            float neighbors = h[y - 1][x] + h[y + 1][x] + h[y][x - 1] + h[y][x + 1];
            next[y][x] = loss * (h[y][x] + .25f * neighbors - loss * next[y][x]);
        }
    current ^= 1;
}
