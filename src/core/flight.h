#pragma once
// Pad geometry is also uploaded to the shader. Each row contains a center,
// a radius and the direction of the slit.
enum { PADS = 10 };
static const float pads[PADS][4] = {{.89f, .245f, .116f, 2.21f},  {.713f, .181f, .063f, -.87f},
                                    {.699f, .341f, .058f, 2.48f}, {.968f, .47f, .097f, 1.65f},
                                    {.779f, .391f, .089f, .36f},  {.841f, .538f, .06f, 1.34f},
                                    {.079f, .813f, .092f, .84f},  {.209f, .908f, .057f, -1.76f},
                                    {.978f, .763f, .089f, 2.68f}, {.847f, .884f, .065f, -.81f}};
// Map a coordinate from the original unit square into the wider pond.
static float sx(float x) { return .5f + (x - .5f) * aspect; }
static float dragon[4]; // position, world-to-body rotation, wing beat
static bool flying;
static float pad_pose[PADS][4]; // live pond position, radius, slit angle
static float pad_off[PADS][2];  // offset from anchored pad position, pond units
static float pad_vel[PADS][2];
static const int lotus_pad[3] = {0, 2, 3};
static const float lotus_base[3][2] = {{.861f, .152f}, {.638f, .313f}, {.925f, .408f}};
static float lotus_pose[3][2];
static struct {
    int pad, side;
    Point perch, direction, plan_offset;
    float time, inbound, outbound, duration, rest, bend;
} visit;

static Point pad_anchor(int i) {
    return (Point){sx(pads[i][0]), pads[i][1]};
}
static Point water_tilt(Point p) {
    float cx = (p.x - (.5f - .5f * aspect)) / aspect * water_x + .5f;
    float cy = p.y * WATER + .5f;
    int x = (int)floorf(cx), y = (int)floorf(cy);
    if (x < 1)
        x = 1;
    if (x > water_x)
        x = water_x;
    if (y < 1)
        y = 1;
    if (y > WATER)
        y = WATER;
    int x0 = x > 1 ? x - 1 : x, x1 = x < water_x ? x + 1 : x;
    int y0 = y > 1 ? y - 1 : y, y1 = y < WATER ? y + 1 : y;
    float dx = water[current][y][x1] - water[current][y][x0];
    float dy = water[current][y1][x] - water[current][y0][x];
    float len = sqrtf(.0625f + dx * dx + dy * dy);
    return (Point){dx / len, dy / len};
}
static void update_pad_poses(float t, const Point tilt[PADS]) {
    for (int i = 0; i < PADS; i++) {
        Point anchor = pad_anchor(i);
        pad_pose[i][0] = anchor.x + pad_off[i][0];
        pad_pose[i][1] = anchor.y + pad_off[i][1];
        pad_pose[i][2] = pads[i][2];
        pad_pose[i][3] = pads[i][3] + .06f * sinf(t * (.45f + .037f * i) + 3.f * i) +
                         .14f * tilt[i].x + .09f * tilt[i].y;
    }
    for (int l = 0; l < 3; l++) {
        int p = lotus_pad[l];
        lotus_pose[l][0] = sx(lotus_base[l][0]) + pad_off[p][0];
        lotus_pose[l][1] = lotus_base[l][1] + pad_off[p][1];
    }
}
static void reset_pads(void) {
    memset(pad_off, 0, sizeof pad_off);
    memset(pad_vel, 0, sizeof pad_vel);
    Point tilt[PADS] = {{0}};
    update_pad_poses(0.f, tilt);
}
static void pad_step(float dt) {
    float t = (float)elapsed;
    Point tilt[PADS];
    for (int i = 0; i < PADS; i++) {
        Point anchor = pad_anchor(i);
        Point pos = add(anchor, (Point){pad_off[i][0], pad_off[i][1]});
        tilt[i] = water_tilt(pos);
        float w1 = .085f + .006f * i, w2 = .067f + .0045f * i, phase = 1.37f * i;
        float ax = .011f + .0006f * (i % 4), ay = .008f + .0005f * (i % 3);
        Point target = {
            ax * (sinf(t * w1 + phase) + .35f * sinf(t * w2 * 1.31f + phase * .7f)),
            ay * (cosf(t * w2 + phase * .8f) + .35f * cosf(t * w1 * .77f + phase * 1.9f))};
        const float spring = 4.f, damping = 2.6f, ripple = .03f;
        float dx = pad_off[i][0], dy = pad_off[i][1];
        float vx = pad_vel[i][0], vy = pad_vel[i][1];
        vx += (spring * (target.x - dx) - damping * vx + ripple * tilt[i].x) * dt;
        vy += (spring * (target.y - dy) - damping * vy + ripple * tilt[i].y) * dt;
        dx += vx * dt;
        dy += vy * dt;
        float limit = .035f;
        if (dx > limit) {
            dx = limit;
            vx = 0;
        } else if (dx < -limit) {
            dx = -limit;
            vx = 0;
        }
        if (dy > limit) {
            dy = limit;
            vy = 0;
        } else if (dy < -limit) {
            dy = -limit;
            vy = 0;
        }
        pad_off[i][0] = dx;
        pad_off[i][1] = dy;
        pad_vel[i][0] = vx;
        pad_vel[i][1] = vy;
    }
    update_pad_poses(t, tilt);
}

