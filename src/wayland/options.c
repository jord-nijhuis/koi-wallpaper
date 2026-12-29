#include "koi.h"
#include <getopt.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <time.h>

#ifndef KOI_GRID
#define KOI_GRID 160
#endif

KoiOptions koi_options;

enum {
    OPT_CHECK = 1000,
    OPT_SIZE,
    OPT_GRID,
    OPT_OUTPUT,
    OPT_FPS,
    OPT_SQUARE_ONLY,
    OPT_NO_CURSOR,
    OPT_SEED,
    OPT_STATS,
    OPT_SNAPSHOT,
    OPT_SECONDS,
    OPT_DESKTOP,
};

static const struct option long_options[] = {
    {"check", no_argument, NULL, OPT_CHECK},
    {"size", required_argument, NULL, OPT_SIZE},
    {"grid", required_argument, NULL, OPT_GRID},
    {"output", required_argument, NULL, OPT_OUTPUT},
    {"fps", required_argument, NULL, OPT_FPS},
    {"square-only", no_argument, NULL, OPT_SQUARE_ONLY},
    {"no-cursor", no_argument, NULL, OPT_NO_CURSOR},
    {"seed", required_argument, NULL, OPT_SEED},
    {"stats", no_argument, NULL, OPT_STATS},
    {"snapshot", required_argument, NULL, OPT_SNAPSHOT},
    {"seconds", required_argument, NULL, OPT_SECONDS},
    {"desktop", required_argument, NULL, OPT_DESKTOP},
    {"help", no_argument, NULL, 'h'},
    {NULL, 0, NULL, 0},
};

void koi_print_help(FILE *out) {
    fputs("Koi | Live Wayland wallpaper\n\n"
          "  koi --check          Check Wayland protocols without opening a surface\n"
          "  koi [options]        Start the wallpaper, press Ctrl+C to stop\n\n"
          "  --size N             Square side for --square-only / snapshots, 120..2160\n"
          "  --grid N             Max simulation cells along pond height, 32..512 (default 160)\n"
          "  --output NAME        Restrict the pond to one output by name or index\n"
          "  --fps N              Frame cap, 10..120 (default 60)\n"
          "  --square-only        Keep the existing background around the pond\n"
          "  --no-cursor          Disable cursor ripples and fish curiosity\n"
          "  --seed N             Repeat a swim pattern (default random)\n"
          "  --stats              Report frame rate and client CPU use on exit\n\n"
          "  --snapshot FILE      Save a PNG (default 720x720 physical pixels) and exit\n"
          "  --seconds N          Simulate 0..600 seconds before the snapshot\n"
          "  --desktop WxH        Include the surrounding canvas in the snapshot\n"
          "  -h, --help           Show this help\n",
          out);
}

static unsigned number(const char *arg, unsigned min, unsigned max) {
    char *end;
    unsigned long v = strtoul(arg, &end, 10);
    if (end == arg || *end || v < min || v > max)
        koi_die("Invalid numeric argument. See --help.");
    return (unsigned)v;
}

static void defaults(void) {
    memset(&koi_options, 0, sizeof koi_options);
    koi_options.size = 480;
    koi_options.fps = 60;
    koi_options.grid_cap = KOI_GRID;
    koi_options.width = koi_options.height = 720;
    koi_options.cursor_enabled = true;
    if (getrandom(&koi_options.seed, sizeof koi_options.seed, 0) !=
        sizeof koi_options.seed)
        koi_options.seed = (uint32_t)time(NULL);
}

KoiParseResult koi_parse_options(int argc, char **argv) {
    defaults();
    opterr = 0;
    optind = 1;
    for (;;) {
        int option = getopt_long(argc, argv, ":h", long_options, NULL);
        if (option == -1)
            break;
        switch (option) {
        case 'h':
            koi_print_help(stdout);
            return KOI_PARSE_EXIT_OK;
        case OPT_CHECK:
            koi_options.check = true;
            break;
        case OPT_SIZE:
            koi_options.size = (int)number(optarg, 120, 2160);
            break;
        case OPT_GRID:
            koi_options.grid_cap = (int)number(optarg, 32, 512);
            break;
        case OPT_OUTPUT:
            koi_options.target_output = optarg;
            break;
        case OPT_FPS:
            koi_options.fps = (int)number(optarg, 10, 120);
            break;
        case OPT_SQUARE_ONLY:
            koi_options.square_only = true;
            break;
        case OPT_NO_CURSOR:
            koi_options.cursor_enabled = false;
            break;
        case OPT_SEED:
            koi_options.seed = number(optarg, 0, UINT32_MAX);
            break;
        case OPT_STATS:
            koi_options.stats = true;
            break;
        case OPT_SNAPSHOT:
            koi_options.image = optarg;
            break;
        case OPT_SECONDS:
            koi_options.seconds = number(optarg, 0, 600);
            break;
        case OPT_DESKTOP: {
            char extra;
            if (sscanf(optarg, "%dx%d%c", &koi_options.width, &koi_options.height, &extra) != 2 ||
                koi_options.width < 120 || koi_options.height < 120 ||
                koi_options.width > 8192 || koi_options.height > 8192)
                koi_die("Use --desktop WIDTHxHEIGHT with --snapshot.");
            koi_options.desktop_snapshot = true;
            break;
        }
        case ':':
            fprintf(stderr, "koi: option requires an argument\n");
            koi_print_help(stderr);
            return KOI_PARSE_ERROR;
        case '?':
        default:
            koi_print_help(stdout);
            return KOI_PARSE_ERROR;
        }
    }
    if (optind < argc) {
        koi_print_help(stdout);
        return KOI_PARSE_ERROR;
    }
    if (koi_options.desktop_snapshot && !koi_options.image)
        koi_die("--desktop requires --snapshot.");
    if (koi_options.seconds && !koi_options.image)
        koi_die("--seconds requires --snapshot.");
    return KOI_PARSE_OK;
}
