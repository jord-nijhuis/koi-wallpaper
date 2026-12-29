#pragma once
#include <math.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

// Kinematics in pond coordinates (one unit = pond height, y increases down).
// For a rectangular pond of width/height = aspect, x spans [.5-.5*aspect,
// .5+.5*aspect] while all shapes keep their physical proportions.
// The head steers, a constrained spine follows, and a muscular wave travels
// down that spine. Only the deformed centerlines cross to the GPU.
static uint32_t seed;
static float aspect = 1.f;
static uint32_t random32(void) {
    uint32_t v = (seed += 0x9e3779b9u);
    v = (v ^ (v >> 16)) * 0x7feb352du;
    v = (v ^ (v >> 15)) * 0x846ca68bu;
    return v ^ (v >> 16);
}
static float random_unit(void) {
    return (random32() >> 8) * (1.f / 16777216.f);
}

enum { FISH = 5, BONES = 14 };
typedef struct {
    float x, y;
} Point;
typedef struct {
    Point head, goal, trail[BONES + 1];
    float heading, rate, speed, cruise, depth, depth_goal, beat;
    float drift, drift_target, effort, steering_timer, goal_timer, speed_timer, depth_timer, length;
} Fish;
static Fish school[FISH];
// Optional cursor interaction. koi.c sets target/active from the X11 pointer;
// schedule() moves pos toward target and disturbs the water, while steer()
// draws nearby fish toward it. Inactive by default.
typedef struct {
    Point pos, target;
    float active, travel, hover;
    unsigned ripples;
} Pointer;
static Pointer pointer;
// A handful of flakes dropped at a point. Fish steer toward the nearest one
// and eat it on contact; uneaten flakes fade after a while.
enum { FOOD_PER_FEED = 6, FOOD_MAX = 24 };
static const float FOOD_LIFE = 10.f;
typedef struct {
    Point pos;
    float age, radius;
} Food;
static Food food[FOOD_MAX];
static int food_count;
// vec4 per joint = position, heading from head to tail
static float joints[FISH][BONES + 1][4], traits[FISH][4];

static Point add(Point a, Point b) {
    return (Point){a.x + b.x, a.y + b.y};
}
static Point sub(Point a, Point b) {
    return (Point){a.x - b.x, a.y - b.y};
}
static Point mul(Point a, float b) {
    return (Point){a.x * b, a.y * b};
}
static float dot(Point a, Point b) {
    return a.x * b.x + a.y * b.y;
}
static float norm(Point a) {
    return sqrtf(dot(a, a));
}
static Point unit(Point a) {
    return mul(a, 1 / fmaxf(1e-7f, norm(a)));
}
static Point polar(float angle) {
    return (Point){cosf(angle), sinf(angle)};
}
static float limit(float x, float bound) {
    return fminf(bound, fmaxf(-bound, x));
}
static float between(float a, float b) {
    return a + (b - a) * random_unit();
}
static float wrap(float a) {
    return remainderf(a, 6.283185307f);
}

static int nearest_food(Point p) {
    int best = -1;
    float best_distance = 1e9f;
    for (int i = 0; i < food_count; i++) {
        float d = norm(sub(food[i].pos, p));
        if (d < best_distance) {
            best = i;
            best_distance = d;
        }
    }
    return best;
}
static void steer(Fish *fish, float dt) {
    Point p = fish->head;
    Point forward = polar(fish->heading);
    int feeding = nearest_food(p);
    float food_distance = feeding >= 0 ? norm(sub(food[feeding].pos, p)) : 0.f;
    if ((fish->goal_timer -= dt) <= 0 || norm(sub(fish->goal, p)) < .09f) {
        // Pick a new stretch of water, favoring the direction of travel.
        float xmin = .5f - .5f * aspect, xmax = .5f + .5f * aspect;
        for (int n = 0; n < 12; n++) {
            fish->goal = (Point){between(xmin + .07f, xmax - .07f), between(.07f, .93f)};
            Point leg = sub(fish->goal, p);
            if (norm(leg) > .26f && (n > 4 || dot(unit(leg), forward) > -.45f))
                break;
        }
        fish->goal_timer = between(2.2f, 6.7f);
    }
    if ((fish->steering_timer -= dt) <= 0) {
        fish->drift_target = between(-.55f, .55f);
        fish->steering_timer = between(1.1f, 2.65f);
    }
    if ((fish->speed_timer -= dt) <= 0) {
        bool glide = random_unit() < .25f;
        fish->cruise = glide ? between(.038f, .064f) : between(.081f, .148f);
        fish->speed_timer = glide ? between(.5f, 1.5f) : between(1.2f, 3.8f);
    }
    if ((fish->depth_timer -= dt) <= 0) {
        fish->depth_goal = between(.02f, .83f);
        fish->depth_timer = between(1.8f, 6.f);
    }
    fish->drift += (fish->drift_target - fish->drift) * (1 - expf(-1.65f * dt));
    // Food replaces the wandering goal and suppresses drift so a fish can
    // approach a flake directly instead of circling past it.
    Point target = feeding >= 0 ? sub(food[feeding].pos, p) : sub(fish->goal, p);
    Point aim = polar(atan2f(target.y, target.x) + (feeding >= 0 ? 0.f : fish->drift));
    // Anticipate the banks, and yield to nearby fish at similar depths.
    Point ahead = add(p, mul(forward, .069f + fish->speed * .68f));
    for (int i = 0; i < FISH; i++) {
        Fish *other = &school[i];
        if (other == fish)
            continue;
        Point away = sub(ahead, other->trail[3]);
        float weight = fmaxf(0, 1 - norm(away) / .195f);
        aim = add(aim, mul(unit(away), weight * 2.3f * (1 - fabsf(other->depth - fish->depth))));
    }
    float wall = .132f, xmin = .5f - .5f * aspect, xmax = .5f + .5f * aspect;
    Point bank = {fmaxf(0, xmin + wall - ahead.x) - fmaxf(0, ahead.x + wall - xmax),
                  fmaxf(0, wall - ahead.y) - fmaxf(0, ahead.y + wall - 1)};
    aim = add(aim, mul(bank, 20));
    // Curious fish turn toward a nearby cursor and quicken their pace, but
    // swerve away just before touching it so they never get stuck on it.
    // Food takes priority: otherwise the cursor at the feeding spot would
    // push fish away before they could reach a flake.
    float curious = 0;
    if (!food_count && pointer.active > .01f) {
        Point to = sub(pointer.pos, p);
        float d = norm(to);
        if (d > .025f && d < .34f) {
            curious = (1 - d / .34f) * pointer.active;
            float lure = curious * (d < .085f ? -.55f : .95f);
            aim = add(aim, mul(unit(to), lure));
        }
    }
    float error = wrap(atan2f(aim.y, aim.x) - fish->heading);
    // Keep the chosen turn direction if the destination is directly behind.
    if (fabsf(error) > 2.65f && fabsf(fish->rate) > .3f)
        error = copysignf(fabsf(error), fish->rate);
    float turn = 1.32f * tanhf(error * 1.18f);
    fish->rate += (turn - fish->rate) * (1 - expf(-3.7f * dt));
    fish->heading = wrap(fish->heading + dt * fish->rate);
    float eager = feeding >= 0 ? .65f + .35f * (1 - fminf(1.f, food_distance / .7f)) : 0.f;
    float speed = fish->cruise / (1 + .31f * fabsf(fish->rate) + 6 * norm(bank));
    speed *= 1 + .35f * curious + .5f * eager;
    fish->speed += (speed - fish->speed) * (1 - expf(-1.9f * dt));
    fish->head = add(p, mul(polar(fish->heading), fish->speed * dt));
    float depth_goal = feeding >= 0 ? fminf(fish->depth_goal, .06f) : fish->depth_goal;
    fish->depth += (depth_goal - fish->depth) * (1 - expf(-.85f * dt));
}