static void plan_flight(float delay) {
    int pad, side;
    do
        pad = random32() % PADS;
    while (pad == visit.pad);
    do
        side = random32() % 4;
    while (side == visit.side);
    visit.pad = pad;
    visit.side = side;
    const float *leaf = pads[pad];
    float xmin = .5f - .5f * aspect, xmax = .5f + .5f * aspect;
    Point leaf_pos = {pad_pose[pad][0], pad_pose[pad][1]};
    Point perch;
    do {
        float angle = pad_pose[pad][3] + between(.44f, 5.84f);
        Point offset = mul(polar(angle), leaf[2] * between(.23f, .68f));
        perch = (Point){leaf_pos.x + offset.x, leaf_pos.y + offset.y / 1.09f};
    } while (perch.x < xmin + .06f || perch.x > xmax - .06f || perch.y > .94f ||
             norm(sub(perch, (Point){lotus_pose[0][0], lotus_pose[0][1]})) < .085f ||
             norm(sub(perch, (Point){lotus_pose[1][0], lotus_pose[1][1]})) < .069f ||
             norm(sub(perch, (Point){lotus_pose[2][0], lotus_pose[2][1]})) < .063f);
    visit.perch = perch;
    visit.plan_offset = (Point){pad_off[pad][0], pad_off[pad][1]};
    float u = between(.06f, .94f);
    Point start = side < 2
                      ? (Point){side ? xmax + .14f + margin.x : xmin - .14f - margin.x,
                                u * (1 + 2 * margin.y) - margin.y}
                      : (Point){xmin + u * (xmax - xmin + 2 * margin.x) - margin.x,
                                side == 2 ? -.14f - margin.y : 1.14f + margin.y};
    Point dir = visit.direction = unit(sub(perch, start));
    visit.inbound = norm(sub(perch, start));
    // Continue in the landing direction until beyond the opposite bank.
    float dx = dir.x > 0 ? xmax + .14f + margin.x - perch.x
                         : perch.x - (xmin - .14f - margin.x);
    float dy = (dir.y > 0 ? 1.14f - perch.y : .14f + perch.y) + margin.y;
    visit.outbound = fminf(dx / fmaxf(fabsf(dir.x), 1e-6f), dy / fmaxf(fabsf(dir.y), 1e-6f));
    visit.bend = between(-.21f, .21f);
    visit.duration = between(2.6f, 3.6f);
    visit.rest = between(2.8f, 5.2f);
    visit.time = -delay;
}
static void flight(float dt) {
    visit.time += dt;
    float departure = visit.duration + visit.rest;
    if (visit.time >= departure + 2.6f)
        plan_flight(between(9, 18));
    flying = false;
    if (visit.time < 0) {
        dragon[0] = dragon[1] = -100;
        return;
    }
    // A shallow curve straightens as the dragonfly settles. Its heading
    // follows the path tangent and stays at that angle throughout the rest.
    bool leaving = visit.time > departure;
    float u = leaving ? (visit.time - departure) / 2.6f : fmaxf(0, 1 - visit.time / visit.duration);
    flying = u > 0;
    float distance = leaving ? visit.outbound : -visit.inbound;
    float s = u * u;
    float bend = visit.bend * fminf(1, fabsf(distance));
    float arc = 6.75f * s * s * (1 - s);
    float slope = 6.75f * s * (2 - 3 * s) * bend / distance;
    Point dir = visit.direction, across = {-dir.y, dir.x};
    Point pos = add(visit.perch, add(mul(dir, s * distance), mul(across, arc * bend)));
    Point pad_delta = {pad_off[visit.pad][0] - visit.plan_offset.x,
                       pad_off[visit.pad][1] - visit.plan_offset.y};
    pos = add(pos, mul(pad_delta, 1 - s));
    Point tangent = add(dir, mul(across, slope));
    dragon[0] = pos.x;
    dragon[1] = pos.y;
    dragon[2] = wrap(-atan2f(tangent.y, tangent.x) - 1.57079633f);
    dragon[3] = sinf(visit.time * 49) * fminf(1, u * 6) + .1f * sinf(visit.time * 7);
}
