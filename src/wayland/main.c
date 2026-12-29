#include "koi.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    KoiParseResult parsed = koi_parse_options(argc, argv);
    if (parsed == KOI_PARSE_EXIT_OK)
        return 0;
    if (parsed == KOI_PARSE_ERROR)
        return 1;

    if (koi_options.check) {
        koi_connect_desktop(true);
        puts("Required Wayland protocols available. Run koi to test rendering.");
        koi_desktop_shutdown();
        return 0;
    }

    koi_options.debug = getenv("KOI_DEBUG") != NULL;
    fprintf(stderr, "Seed %u, %d fps\n", koi_options.seed, koi_options.fps);
    if (koi_options.image) {
        koi_renderer_snapshot(koi_options.image, koi_options.seconds);
    } else {
        koi_catch_stop();
        koi_cursor_init();
        koi_open_desktop();
        koi_renderer_start();
        koi_run();
    }
    koi_renderer_shutdown();
    koi_cursor_shutdown();
    koi_desktop_shutdown();
    return 0;
}