static void pose(int i) {
    Fish *f = &school[i];
    float stride = f->length / BONES;
    Point back = mul(polar(f->heading), -1);
    Point p = f->trail[0] = f->head;
    // A soft bend starts behind the gills and grows into a wide tail sweep.
    float amplitude = .41f + .47f * f->effort;
    for (int j = 0; j <= BONES; j++) {
        float u = (float)j / BONES;
        if (j > 0) {
            Point lag = unit(sub(f->trail[j], f->trail[j - 1]));
            // Limit curvature near the skull; the tail is much more flexible.
            float a = atan2f(back.y, back.x);
            back = polar(a + limit(wrap(atan2f(lag.y, lag.x) - a), .045f + .23f * u));
            f->trail[j] = add(f->trail[j - 1], mul(back, stride));
        }
        float phase = f->beat - 5.56f * u;
        float wave = amplitude * (.071f + .34f * u + .63f * u * u) *
                     (sinf(phase) + .073f * sinf(2 * phase + .81f));
        wave -= .105f * limit(f->rate, 1.f) * sinf(3.14f * u);
        Point dir = polar(atan2f(back.y, back.x) + wave);
        float *joint = joints[i][j];
        joint[0] = p.x;
        joint[1] = p.y;
        joint[2] = dir.x;
        joint[3] = dir.y;
        p = add(p, mul(dir, stride));
    }
    traits[i][0] = f->length;
    traits[i][1] = f->depth;
    traits[i][2] = f->beat;
    traits[i][3] = f->effort;
}

static double elapsed, accumulated;
#include "excursion.h"
static void spawn(void) {
    elapsed = accumulated = 0;
    memset(school, 0, sizeof school);
    reset_events();
    const Point start[FISH] = {{.30f, .49f}, {.49f, .354f}, {.54f, .77f},
                              {.56f, .55f}, {.38f, .20f}};
    const float angle[FISH] = {-1.91f, 2.94f, -3.04f, -2.84f, .16f};
    const float length[FISH] = {.35f, .257f, .208f, .275f, .218f};
    for (int i = 0; i < FISH; i++) {
        Fish *f = &school[i];
        f->head = add(start[i], (Point){between(-.042f, .042f), between(-.042f, .042f)});
        f->heading = angle[i] + between(-.48f, .48f);
        f->speed = between(.075f, .13f);
        f->depth = between(.05f, .4f);
        f->beat = between(-3.14f, 3.14f);
        f->effort = f->speed * 4;
        f->length = length[i];
        for (int j = 0; j <= BONES; j++) {
            float u = (float)j / BONES;
            f->trail[j] =
                sub(f->head, mul(polar(f->heading + u * (i == 0 ? -.49f : .47f)), length[i] * u));
        }
        pose(i);
    }
}
static void advance(double dt) {
    // Fixed integration step keeps paths independent of refresh rate.
    const double tick = 1. / 120;
    accumulated += dt;
    while (accumulated + 1e-10 >= tick) {
        schedule(tick);
        for (int i = 0; i < FISH; i++) {
            Fish *f = &school[i];
            if (trips[i].active)
                travel(f, &trips[i], tick);
            else
                steer(f, tick);
            float thrust = fminf(1.f, 4.85f * f->speed + .15f * fabsf(f->rate));
            f->effort += (thrust - f->effort) * (1 - expf(-4.f * tick));
            f->beat =
                wrap(f->beat + tick * (1.82f + 2.92f * f->effort + fminf(6.f, 6.f * f->speed)));
            pose(i);
        }
        food_step(tick);
        wake();
        elapsed += tick;
        accumulated -= tick;
    }
}
