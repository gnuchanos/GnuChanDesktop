#define main gnuchan_desktop_panel_main
#include "../src/gnuchan_desktop_panel.c"
#undef main

int main(void)
{
    char error[256] = "";
    App app = {.width = 900, .height = 700};
    strcpy(app.settings.wallpaper_mode, "fill");
    open_popup(&app, POPUP_WALLPAPER_MODE, -1, 630, 14);
    if (app.popup_rows != 4 || app.popup_x + app.popup_width > app.width) {
        fputs("Wallpaper mode dropdown geometry is invalid.\n", stderr);
        return 1;
    }
    select_popup_item(&app, 1);
    if (strcmp(app.settings.wallpaper_mode, "fit") != 0 ||
        app.popup != POPUP_NONE) {
        fputs("Wallpaper mode dropdown selection failed.\n", stderr);
        return 1;
    }

    app.monitor_count = 1;
    app.monitors[0] = (Monitor){
        .name = "DVI-D-0",
        .mode_count = 2,
    };
    strcpy(app.monitors[0].modes[0], "1920x1080");
    strcpy(app.monitors[0].modes[1], "1280x720");
    strcpy(app.monitors[0].mode, "1920x1080");
    strcpy(app.monitors[0].rotation, "normal");
    open_popup(&app, POPUP_RESOLUTION, 0, 250, 410);
    if (app.popup_rows != 3 ||
        strcmp(popup_item_text(&app, 0), "auto") != 0 ||
        strcmp(popup_item_text(&app, 2), "1280x720") != 0) {
        fputs("Resolution dropdown contents are invalid.\n", stderr);
        return 1;
    }
    select_popup_item(&app, 2);
    if (strcmp(app.monitors[0].mode, "1280x720") != 0) {
        fputs("Resolution dropdown selection failed.\n", stderr);
        return 1;
    }

    Monitor one = {
        .name = "DVI-D-0",
        .enabled = true,
        .x = -710,
        .y = 2330,
    };
    if (normalize_layout(&one, 1, error, sizeof(error)) != 0 ||
        one.x != 0 || one.y != 0) {
        fprintf(stderr, "Single monitor normalization failed: %s (%d,%d)\n",
                error, one.x, one.y);
        return 1;
    }

    Monitor pair[] = {
        {.name = "HDMI-0", .enabled = true, .x = -1920, .y = 0},
        {.name = "DVI-D-0", .enabled = true, .x = 0, .y = 0},
        {.name = "DP-0", .enabled = false, .x = -1200, .y = 400},
    };
    if (normalize_layout(pair, 3, error, sizeof(error)) != 0 ||
        pair[0].x != 0 || pair[1].x != 1920 ||
        pair[0].y != 0 || pair[1].y != 0 ||
        pair[2].x != -1200 || pair[2].y != 400) {
        fprintf(stderr, "Multi-monitor normalization failed: %s\n", error);
        return 1;
    }

    Monitor spread[] = {
        {.name = "left", .enabled = true, .x = -32768},
        {.name = "right", .enabled = true, .x = 32768},
    };
    if (normalize_layout(spread, 2, error, sizeof(error)) == 0) {
        fputs("Unrepresentable monitor layout was accepted.\n", stderr);
        return 1;
    }
    return 0;
}
