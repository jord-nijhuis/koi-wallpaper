#pragma once
// Initial pad layout. Each row contains a center in unit-square coordinates,
// a radius and the direction of the slit. Pads drift as live objects below.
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
static Point pad_pos[PADS];    // slowly drifting center in pond coordinates
static Point pad_vel[PADS];    // slow drift velocity, pond units per second
static Point pad_off[PADS];    // local wobble/ripple offset from pad_pos
static Point pad_off_vel[PADS];
static float pad_radius[PADS];
static float pad_slit[PADS];
static const int lotus_pad[3] = {0, 2, 3};
static const float lotus_base[3][2] = {{.861f, .152f}, {.638f, .313f}, {.925f, .408f}};
static float lotus_pose[3][2];
static uint32_t pad_rng_state, flight_rng_state;
static struct {
    int pad, side;
    Point perch, direction, plan_pad;
    float time, inbound, outbound, duration, rest, bend;
} visit;

static float next_rand(uint32_t *state) {
    uint32_t v = (*state += 0x9e3779b9u);
    v = (v ^ (v >> 16)) * 0x7feb352du;
    v = (v ^ (v >> 15)) * 0x846ca68bu;
    return (float)((v ^ (v >> 16)) >> 8) * (1.f / 16777216.f);
}
static float pad_rand(void) {
    return next_rand(&pad_rng_state);
}
static float pad_range(float a, float b) {
    return a + (b - a) * pad_rand();
}
static float flight_rand(void) {
    return next_rand(&flight_rng_state);
}
static float flight_between(float a, float b) {
    return a + (b - a) * flight_rand();
}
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
    float len = sqrtf(.0025f + dx * dx + dy * dy);
    return (Point){dx / len, dy / len};
}
static void update_pad_poses(float t, const Point tilt[PADS]) {
    for (int i = 0; i < PADS; i++) {
        pad_pose[i][0] = pad_pos[i].x + pad_off[i].x;
        pad_pose[i][1] = pad_pos[i].y + pad_off[i].y;
        pad_pose[i][2] = pad_radius[i];
        pad_pose[i][3] = pad_slit[i] + .06f * sinf(t * (.45f + .037f * i) + 3.f * i) +
                         .50f * tilt[i].x + .35f * tilt[i].y;
    }
    for (int l = 0; l < 3; l++) {
        int p = lotus_pad[l];
        float scale = pad_radius[p] / pads[p][2];
        lotus_pose[l][0] =
            pad_pose[p][0] + (lotus_base[l][0] - pads[p][0]) * aspect * scale;
        lotus_pose[l][1] = pad_pose[p][1] + (lotus_base[l][1] - pads[p][1]) * scale;
    }
}
static void respawn_pad(int i) {
    const float xmin = .5f - .5f * aspect, xmax = .5f + .5f * aspect;
    for (int attempt = 0; attempt < 12; attempt++) {
        float r = pad_range(.055f, .105f);
        int edge = (int)pad_range(0.f, 4.f);
        if (edge > 3)
            edge = 3;
        float inset = pad_range(.02f, .07f);
        Point pos, dir;
        if (edge == 0) {
            pos = (Point){xmin - r - inset, pad_range(.12f, .88f)};
            dir = polar(pad_range(-.6f, .6f));
        } else if (edge == 1) {
            pos = (Point){xmax + r + inset, pad_range(.12f, .88f)};
            dir = polar(3.14159265f + pad_range(-.6f, .6f));
        } else if (edge == 2) {
            pos = (Point){pad_range(xmin + .12f, xmax - .12f), -r - inset};
            dir = polar(1.57079633f + pad_range(-.6f, .6f));
        } else {
            pos = (Point){pad_range(xmin + .12f, xmax - .12f), 1.f + r + inset};
            dir = polar(-1.57079633f + pad_range(-.6f, .6f));
        }
        bool crowded = false;
        for (int j = 0; j < PADS; j++)
            if (j != i && norm(sub(pos, pad_pos[j])) < (r + pad_radius[j]) * .9f)
                crowded = true;
        if (crowded && attempt < 11)
            continue;
        pad_pos[i] = pos;
        pad_radius[i] = r;
        pad_slit[i] = pad_range(0.f, 6.2831853f);
        pad_vel[i] = mul(dir, pad_range(.0045f, .010f));
        pad_off[i] = (Point){0, 0};
        pad_off_vel[i] = (Point){0, 0};
        return;
    }
}
static void reset_pads(void) {
    pad_rng_state = seed ? seed : 1u;
    flight_rng_state = (seed ^ 0x85ebca6bu) ? (seed ^ 0x85ebca6bu) : 2u;
    memset(pad_off, 0, sizeof pad_off);
    memset(pad_off_vel, 0, sizeof pad_off_vel);
    const float xmin = .5f - .5f * aspect, xmax = .5f + .5f * aspect;
    for (int i = 0; i < PADS; i++) {
        Point anchor = pad_anchor(i);
        pad_pos[i] = anchor;
        pad_radius[i] = pads[i][2];
        pad_slit[i] = pads[i][3];
        Point inward = {0, 0};
        const float edge = .18f;
        if (anchor.x < xmin + edge)
            inward.x = 1;
        else if (anchor.x > xmax - edge)
            inward.x = -1;
        if (anchor.y < edge)
            inward.y = 1;
        else if (anchor.y > 1.f - edge)
            inward.y = -1;
        float angle = (inward.x != 0 || inward.y != 0)
                          ? atan2f(inward.y, inward.x) + pad_range(-.8f, .8f)
                          : pad_range(0.f, 6.2831853f);
        pad_vel[i] = mul(polar(angle), pad_range(.0045f, .010f));
    }
    Point tilt[PADS] = {{0}};
    update_pad_poses(0.f, tilt);
}
static bool pad_in_use(int i) {
    return visit.pad == i;
}
static void pad_step(float dt) {
    float t = (float)elapsed;
    const float xmin = .5f - .5f * aspect, xmax = .5f + .5f * aspect;
    Point tilt[PADS];
    for (int i = 0; i < PADS; i++) {
        pad_pos[i] = add(pad_pos[i], mul(pad_vel[i], dt));
        const float out_margin = .09f;
        bool outside = pad_pos[i].x < xmin - pad_radius[i] - out_margin ||
                       pad_pos[i].x > xmax + pad_radius[i] + out_margin ||
                       pad_pos[i].y < -pad_radius[i] - out_margin ||
                       pad_pos[i].y > 1.f + pad_radius[i] + out_margin;
        if (outside) {
            if (pad_in_use(i)) {
                pad_vel[i] = (Point){0, 0};
            } else {
                respawn_pad(i);
            }
        }
        Point pos = add(pad_pos[i], pad_off[i]);
        tilt[i] = water_tilt(pos);
        float w1 = .085f + .006f * i, w2 = .067f + .0045f * i, phase = 1.37f * i;
        float ax = .0045f + .0004f * (i % 4), ay = .0035f + .0003f * (i % 3);
        Point target = {
            ax * (sinf(t * w1 + phase) + .35f * sinf(t * w2 * 1.31f + phase * .7f)),
            ay * (cosf(t * w2 + phase * .8f) + .35f * cosf(t * w1 * .77f + phase * 1.9f))};
        const float spring = 4.f, damping = 2.2f, ripple = .32f;
        float dx = pad_off[i].x, dy = pad_off[i].y;
        float vx = pad_off_vel[i].x, vy = pad_off_vel[i].y;
        vx += (spring * (target.x - dx) - damping * vx + ripple * tilt[i].x) * dt;
        vy += (spring * (target.y - dy) - damping * vy + ripple * tilt[i].y) * dt;
        dx += vx * dt;
        dy += vy * dt;
        const float limit = .035f;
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
        pad_off[i] = (Point){dx, dy};
        pad_off_vel[i] = (Point){vx, vy};
    }
    update_pad_poses(t, tilt);
}
static bool pad_visible(int i) {
    const float xmin = .5f - .5f * aspect, xmax = .5f + .5f * aspect;
    return pad_pose[i][0] > xmin + .04f && pad_pose[i][0] < xmax - .04f &&
           pad_pose[i][1] > .04f && pad_pose[i][1] < .96f;
}
static void plan_flight(float delay) {
    const float xmin = .5f - .5f * aspect, xmax = .5f + .5f * aspect;
    int pad = -1, side = -1;
    Point perch = {0, 0};
    for (int tries = 0; tries < 64 && pad < 0; tries++) {
        int candidate = (int)(flight_rand() * PADS);
        if (candidate == visit.pad)
            continue;
        if (!pad_visible(candidate))
            continue;
        for (int k = 0; k < 32; k++) {
            float angle = pad_pose[candidate][3] + flight_between(.44f, 5.84f);
            Point offset = mul(polar(angle), pad_pose[candidate][2] * flight_between(.23f, .68f));
            Point p = {pad_pose[candidate][0] + offset.x,
                       pad_pose[candidate][1] + offset.y / 1.09f};
            if (p.x < xmin + .06f || p.x > xmax - .06f || p.y > .94f)
                continue;
            if (norm(sub(p, (Point){lotus_pose[0][0], lotus_pose[0][1]})) < .085f ||
                norm(sub(p, (Point){lotus_pose[1][0], lotus_pose[1][1]})) < .069f ||
                norm(sub(p, (Point){lotus_pose[2][0], lotus_pose[2][1]})) < .063f)
                continue;
            pad = candidate;
            perch = p;
            break;
        }
    }
    if (pad < 0) {
        visit.pad = -1;
        visit.time = -delay;
        return;
    }
    do
        side = (int)(flight_rand() * 4);
    while (side == visit.side);
    visit.pad = pad;
    visit.side = side;
    visit.perch = perch;
    visit.plan_pad = (Point){pad_pose[pad][0], pad_pose[pad][1]};
    float u = flight_between(.06f, .94f);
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
    visit.bend = flight_between(-.21f, .21f);
    visit.duration = flight_between(2.6f, 3.6f);
    visit.rest = flight_between(2.8f, 5.2f);
    visit.time = -delay;
}
static void flight(float dt) {
    visit.time += dt;
    if (visit.pad < 0) {
        if (visit.time > 1.f)
            plan_flight(0.f);
        flying = false;
        dragon[0] = dragon[1] = -100;
        return;
    }
    float departure = visit.duration + visit.rest;
    if (visit.time >= departure + 2.6f)
        plan_flight(flight_between(9, 18));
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
    Point pad_delta = {pad_pose[visit.pad][0] - visit.plan_pad.x,
                       pad_pose[visit.pad][1] - visit.plan_pad.y};
    pos = add(pos, mul(pad_delta, 1 - s));
    Point tangent = add(dir, mul(across, slope));
    dragon[0] = pos.x;
    dragon[1] = pos.y;
    dragon[2] = wrap(-atan2f(tangent.y, tangent.x) - 1.57079633f);
    dragon[3] = sinf(visit.time * 49) * fminf(1, u * 6) + .1f * sinf(visit.time * 7);
}
