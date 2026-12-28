#define _POSIX_C_SOURCE 200809L

#include "gnuchan_crash_notify.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "gnuchan_lang.h"

#define APP_NAME "GnuChan Desktop"
#define VERSION "1.1"
#define MAX_MONITORS 32
#define MAX_MODES 128
#define MAX_PATH 4096
#define MAX_COMMAND_ARGS (MAX_MONITORS * 10 + 2)
#define DEFAULT_COLOR "#0D0512"

typedef struct {
    char name[64];
    char modes[MAX_MODES][32];
    int mode_count;
    char mode[32];
    int x;
    int y;
    char rotation[16];
    bool connected;
    bool enabled;
    bool primary;
} Monitor;

typedef struct {
    char wallpaper[MAX_PATH];
    char wallpaper_mode[16];
    char background_color[8];
    char theme[16];
    Monitor saved[MAX_MONITORS];
    int saved_count;
} Settings;

typedef struct {
    const char *background;
    const char *panel;
    const char *foreground;
    const char *muted;
    const char *accent;
    const char *button;
    const char *border;
    const char *screen;
} Palette;

typedef enum {
    POPUP_NONE,
    POPUP_WALLPAPER_MODE,
    POPUP_BACKGROUND_COLOR,
    POPUP_RESOLUTION,
    POPUP_ROTATION,
} PopupKind;

typedef struct {
    Display *display;
    Window window;
    Pixmap backbuffer;
    Drawable draw_target;
    GC gc;
    XFontStruct *font;
    int width;
    int height;
    Settings settings;
    char config_path[MAX_PATH];
    Monitor monitors[MAX_MONITORS];
    int monitor_count;
    int scroll;
    int focus;
    PopupKind popup;
    int popup_monitor;
    int popup_x;
    int popup_y;
    int popup_width;
    int popup_rows;
    bool dragging;
    int drag_monitor;
    int drag_x;
    int drag_y;
    int drag_monitor_x;
    int drag_monitor_y;
    double layout_scale;
    int layout_left;
    int layout_top;
    char status[256];
    bool status_error;
} App;

static const char *const ROTATIONS[] = {"normal", "left", "right", "inverted"};
static const char *const WALLPAPER_MODES[] = {"fill", "fit", "center", "tile"};

static const Palette PALETTES[] = {
    {"#160D20", "#21102F", "#F5EAFF", "#C2A9D2", "#C77DFF",
     "#392150", "#65427A", "#7B4CA6"},
    {"#171A21", "#20242D", "#E9ECF2", "#AEB5C2", "#62B5E5",
     "#303744", "#414957", "#3A6684"},
    {"#F2F4F8", "#FFFFFF", "#202536", "#5D667A", "#6554C0",
     "#E5E8F0", "#C7CDD9", "#3A6684"},
    {"#202020", "#2B2B2B", "#EEEEEE", "#AAAAAA", "#80BFFF",
     "#404040", "#666666", "#3A6684"},
    {"#161e27", "#27323f", "#ebf0f5", "#a4b4c6", "#55a5ff",
     "#303c4b", "#5e82aa", "#40566f"},
    {"#17231a", "#28382c", "#ebf2ed", "#a5bdab", "#5bd27a",
     "#314435", "#61966f", "#41634a"},
    {"#271e16", "#3f3127", "#f5efeb", "#c6b2a3", "#ff9c52",
     "#4b3b2f", "#aa7e5d", "#6f543f"},
    {"#252214", "#3b3623", "#f4f2e9", "#c1ba9f", "#e7c43c",
     "#47412c", "#a09053", "#695f39"},
    {"#27181a", "#3f292c", "#f5eced", "#c6a7ab", "#ff6678",
     "#4b3235", "#aa666e", "#6f4449"},
    {"#271a20", "#3f2c35", "#f5edf1", "#c6abb7", "#ff78b7",
     "#4b353f", "#aa6e8a", "#6f495b"},
};

static void set_error(char *buffer, size_t size, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, size, format, args);
    va_end(args);
}

static char *trim(char *text)
{
    while (isspace((unsigned char)*text))
        text++;
    char *end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1]))
        *--end = '\0';
    return text;
}

static bool valid_output_name(const char *name)
{
    size_t length = strlen(name);
    if (length == 0 || length >= sizeof(((Monitor *)0)->name))
        return false;
    for (size_t i = 0; i < length; i++) {
        unsigned char ch = (unsigned char)name[i];
        if (!isalnum(ch) && ch != '_' && ch != '.' && ch != ':' && ch != '-')
            return false;
    }
    return true;
}

static bool valid_mode(const char *mode)
{
    int width = 0, height = 0;
    char extra = '\0';
    return sscanf(mode, "%dx%d%c", &width, &height, &extra) == 2 &&
           width > 0 && width <= 99999 && height > 0 && height <= 99999;
}

static bool valid_color(const char *color)
{
    if (strlen(color) != 7 || color[0] != '#')
        return false;
    for (int i = 1; i < 7; i++)
        if (!isxdigit((unsigned char)color[i]))
            return false;
    return true;
}

static bool member_of(const char *value, const char *const values[], size_t count)
{
    for (size_t i = 0; i < count; i++)
        if (strcmp(value, values[i]) == 0)
            return true;
    return false;
}

static void settings_defaults(Settings *settings)
{
    memset(settings, 0, sizeof(*settings));
    strcpy(settings->wallpaper_mode, "fill");
    strcpy(settings->background_color, DEFAULT_COLOR);
    strcpy(settings->theme, "gnuchan");
}

static void get_config_path(char *path, size_t size)
{
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) {
        snprintf(path, size, "%s/gnuchan-desktop/panel.conf", xdg);
        return;
    }
    const char *home = getenv("HOME");
    if (!home || !*home)
        home = "/tmp";
    snprintf(path, size, "%s/.config/gnuchan-desktop/panel.conf", home);
}

static int parse_monitor_value(char *name, char *value, Monitor *monitor,
                               int line_number, char *error, size_t error_size)
{
    char *parts[6];
    char *cursor = value;
    for (int i = 0; i < 6; i++) {
        parts[i] = cursor;
        char *comma = strchr(cursor, ',');
        if (i < 5 && !comma) {
            set_error(error, error_size,
                      "Config line %d: monitor value needs six fields.",
                      line_number);
            return -1;
        }
        if (comma) {
            *comma = '\0';
            cursor = comma + 1;
        } else if (i < 5) {
            return -1;
        }
    }
    if (strchr(parts[5], ',')) {
        set_error(error, error_size,
                  "Config line %d: monitor value has extra fields.", line_number);
        return -1;
    }
    for (int i = 0; i < 6; i++)
        parts[i] = trim(parts[i]);
    if (!valid_output_name(name) ||
        (strcmp(parts[0], "on") != 0 && strcmp(parts[0], "off") != 0) ||
        (strcmp(parts[1], "auto") != 0 && !valid_mode(parts[1])) ||
        !member_of(parts[4], ROTATIONS, 4) ||
        (strcmp(parts[5], "yes") != 0 && strcmp(parts[5], "no") != 0)) {
        set_error(error, error_size, "Config line %d: invalid monitor setting.",
                  line_number);
        return -1;
    }
    char *end_x = NULL, *end_y = NULL;
    errno = 0;
    long x = strtol(parts[2], &end_x, 10);
    long y = strtol(parts[3], &end_y, 10);
    if (errno || !end_x || *end_x || !end_y || *end_y ||
        x < -32768 || x > 32768 || y < -32768 || y > 32768) {
        set_error(error, error_size, "Config line %d: invalid monitor position.",
                  line_number);
        return -1;
    }
    memset(monitor, 0, sizeof(*monitor));
    snprintf(monitor->name, sizeof(monitor->name), "%s", name);
    snprintf(monitor->mode, sizeof(monitor->mode), "%s", parts[1]);
    snprintf(monitor->rotation, sizeof(monitor->rotation), "%s", parts[4]);
    monitor->enabled = strcmp(parts[0], "on") == 0;
    monitor->primary = strcmp(parts[5], "yes") == 0;
    monitor->connected = true;
    monitor->x = (int)x;
    monitor->y = (int)y;
    return 0;
}

static void strip_trailing_comment(char *value)
{
    if (!value || !*value)
        return;
    if (value[0] == '"') {
        char *p = value + 1;
        while (*p) {
            if (*p == '\\' && p[1]) {
                p += 2;
                continue;
            }
            if (*p == '"') {
                p++;
                while (*p == ' ' || *p == '\t')
                    p++;
                if (*p == '#')
                    *p = '\0';
                return;
            }
            p++;
        }
        return;
    }
    for (char *p = value; *p; p++) {
        if (*p == '#') {
            *p = '\0';
            return;
        }
    }
}

static int unquote_config_value(char *value, int line_number,
                                char *error, size_t error_size)
{
    size_t length = strlen(value);
    int starts_quoted = length > 0 && value[0] == '"';
    int ends_quoted = length > 0 && value[length - 1] == '"';
    if (!starts_quoted && !ends_quoted)
        return 0;
    if (!starts_quoted || !ends_quoted || length < 2) {
        set_error(error, error_size,
                  "Config line %d: unmatched quote in value.", line_number);
        return -1;
    }

    char *read = value + 1;
    char *write = value;
    char *end = value + length - 1;
    while (read < end) {
        if (*read == '\\' && read + 1 < end &&
            (read[1] == '"' || read[1] == '\\'))
            read++;
        *write++ = *read++;
    }
    *write = '\0';
    return 0;
}

static int parse_config_text(char *text, Settings *settings,
                             char *error, size_t error_size)
{
    char *seen[128] = {0};
    int seen_count = 0;
    int line_number = 0;
    char *saveptr = NULL;
    for (char *raw = strtok_r(text, "\n", &saveptr); raw;
         raw = strtok_r(NULL, "\n", &saveptr)) {
        line_number++;
        char *line = trim(raw);
        if (!*line || *line == '#')
            continue;
        char *equal = strchr(line, '=');
        if (!equal) {
            set_error(error, error_size, "Config line %d: expected Key=value.",
                      line_number);
            return -1;
        }
        *equal = '\0';
        char *key = trim(line);
        char *value = trim(equal + 1);
        strip_trailing_comment(value);
        value = trim(value);
        if (unquote_config_value(value, line_number, error, error_size) != 0)
            return -1;
        if (!*key || seen_count >= 128) {
            set_error(error, error_size, "Config line %d: invalid key.",
                      line_number);
            return -1;
        }
        for (int i = 0; i < seen_count; i++) {
            if (strcmp(seen[i], key) == 0) {
                set_error(error, error_size, "Config line %d: duplicate key '%s'.",
                          line_number, key);
                return -1;
            }
        }
        seen[seen_count++] = key;
        if (strcmp(key, "wallpaper") == 0) {
            if (strlen(value) >= sizeof(settings->wallpaper)) {
                set_error(error, error_size, "Config line %d: wallpaper path is too long.",
                          line_number);
                return -1;
            }
            snprintf(settings->wallpaper, sizeof(settings->wallpaper), "%s", value);
        } else if (strcmp(key, "background_color") == 0) {
            if (*value && !valid_color(value)) {
                set_error(error, error_size,
                          "Config line %d: background_color must be #RRGGBB.",
                          line_number);
                return -1;
            }
            snprintf(settings->background_color,
                     sizeof(settings->background_color), "%s",
                     *value ? value : DEFAULT_COLOR);
        } else if (strcmp(key, "theme") == 0) {
            /* ThemeColor is controlled globally by GnuChanSettings; keep for compat. */
            snprintf(settings->theme, sizeof(settings->theme), "%s", value);
        } else if (strcmp(key, "wallpaper_mode") == 0) {
            if (!member_of(value, WALLPAPER_MODES, 4)) {
                set_error(error, error_size,
                          "Config line %d: invalid wallpaper_mode.", line_number);
                return -1;
            }
            snprintf(settings->wallpaper_mode,
                     sizeof(settings->wallpaper_mode), "%s", value);
        } else if (strncmp(key, "monitor.", 8) == 0) {
            if (settings->saved_count >= MAX_MONITORS) {
                set_error(error, error_size,
                          "Config line %d: too many monitor entries.",
                          line_number);
                return -1;
            }
            if (parse_monitor_value(key + 8, value,
                                    &settings->saved[settings->saved_count],
                                    line_number, error, error_size) != 0)
                return -1;
            settings->saved_count++;
        } else {
            set_error(error, error_size, "Config line %d: unknown key '%s'.",
                      line_number, key);
            return -1;
        }
    }
    return 0;
}

static int read_config(const char *path, Settings *settings,
                       char *error, size_t error_size)
{
    FILE *file = fopen(path, "r");
    if (!file) {
        if (errno == ENOENT)
            return 0;
        set_error(error, error_size, "Cannot read config '%s': %s",
                  path, strerror(errno));
        return -1;
    }
    char *text = malloc(65537);
    if (!text) {
        fclose(file);
        set_error(error, error_size, "Out of memory reading config.");
        return -1;
    }
    size_t length = fread(text, 1, 65536, file);
    if (ferror(file)) {
        free(text);
        fclose(file);
        set_error(error, error_size, "Error reading config '%s'.", path);
        return -1;
    }
    int too_large = 0;
    if (length == 65536) {
        too_large = fgetc(file) != EOF;
        if (ferror(file)) {
            free(text);
            fclose(file);
            set_error(error, error_size, "Error reading config '%s'.", path);
            return -1;
        }
    }
    if (too_large) {
        free(text);
        fclose(file);
        set_error(error, error_size, "Config file is too large.");
        return -1;
    }
    text[length] = '\0';
    if (fclose(file) != 0) {
        free(text);
        set_error(error, error_size, "Error closing config '%s'.", path);
        return -1;
    }
    int result = parse_config_text(text, settings, error, error_size);
    free(text);
    return result;
}

static int write_config(const char *path, const Settings *settings,
                        const Monitor *monitors, int monitor_count,
                        char *error, size_t error_size)
{
    char directory[MAX_PATH];
    snprintf(directory, sizeof(directory), "%s", path);
    char *slash = strrchr(directory, '/');
    if (slash) {
        *slash = '\0';
        for (char *cursor = directory + 1; ; cursor++) {
            if (*cursor != '/' && *cursor != '\0')
                continue;
            char saved = *cursor;
            *cursor = '\0';
            if (mkdir(directory, 0700) != 0 && errno != EEXIST) {
                set_error(error, error_size,
                          "Cannot create config directory: %s", strerror(errno));
                return -1;
            }
            *cursor = saved;
            if (saved == '\0')
                break;
        }
    }
    char temporary[MAX_PATH + 8];
    if (snprintf(temporary, sizeof(temporary), "%s.new", path) >=
        (int)sizeof(temporary)) {
        set_error(error, error_size, "Config path is too long.");
        return -1;
    }
    FILE *file = fopen(temporary, "w");
    if (!file) {
        set_error(error, error_size, "Cannot write config: %s", strerror(errno));
        return -1;
    }
    (void)fchmod(fileno(file), 0600);
    int failed = fprintf(file,
                         "# GnuChan Desktop panel settings (literal Key=value).\n"
                         "wallpaper=%s\nbackground_color=%s\n"
                         "wallpaper_mode=%s\ntheme=%s\n",
                         settings->wallpaper, settings->background_color,
                         settings->wallpaper_mode, settings->theme) < 0;
    for (int i = 0; !failed && i < monitor_count; i++) {
        const Monitor *m = &monitors[i];
        failed = fprintf(file, "monitor.%s=%s,%s,%d,%d,%s,%s\n",
                         m->name, m->enabled ? "on" : "off",
                         m->mode[0] ? m->mode : "auto", m->x, m->y,
                         m->rotation, m->primary ? "yes" : "no") < 0;
    }
    if (fclose(file) != 0)
        failed = 1;
    if (failed || rename(temporary, path) != 0) {
        int saved_errno = errno;
        unlink(temporary);
        set_error(error, error_size, "Cannot save config '%s': %s",
                  path, strerror(saved_errno));
        return -1;
    }
    return 0;
}

static int run_capture(char *const argv[], char *output, size_t output_size,
                       char *error, size_t error_size)
{
    int pipes[2];
    if (pipe(pipes) != 0) {
        set_error(error, error_size, "Cannot create command pipe: %s",
                  strerror(errno));
        return -1;
    }
    pid_t child = fork();
    if (child < 0) {
        close(pipes[0]);
        close(pipes[1]);
        set_error(error, error_size, "Cannot start command: %s", strerror(errno));
        return -1;
    }
    if (child == 0) {
        close(pipes[0]);
        dup2(pipes[1], STDOUT_FILENO);
        dup2(pipes[1], STDERR_FILENO);
        close(pipes[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(pipes[1]);
    size_t used = 0;
    char chunk[1024];
    ssize_t count;
    while ((count = read(pipes[0], chunk, sizeof(chunk))) > 0) {
        size_t available = output_size > used + 1 ? output_size - used - 1 : 0;
        size_t copy = (size_t)count < available ? (size_t)count : available;
        if (copy) {
            memcpy(output + used, chunk, copy);
            used += copy;
        }
    }
    close(pipes[0]);
    output[used] = '\0';
    int status;
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) {
            set_error(error, error_size, "Cannot wait for command.");
            return -1;
        }
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        set_error(error, error_size, "%s", *output ? output : "Command failed.");
        return -1;
    }
    return 0;
}

static int parse_geometry(const char *detail, int *width, int *height,
                          int *x, int *y)
{
    const char *geometry = detail;
    while (*geometry && !isdigit((unsigned char)*geometry))
        geometry++;
    int first_sign = 1, second_sign = 1, used = 0;
    char sign1, sign2;
    if (sscanf(geometry, "%dx%d%c%d%c%d%n", width, height, &sign1, x,
               &sign2, y, &used) != 6)
        return 0;
    if ((sign1 != '+' && sign1 != '-') || (sign2 != '+' && sign2 != '-'))
        return 0;
    if (sign1 == '-')
        first_sign = -1;
    if (sign2 == '-')
        second_sign = -1;
    *x *= first_sign;
    *y *= second_sign;
    return used > 0;
}

static int query_monitors(Monitor *monitors, int *monitor_count,
                          char *error, size_t error_size)
{
    char output[65536];
    char *argv[] = {"xrandr", "--query", NULL};
    if (run_capture(argv, output, sizeof(output), error, error_size) != 0)
        return -1;
    *monitor_count = 0;
    Monitor *current = NULL;
    char *saveptr = NULL;
    for (char *line = strtok_r(output, "\n", &saveptr); line;
         line = strtok_r(NULL, "\n", &saveptr)) {
        char name[64], state[20], detail[512] = "";
        if (sscanf(line, "%63s %19s %511[^\n]", name, state, detail) >= 2 &&
            (strcmp(state, "connected") == 0 ||
             strcmp(state, "disconnected") == 0)) {
            current = NULL;
            if (strcmp(state, "connected") != 0)
                continue;
            if (!valid_output_name(name) || *monitor_count >= MAX_MONITORS)
                continue;
            current = &monitors[(*monitor_count)++];
            memset(current, 0, sizeof(*current));
            snprintf(current->name, sizeof(current->name), "%s", name);
            strcpy(current->rotation, "normal");
            current->connected = true;
            current->enabled = false;
            current->primary = strstr(detail, "primary") != NULL;
            char *rotation = strchr(detail, '(');
            if (rotation) {
                rotation++;
                for (int i = 0; i < 4; i++)
                    if (strncmp(rotation, ROTATIONS[i], strlen(ROTATIONS[i])) == 0) {
                        strcpy(current->rotation, ROTATIONS[i]);
                        break;
                    }
            }
            int width, height, x, y;
            if (parse_geometry(detail, &width, &height, &x, &y)) {
                snprintf(current->mode, sizeof(current->mode), "%dx%d",
                         width, height);
                current->x = x;
                current->y = y;
                current->enabled = true;
            }
            continue;
        }
        if (current && isspace((unsigned char)line[0])) {
            char mode[32];
            if (sscanf(line, " %31s", mode) == 1 && valid_mode(mode)) {
                bool exists = false;
                for (int i = 0; i < current->mode_count; i++)
                    exists |= strcmp(current->modes[i], mode) == 0;
                if (!exists && current->mode_count < MAX_MODES)
                    snprintf(current->modes[current->mode_count++],
                             sizeof(current->modes[0]), "%s", mode);
            }
        }
    }
    if (*monitor_count == 0) {
        set_error(error, error_size,
                  "xrandr reported no connected monitors in this X11 session.");
        return -1;
    }
    for (int i = 0; i < *monitor_count; i++) {
        Monitor *m = &monitors[i];
        if (!m->mode[0] && m->mode_count)
            snprintf(m->mode, sizeof(m->mode), "%s", m->modes[0]);
    }
    return 0;
}

static void merge_saved(Monitor *monitors, int count, const Settings *settings)
{
    for (int i = 0; i < count; i++) {
        for (int j = 0; j < settings->saved_count; j++) {
            const Monitor *saved = &settings->saved[j];
            if (strcmp(monitors[i].name, saved->name) != 0)
                continue;
            Monitor *m = &monitors[i];
            m->enabled = saved->enabled;
            m->x = saved->x;
            m->y = saved->y;
            m->primary = saved->primary;
            snprintf(m->rotation, sizeof(m->rotation), "%s", saved->rotation);
            if (strcmp(saved->mode, "auto") == 0) {
                snprintf(m->mode, sizeof(m->mode), "auto");
            } else {
                for (int k = 0; k < m->mode_count; k++)
                    if (strcmp(saved->mode, m->modes[k]) == 0)
                        snprintf(m->mode, sizeof(m->mode), "%s", saved->mode);
            }
        }
    }
    bool found_primary = false;
    for (int i = 0; i < count; i++)
        if (monitors[i].enabled && monitors[i].primary)
            found_primary = true;
    if (!found_primary)
        for (int i = 0; i < count; i++)
            if (monitors[i].enabled) {
                monitors[i].primary = true;
                break;
            }
}

static int validate_settings(const Settings *settings, const Monitor *monitors,
                             int count, char *error, size_t error_size)
{
    int enabled = 0, primary = 0;
    if (!member_of(settings->wallpaper_mode, WALLPAPER_MODES, 4) ||
        !valid_color(settings->background_color)) {
        set_error(error, error_size, "Invalid wallpaper mode or color.");
        return -1;
    }
    if (settings->wallpaper[0] && access(settings->wallpaper, R_OK) != 0) {
        set_error(error, error_size, "Wallpaper is not readable: %s",
                  settings->wallpaper);
        return -1;
    }
    for (int i = 0; i < count; i++) {
        const Monitor *m = &monitors[i];
        if (!m->enabled)
            continue;
        enabled++;
        primary += m->primary ? 1 : 0;
        if (strcmp(m->mode, "auto") != 0) {
            bool found = false;
            for (int j = 0; j < m->mode_count; j++)
                found |= strcmp(m->mode, m->modes[j]) == 0;
            if (!found) {
                set_error(error, error_size, "%s: resolution is unavailable.",
                          m->name);
                return -1;
            }
        }
        if (!member_of(m->rotation, ROTATIONS, 4) ||
            m->x < -32768 || m->x > 32768 ||
            m->y < -32768 || m->y > 32768) {
            set_error(error, error_size, "%s: invalid monitor position or rotation.",
                      m->name);
            return -1;
        }
    }
    if (!enabled || primary != 1) {
        set_error(error, error_size,
                  enabled ? "Select exactly one enabled primary monitor."
                          : "Enable at least one connected monitor.");
        return -1;
    }
    return 0;
}

static int normalize_layout(Monitor *monitors, int count,
                            char *error, size_t error_size)
{
    int enabled = 0;
    int min_x = INT_MAX, min_y = INT_MAX;
    for (int i = 0; i < count; i++) {
        if (!monitors[i].enabled)
            continue;
        enabled++;
        if (monitors[i].x < min_x)
            min_x = monitors[i].x;
        if (monitors[i].y < min_y)
            min_y = monitors[i].y;
    }
    if (!enabled)
        return 0;
    for (int i = 0; i < count; i++) {
        if (!monitors[i].enabled)
            continue;
        long x = (long)monitors[i].x - min_x;
        long y = (long)monitors[i].y - min_y;
        if (x > 32768 || y > 32768) {
            set_error(error, error_size,
                      "Monitor layout is too spread out to fit the X11 screen.");
            return -1;
        }
        monitors[i].x = (int)x;
        monitors[i].y = (int)y;
    }
    return 0;
}

static int layout_matches_current(const Monitor *requested, int count,
                                  char *error, size_t error_size)
{
    Monitor current[MAX_MONITORS];
    int current_count = 0;
    if (query_monitors(current, &current_count, error, error_size) != 0)
        return -1;
    if (current_count != count)
        return 0;
    for (int i = 0; i < count; i++) {
        const Monitor *actual = NULL;
        for (int j = 0; j < current_count; j++) {
            if (strcmp(requested[i].name, current[j].name) == 0) {
                actual = &current[j];
                break;
            }
        }
        if (!actual || actual->enabled != requested[i].enabled)
            return 0;
        if (!requested[i].enabled)
            continue;
        if ((strcmp(requested[i].mode, "auto") != 0 &&
             strcmp(actual->mode, requested[i].mode) != 0) ||
            actual->x != requested[i].x || actual->y != requested[i].y ||
            strcmp(actual->rotation, requested[i].rotation) != 0 ||
            actual->primary != requested[i].primary)
            return 0;
    }
    return 1;
}

static int apply_settings(const Settings *settings, Monitor *monitors,
                          int count, char *error, size_t error_size)
{
    if (normalize_layout(monitors, count, error, error_size) != 0)
        return -1;
    if (validate_settings(settings, monitors, count, error, error_size) != 0)
        return -1;
    char *args[MAX_COMMAND_ARGS];
    char positions[MAX_MONITORS][32];
    int n = 0;
    args[n++] = "xrandr";
    for (int i = 0; i < count; i++) {
        const Monitor *m = &monitors[i];
        args[n++] = "--output";
        args[n++] = (char *)m->name;
        if (!m->enabled) {
            args[n++] = "--off";
            continue;
        }
        if (strcmp(m->mode, "auto") == 0) {
            args[n++] = "--auto";
        } else {
            args[n++] = "--mode";
            args[n++] = (char *)m->mode;
        }
        args[n++] = "--pos";
        snprintf(positions[i], sizeof(positions[i]), "%dx%d", m->x, m->y);
        args[n++] = positions[i];
        args[n++] = "--rotate";
        args[n++] = (char *)m->rotation;
        if (m->primary)
            args[n++] = "--primary";
    }
    args[n] = NULL;
    char output[4096];
    int layout_matches = layout_matches_current(
        monitors, count, error, error_size);
    if (layout_matches < 0)
        return -1;
    if (!layout_matches &&
        run_capture(args, output, sizeof(output), error, error_size) != 0)
        return -1;
    if (settings->wallpaper[0]) {
        char *feh_mode = "--bg-fill";
        if (strcmp(settings->wallpaper_mode, "fit") == 0)
            feh_mode = "--bg-max";
        else if (strcmp(settings->wallpaper_mode, "center") == 0)
            feh_mode = "--bg-center";
        else if (strcmp(settings->wallpaper_mode, "tile") == 0)
            feh_mode = "--bg-tile";
        char *feh[] = {"feh", feh_mode, (char *)settings->wallpaper, NULL};
        if (run_capture(feh, output, sizeof(output), error, error_size) != 0)
            return -1;
    } else {
        char *xsetroot[] = {"xsetroot", "-solid",
                            (char *)settings->background_color, NULL};
        if (run_capture(xsetroot, output, sizeof(output), error, error_size) != 0)
            return -1;
    }
    return 0;
}

static void default_wallpaper(char *path, size_t size)
{
    const char *home = getenv("HOME");
    char candidate[MAX_PATH];
    if (home && *home) {
        snprintf(candidate, sizeof(candidate), "%s/.config/GnuChanWM/bg.png", home);
        if (access(candidate, R_OK) == 0) {
            snprintf(path, size, "%s", candidate);
            return;
        }
    }
    const char *candidates[] = {
        "/opt/gnuchanos/assets/bg.png",
        "/usr/share/backgrounds/gnuchanos/bg.png",
        "/usr/share/gnuchanos/assets/bg.png",
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        if (access(candidates[i], R_OK) == 0) {
            snprintf(path, size, "%s", candidates[i]);
            return;
        }
    }
    path[0] = '\0';
}

static unsigned long pixel_for(App *app, const char *hex)
{
    XColor color;
    Colormap cmap = DefaultColormap(app->display, DefaultScreen(app->display));
    if (!XParseColor(app->display, cmap, hex, &color) ||
        !XAllocColor(app->display, cmap, &color))
        return BlackPixel(app->display, DefaultScreen(app->display));
    return color.pixel;
}

static int palette_index(const char *theme)
{
    if (strcmp(theme, "dark") == 0)
        return 1;
    if (strcmp(theme, "light") == 0)
        return 2;
    if (strcmp(theme, "system") == 0)
        return 3;
    if (strcmp(theme, "blue") == 0)
        return 4;
    if (strcmp(theme, "green") == 0)
        return 5;
    if (strcmp(theme, "orange") == 0)
        return 6;
    if (strcmp(theme, "yellow") == 0)
        return 7;
    if (strcmp(theme, "red") == 0)
        return 8;
    if (strcmp(theme, "pink") == 0)
        return 9;
    return 0;
}

static void fill_rect(App *app, int x, int y, int width, int height,
                      const char *color)
{
    XSetForeground(app->display, app->gc, pixel_for(app, color));
    XFillRectangle(app->display, app->draw_target, app->gc, x, y,
                   (unsigned)width, (unsigned)height);
}

static void draw_text(App *app, int x, int y, const char *text,
                      const char *color)
{
    XSetForeground(app->display, app->gc, pixel_for(app, color));
    XDrawString(app->display, app->draw_target, app->gc, x, y, text,
                (int)strlen(text));
}

static void draw_button(App *app, int x, int y, int width, int height,
                        const char *label, const Palette *palette)
{
    fill_rect(app, x, y, width, height, palette->button);
    XSetForeground(app->display, app->gc,
                   pixel_for(app, palette->border));
    XDrawRectangle(app->display, app->draw_target, app->gc, x, y,
                   (unsigned)width, (unsigned)height);
    XSetForeground(app->display, app->gc, pixel_for(app, palette->foreground));
    XDrawLine(app->display, app->draw_target, app->gc, x + 1, y + 1,
              x + width - 2, y + 1);
    XDrawLine(app->display, app->draw_target, app->gc, x + 1, y + 1,
              x + 1, y + height - 2);
    XSetForeground(app->display, app->gc, pixel_for(app, palette->background));
    XDrawLine(app->display, app->draw_target, app->gc, x + 1, y + height - 2,
              x + width - 2, y + height - 2);
    XDrawLine(app->display, app->draw_target, app->gc, x + width - 2, y + 1,
              x + width - 2, y + height - 2);
    draw_text(app, x + 10, y + height / 2 + 5, label, palette->foreground);
}

static void draw_input(App *app, int x, int y, int width, int height,
                       const char *text, bool focused, const Palette *palette)
{
    fill_rect(app, x, y, width, height, palette->panel);
    XSetForeground(app->display, app->gc,
                   pixel_for(app, focused ? palette->accent : palette->border));
    XDrawRectangle(app->display, app->draw_target, app->gc, x, y,
                   (unsigned)width, (unsigned)height);
    char visible[256];
    snprintf(visible, sizeof(visible), "%s", text);
    if (app->font) {
        int char_width = app->font->max_bounds.width;
        if (char_width <= 0)
            char_width = 8;
        int max_chars = (width - 16) / char_width;
        int length = (int)strlen(visible);
        if (max_chars > 3 && length > max_chars)
            memmove(visible, visible + length - max_chars + 3,
                    (size_t)(max_chars - 3 + 1));
    }
    draw_text(app, x + 8, y + height / 2 + 5, visible, palette->foreground);
}

static void monitor_dimensions(const Monitor *monitor, int *width, int *height)
{
    int w = 1280, h = 720;
    if (strcmp(monitor->mode, "auto") == 0 || !valid_mode(monitor->mode)) {
        if (monitor->mode_count && valid_mode(monitor->modes[0]))
            sscanf(monitor->modes[0], "%dx%d", &w, &h);
    } else {
        sscanf(monitor->mode, "%dx%d", &w, &h);
    }
    if (strcmp(monitor->rotation, "left") == 0 ||
        strcmp(monitor->rotation, "right") == 0) {
        int temp = w;
        w = h;
        h = temp;
    }
    *width = w;
    *height = h;
}

static int enabled_count(App *app)
{
    int count = 0;
    for (int i = 0; i < app->monitor_count; i++)
        count += app->monitors[i].enabled ? 1 : 0;
    return count;
}

static void layout_metrics(App *app, double *scale, int *left, int *top)
{
    int min_x = 0, min_y = 0, max_x = 1, max_y = 1;
    bool first = true;
    for (int i = 0; i < app->monitor_count; i++) {
        Monitor *m = &app->monitors[i];
        if (!m->enabled)
            continue;
        int width, height;
        monitor_dimensions(m, &width, &height);
        if (first) {
            min_x = m->x;
            min_y = m->y;
            max_x = m->x + width;
            max_y = m->y + height;
            first = false;
        } else {
            if (m->x < min_x) min_x = m->x;
            if (m->y < min_y) min_y = m->y;
            if (m->x + width > max_x) max_x = m->x + width;
            if (m->y + height > max_y) max_y = m->y + height;
        }
    }
    int layout_w = app->width - 44;
    int layout_h = 146;
    double sx = (double)layout_w / (max_x - min_x > 0 ? max_x - min_x : 1);
    double sy = (double)layout_h / (max_y - min_y > 0 ? max_y - min_y : 1);
    *scale = sx < sy ? sx : sy;
    if (*scale < 0.02)
        *scale = 0.02;
    *left = min_x;
    *top = min_y;
}

static void draw_layout(App *app, const Palette *palette)
{
    int x = 20, y = 216, width = app->width - 40, height = 170;
    fill_rect(app, x, y, width, height, palette->panel);
    XSetForeground(app->display, app->gc, pixel_for(app, palette->border));
    XDrawRectangle(app->display, app->draw_target, app->gc, x, y,
                   (unsigned)width, (unsigned)height);
    if (!enabled_count(app)) {
        draw_text(app, x + 16, y + 32, "Enable a display to preview its layout.",
                  palette->muted);
        return;
    }
    double scale;
    int left, top;
    layout_metrics(app, &scale, &left, &top);
    app->layout_scale = scale;
    app->layout_left = left;
    app->layout_top = top;
    int total_w = 0, total_h = 0;
    for (int i = 0; i < app->monitor_count; i++) {
        Monitor *m = &app->monitors[i];
        if (!m->enabled)
            continue;
        int mw, mh;
        monitor_dimensions(m, &mw, &mh);
        if (m->x - left + mw > total_w) total_w = m->x - left + mw;
        if (m->y - top + mh > total_h) total_h = m->y - top + mh;
    }
    int origin_x = x + (width - (int)(total_w * scale)) / 2;
    int origin_y = y + (height - (int)(total_h * scale)) / 2;
    if (origin_x < x + 8) origin_x = x + 8;
    if (origin_y < y + 8) origin_y = y + 8;
    for (int i = 0; i < app->monitor_count; i++) {
        Monitor *m = &app->monitors[i];
        if (!m->enabled)
            continue;
        int mw, mh;
        monitor_dimensions(m, &mw, &mh);
        int rx = origin_x + (int)((m->x - left) * scale);
        int ry = origin_y + (int)((m->y - top) * scale);
        int rw = (int)(mw * scale);
        int rh = (int)(mh * scale);
        if (rw < 30) rw = 30;
        if (rh < 24) rh = 24;
        fill_rect(app, rx, ry, rw, rh, m->primary ? palette->accent : palette->screen);
        XSetForeground(app->display, app->gc, pixel_for(app, palette->foreground));
        XDrawRectangle(app->display, app->draw_target, app->gc, rx, ry,
                       (unsigned)rw, (unsigned)rh);
        char label[128];
        snprintf(label, sizeof(label), "%s %dx%d%s", m->name, mw, mh,
                 m->primary ? " *" : "");
        draw_text(app, rx + 7, ry + rh / 2, label, palette->foreground);
    }
}

static int popup_item_count(const App *app)
{
    switch (app->popup) {
    case POPUP_WALLPAPER_MODE:
    case POPUP_BACKGROUND_COLOR:
        return 4;
    case POPUP_RESOLUTION:
        if (app->popup_monitor >= 0 &&
            app->popup_monitor < app->monitor_count)
            return app->monitors[app->popup_monitor].mode_count + 1;
        return 0;
    case POPUP_ROTATION:
        return 4;
    case POPUP_NONE:
        return 0;
    }
    return 0;
}

static const char *popup_item_text(const App *app, int item)
{
    switch (app->popup) {
    case POPUP_WALLPAPER_MODE:
        return WALLPAPER_MODES[item];
    case POPUP_BACKGROUND_COLOR: {
        static const char *const colors[] = {
            "#0D0512", "#142536", "#202020", "#FFFFFF"
        };
        return colors[item];
    }
    case POPUP_RESOLUTION:
        if (item == 0)
            return "auto";
        return app->monitors[app->popup_monitor].modes[item - 1];
    case POPUP_ROTATION:
        return ROTATIONS[item];
    case POPUP_NONE:
        break;
    }
    return "";
}

static const char *popup_current_value(const App *app)
{
    switch (app->popup) {
    case POPUP_WALLPAPER_MODE:
        return app->settings.wallpaper_mode;
    case POPUP_BACKGROUND_COLOR:
        return app->settings.background_color;
    case POPUP_RESOLUTION:
        return app->monitors[app->popup_monitor].mode;
    case POPUP_ROTATION:
        return app->monitors[app->popup_monitor].rotation;
    case POPUP_NONE:
        break;
    }
    return "";
}

static void open_popup(App *app, PopupKind kind, int monitor, int x, int y)
{
    app->popup = kind;
    app->popup_monitor = monitor;
    app->popup_width = 170;
    app->popup_rows = popup_item_count(app);
    app->popup_x = x;
    if (app->popup_x + app->popup_width > app->width - 8)
        app->popup_x = app->width - app->popup_width - 8;
    if (app->popup_x < 8)
        app->popup_x = 8;
    int menu_height = app->popup_rows * 25 + 2;
    app->popup_y = y + 32;
    if (app->popup_y + menu_height > app->height - 50)
        app->popup_y = y - menu_height - 4;
    if (app->popup_y < 8)
        app->popup_y = 8;
}

static void draw_popup(App *app, const Palette *palette)
{
    if (app->popup == POPUP_NONE || app->popup_rows == 0)
        return;
    int row_height = 25;
    int height = app->popup_rows * row_height + 2;
    fill_rect(app, app->popup_x, app->popup_y, app->popup_width, height,
              palette->panel);
    XSetForeground(app->display, app->gc, pixel_for(app, palette->accent));
    XDrawRectangle(app->display, app->draw_target, app->gc,
                   app->popup_x, app->popup_y,
                   (unsigned)app->popup_width, (unsigned)height);
    const char *current = popup_current_value(app);
    for (int i = 0; i < app->popup_rows; i++) {
        int row_y = app->popup_y + 1 + i * row_height;
        const char *text = popup_item_text(app, i);
        if (strcmp(current, text) == 0)
            fill_rect(app, app->popup_x + 1, row_y,
                      app->popup_width - 2, row_height, palette->button);
        char label[96];
        snprintf(label, sizeof(label), "%s%s",
                 strcmp(current, text) == 0 ? "> " : "  ", text);
        draw_text(app, app->popup_x + 8, row_y + 17, label,
                  palette->foreground);
    }
}

static void draw(App *app)
{
    const Palette *palette = &PALETTES[palette_index(app->settings.theme)];
    fill_rect(app, 0, 0, app->width, app->height, palette->background);
    fill_rect(app, 8, 8, app->width - 16, 48, palette->panel);
    XSetForeground(app->display, app->gc, pixel_for(app, palette->border));
    XDrawRectangle(app->display, app->draw_target, app->gc, 8, 8,
                   (unsigned)(app->width - 17), 47);
    draw_text(app, 22, 36, "GnuChan Desktop", palette->foreground);
    char version[32];
    snprintf(version, sizeof(version), "v%s", VERSION);
    draw_text(app, 190, 36, version, palette->muted);
    draw_button(app, app->width - 86, 16, 66, 32, "Refresh", palette);

    fill_rect(app, 12, 64, app->width - 24, 126, palette->panel);
    XSetForeground(app->display, app->gc, pixel_for(app, palette->border));
    XDrawRectangle(app->display, app->draw_target, app->gc, 12, 64,
                   (unsigned)(app->width - 25), 125);
    draw_text(app, 22, 78, "Wallpaper path", palette->muted);
    draw_input(app, 22, 86, app->width - 250, 32, app->settings.wallpaper,
               app->focus == 1, palette);
    draw_button(app, app->width - 216, 86, 96, 32, "Default", palette);
    draw_button(app, app->width - 112, 86, 92, 32, "Clear", palette);
    draw_text(app, 22, 142, "Background color", palette->muted);
    draw_input(app, 22, 150, 120, 32, app->settings.background_color,
               app->focus == 2, palette);
    fill_rect(app, 154, 150, 32, 32, app->settings.background_color);
    XSetForeground(app->display, app->gc, pixel_for(app, palette->border));
    XDrawRectangle(app->display, app->draw_target, app->gc, 154, 150, 32, 32);
    draw_button(app, 198, 150, 92, 32, "Color  v", palette);
    char wallpaper_style[64];
    snprintf(wallpaper_style, sizeof(wallpaper_style), "Style: %s",
             app->settings.wallpaper_mode);
    draw_button(app, 302, 150, 125, 32, "Style  v", palette);
    draw_button(app, 439, 150, 110, 32, "Side by side", palette);
    draw_button(app, 561, 150, 110, 32, "Stack down", palette);
    fill_rect(app, 12, 196, app->width - 24, app->height - 252,
              palette->background);
    XSetForeground(app->display, app->gc, pixel_for(app, palette->border));
    XDrawRectangle(app->display, app->draw_target, app->gc, 12, 196,
                   (unsigned)(app->width - 25),
                   (unsigned)(app->height - 253));
    draw_text(app, 22, 204, "Drag screens to position; primary display is marked with *.",
              palette->muted);

    draw_layout(app, palette);
    char monitor_title[96];
    snprintf(monitor_title, sizeof(monitor_title), "Connected monitors (%d)",
             app->monitor_count);
    draw_text(app, 22, 410, monitor_title, palette->accent);
    int visible_rows = (app->height - 470) / 34;
    if (visible_rows < 1)
        visible_rows = 1;
    for (int visible = 0; visible < visible_rows; visible++) {
        int i = app->scroll + visible;
        if (i >= app->monitor_count)
            break;
        Monitor *m = &app->monitors[i];
        int row_y = 420 + visible * 34;
        draw_button(app, 22, row_y, 105, 28,
                    m->enabled ? "[x] Enabled" : "[ ] Disabled", palette);
        draw_text(app, 140, row_y + 19, m->name, palette->foreground);
        char mode[64];
        snprintf(mode, sizeof(mode), "Mode: %s", m->mode);
        draw_button(app, 250, row_y, 130, 28, mode, palette);
        char position[64];
        snprintf(position, sizeof(position), "X %d  Y %d", m->x, m->y);
        draw_text(app, 395, row_y + 19, position, palette->foreground);
        draw_button(app, 510, row_y, 115, 28, m->rotation, palette);
        draw_button(app, 640, row_y, 100, 28,
                    m->primary ? "* Primary" : "Primary", palette);
    }
    if (app->monitor_count > visible_rows)
        draw_text(app, app->width - 130, 410, "Scroll for more",
                  palette->muted);
    int footer_y = app->height - 44;
    fill_rect(app, 18, footer_y - 10, app->width - 36, 1, palette->border);
    draw_text(app, 22, footer_y + 11, app->status,
              app->status_error ? "#FF7272" : palette->muted);
    draw_button(app, app->width - 155, footer_y - 2, 135, 32,
                "Apply and save", palette);
    draw_popup(app, palette);
    XCopyArea(app->display, app->backbuffer, app->window, app->gc,
              0, 0, (unsigned)app->width, (unsigned)app->height, 0, 0);
    XFlush(app->display);
}

static void resize_backbuffer(App *app, int width, int height)
{
    if (width < 1 || height < 1)
        return;
    if (app->backbuffer)
        XFreePixmap(app->display, app->backbuffer);
    app->backbuffer = XCreatePixmap(
        app->display, app->window, (unsigned)width, (unsigned)height,
        (unsigned)DefaultDepth(app->display, DefaultScreen(app->display)));
    app->draw_target = app->backbuffer;
    app->width = width;
    app->height = height;
}

static void set_status(App *app, bool is_error, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(app->status, sizeof(app->status), format, args);
    va_end(args);
    app->status_error = is_error;
}

static void refresh_monitors(App *app)
{
    char error[512] = "";
    if (query_monitors(app->monitors, &app->monitor_count,
                       error, sizeof(error)) != 0) {
        set_status(app, true, "%s", error);
        return;
    }
    merge_saved(app->monitors, app->monitor_count, &app->settings);
    app->scroll = 0;
    set_status(app, false, "Found %d connected display(s).", app->monitor_count);
}

static void arrange(App *app, bool vertical)
{
    int x = 0, y = 0;
    for (int i = 0; i < app->monitor_count; i++) {
        Monitor *m = &app->monitors[i];
        if (!m->enabled)
            continue;
        m->x = x;
        m->y = y;
        int width, height;
        monitor_dimensions(m, &width, &height);
        if (vertical)
            y += height;
        else
            x += width;
    }
}

static int visible_rows(App *app)
{
    int rows = (app->height - 470) / 34;
    return rows < 1 ? 1 : rows;
}

static void apply_and_save(App *app)
{
    char error[512] = "";
    if (validate_settings(&app->settings, app->monitors,
                         app->monitor_count, error, sizeof(error)) != 0) {
        set_status(app, true, "%s", error);
        return;
    }
    if (apply_settings(&app->settings, app->monitors, app->monitor_count,
                       error, sizeof(error)) != 0) {
        set_status(app, true, "%s", error);
        return;
    }
    char config_path[MAX_PATH];
    if (write_config(app->config_path, &app->settings, app->monitors,
                     app->monitor_count, error, sizeof(error)) != 0) {
        set_status(app, true, "%s", error);
        return;
    }
    set_status(app, false, "Settings applied and saved.");
}

static void select_popup_item(App *app, int item)
{
    const char *value = popup_item_text(app, item);
    switch (app->popup) {
    case POPUP_WALLPAPER_MODE:
        snprintf(app->settings.wallpaper_mode,
                 sizeof(app->settings.wallpaper_mode), "%s", value);
        break;
    case POPUP_BACKGROUND_COLOR:
        snprintf(app->settings.background_color,
                 sizeof(app->settings.background_color), "%s", value);
        break;
    case POPUP_RESOLUTION:
        snprintf(app->monitors[app->popup_monitor].mode,
                 sizeof(app->monitors[app->popup_monitor].mode), "%s", value);
        break;
    case POPUP_ROTATION:
        snprintf(app->monitors[app->popup_monitor].rotation,
                 sizeof(app->monitors[app->popup_monitor].rotation), "%s", value);
        break;
    case POPUP_NONE:
        break;
    }
    app->popup = POPUP_NONE;
}

static bool handle_popup_click(App *app, int x, int y)
{
    if (app->popup == POPUP_NONE)
        return false;
    int menu_height = app->popup_rows * 25 + 2;
    if (x >= app->popup_x && x < app->popup_x + app->popup_width &&
        y >= app->popup_y && y < app->popup_y + menu_height) {
        int item = (y - app->popup_y - 1) / 25;
        if (item >= 0 && item < app->popup_rows)
            select_popup_item(app, item);
        return true;
    }
    app->popup = POPUP_NONE;
    return false;
}

static void append_text(char *destination, size_t size, const char *text)
{
    size_t length = strlen(destination);
    if (length < size - 1)
        strncat(destination, text, size - length - 1);
}

static void remove_last_utf8(char *text)
{
    size_t length = strlen(text);
    if (!length)
        return;
    size_t position = length - 1;
    while (position > 0 && ((unsigned char)text[position] & 0xC0) == 0x80)
        position--;
    text[position] = '\0';
}

static void key_input(App *app, XKeyEvent *event)
{
    KeySym symbol;
    char bytes[33];
    int count = XLookupString(event, bytes, sizeof(bytes) - 1, &symbol, NULL);
    char *target = app->focus == 1 ? app->settings.wallpaper
                                   : app->settings.background_color;
    size_t capacity = app->focus == 1 ? sizeof(app->settings.wallpaper)
                                      : sizeof(app->settings.background_color);
    if (symbol == XK_BackSpace || symbol == XK_Delete) {
        remove_last_utf8(target);
    } else if (symbol == XK_Escape || symbol == XK_Return || symbol == XK_KP_Enter) {
        app->focus = 0;
    } else if (symbol == XK_Tab) {
        app->focus = app->focus == 1 ? 2 : 1;
    } else if (count > 0 && isprint((unsigned char)bytes[0])) {
        bytes[count] = '\0';
        append_text(target, capacity, bytes);
    }
}

static void drag_begin(App *app, int x, int y)
{
    if (y < 216 || y > 386 || !enabled_count(app))
        return;
    double scale;
    int left, top;
    layout_metrics(app, &scale, &left, &top);
    int layout_x = 20, layout_y = 216, layout_w = app->width - 40;
    int layout_h = 170;
    int total_w = 1, total_h = 1;
    for (int i = 0; i < app->monitor_count; i++) {
        Monitor *m = &app->monitors[i];
        if (!m->enabled)
            continue;
        int mw, mh;
        monitor_dimensions(m, &mw, &mh);
        if (m->x - left + mw > total_w) total_w = m->x - left + mw;
        if (m->y - top + mh > total_h) total_h = m->y - top + mh;
    }
    int origin_x = layout_x + (layout_w - (int)(total_w * scale)) / 2;
    int origin_y = layout_y + (layout_h - (int)(total_h * scale)) / 2;
    if (origin_x < layout_x + 8) origin_x = layout_x + 8;
    if (origin_y < layout_y + 8) origin_y = layout_y + 8;
    for (int i = 0; i < app->monitor_count; i++) {
        Monitor *m = &app->monitors[i];
        if (!m->enabled)
            continue;
        int mw, mh;
        monitor_dimensions(m, &mw, &mh);
        int rx = origin_x + (int)((m->x - left) * scale);
        int ry = origin_y + (int)((m->y - top) * scale);
        int rw = (int)(mw * scale), rh = (int)(mh * scale);
        if (rw < 30) rw = 30;
        if (rh < 24) rh = 24;
        if (x >= rx && x <= rx + rw && y >= ry && y <= ry + rh) {
            app->dragging = true;
            app->drag_monitor = i;
            app->drag_x = x;
            app->drag_y = y;
            app->drag_monitor_x = m->x;
            app->drag_monitor_y = m->y;
            app->layout_scale = scale;
            return;
        }
    }
}

static void handle_click(App *app, int x, int y)
{
    if (handle_popup_click(app, x, y))
        return;
    if (y >= app->height - 46 && x >= app->width - 165) {
        apply_and_save(app);
        return;
    }
    if (y >= 16 && y < 48 && x >= app->width - 90) {
        refresh_monitors(app);
        return;
    }
    if (y >= 86 && y < 118 && x >= 22 && x < app->width - 250) {
        app->focus = 1;
        return;
    }
    if (y >= 86 && y < 118 && x >= app->width - 224 && x < app->width - 116) {
        default_wallpaper(app->settings.wallpaper, sizeof(app->settings.wallpaper));
        set_status(app, app->settings.wallpaper[0] == '\0',
                   app->settings.wallpaper[0] ? "Default wallpaper selected."
                                              : "No default wallpaper found.");
        return;
    }
    if (y >= 86 && y < 118 && x >= app->width - 116) {
        app->settings.wallpaper[0] = '\0';
        app->focus = 0;
        return;
    }
    if (y >= 150 && y < 182 && x >= 22 && x < 145) {
        app->focus = 2;
        return;
    }
    if (y >= 150 && y < 182 && x >= 198 && x < 290) {
        open_popup(app, POPUP_BACKGROUND_COLOR, -1, 198, 150);
        return;
    }
    if (y >= 150 && y < 182 && x >= 302 && x < 427) {
        open_popup(app, POPUP_WALLPAPER_MODE, -1, 302, 150);
        return;
    }
    if (y >= 150 && y < 182 && x >= 439 && x < 549) {
        arrange(app, false);
        return;
    }
    if (y >= 150 && y < 182 && x >= 561 && x < 671) {
        arrange(app, true);
        return;
    }
    if (y >= 420 && y < app->height - 50) {
        int visible_row = (y - 420) / 34;
        int index = app->scroll + visible_row;
        if (index < 0 || index >= app->monitor_count)
            return;
        Monitor *m = &app->monitors[index];
        if (x >= 22 && x < 127) {
            m->enabled = !m->enabled;
            if (!m->enabled && m->primary) {
                m->primary = false;
                for (int i = 0; i < app->monitor_count; i++)
                    if (app->monitors[i].enabled) {
                        app->monitors[i].primary = true;
                        break;
                    }
            }
        } else if (x >= 250 && x < 380 && m->mode_count) {
            open_popup(app, POPUP_RESOLUTION, index, 250, 420 + visible_row * 34);
        } else if (x >= 510 && x < 625) {
            open_popup(app, POPUP_ROTATION, index, 510, 420 + visible_row * 34);
        } else if (x >= 640 && x < 740 && m->enabled) {
            for (int i = 0; i < app->monitor_count; i++)
                app->monitors[i].primary = i == index;
        } else if (x >= 390 && x < 500) {
            set_status(app, false, "%s: drag the screen preview to set X/Y.", m->name);
        }
    }
}

static void handle_key(App *app, XKeyEvent *event)
{
    KeySym symbol;
    char buffer[8];
    XLookupString(event, buffer, sizeof(buffer), &symbol, NULL);
    if (symbol == XK_Escape) {
        app->focus = 0;
        return;
    }
    if (symbol == XK_Up && app->scroll > 0)
        app->scroll--;
    else if (symbol == XK_Down &&
             app->scroll + visible_rows(app) < app->monitor_count)
        app->scroll++;
    else if (app->focus == 1 || app->focus == 2)
        key_input(app, event);
}

static int run_gui(const char *config_path, Settings *settings)
{
    App app;
    memset(&app, 0, sizeof(app));
    app.settings = *settings;
    int config_length = snprintf(app.config_path, sizeof(app.config_path),
                                 "%s", config_path);
    if (config_length < 0 || config_length >= (int)sizeof(app.config_path))
        return 2;
    app.width = 1000;
    app.height = 760;
    app.layout_scale = 1.0;
    Display *display = XOpenDisplay(NULL);
    if (!display) {
        fprintf(stderr, "%s: cannot connect to X11 display.\n", APP_NAME);
        return 2;
    }
    app.display = display;
    int screen = DefaultScreen(display);
    app.window = XCreateSimpleWindow(display, RootWindow(display, screen),
                                     50, 50, app.width, app.height, 1,
                                     BlackPixel(display, screen),
                                     pixel_for(&app, PALETTES[0].background));
    XStoreName(display, app.window, APP_NAME);
    XSizeHints hints;
    memset(&hints, 0, sizeof(hints));
    hints.flags = PMinSize;
    hints.min_width = 760;
    hints.min_height = 600;
    XSetWMNormalHints(display, app.window, &hints);
    Atom delete_window = XInternAtom(display, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(display, app.window, &delete_window, 1);
    XSelectInput(display, app.window,
                 ExposureMask | KeyPressMask | ButtonPressMask |
                 ButtonReleaseMask | PointerMotionMask | StructureNotifyMask);
    app.gc = XCreateGC(display, app.window, 0, NULL);
    resize_backbuffer(&app, app.width, app.height);
    app.font = XLoadQueryFont(display, "fixed");
    if (app.font)
        XSetFont(display, app.gc, app.font->fid);
    XMapWindow(display, app.window);
    char error[512] = "";
    if (query_monitors(app.monitors, &app.monitor_count,
                       error, sizeof(error)) != 0) {
        set_status(&app, true, "%s", error);
    } else {
        merge_saved(app.monitors, app.monitor_count, settings);
        set_status(&app, false, "Ready. Drag screens to position displays.");
    }
    bool running = true;
    while (running) {
        XEvent event;
        XNextEvent(display, &event);
        switch (event.type) {
        case Expose:
            if (event.xexpose.count == 0)
                draw(&app);
            break;
        case ConfigureNotify:
            {
                int width = event.xconfigure.width;
                int height = event.xconfigure.height;
                XEvent newer;
                while (XCheckTypedWindowEvent(display, app.window,
                                              ConfigureNotify, &newer)) {
                    width = newer.xconfigure.width;
                    height = newer.xconfigure.height;
                }
                if (width > 0 && height > 0 &&
                    (width != app.width || height != app.height)) {
                    resize_backbuffer(&app, width, height);
                    draw(&app);
                }
            }
            break;
        case ButtonPress:
            if (event.xbutton.button == Button4 || event.xbutton.button == Button5) {
                if (event.xbutton.button == Button4 && app.scroll > 0)
                    app.scroll--;
                if (event.xbutton.button == Button5 &&
                    app.scroll + visible_rows(&app) < app.monitor_count)
                    app.scroll++;
            } else if (event.xbutton.button == Button1) {
                if (event.xbutton.y >= 216 && event.xbutton.y <= 386)
                    drag_begin(&app, event.xbutton.x, event.xbutton.y);
                if (!app.dragging)
                    handle_click(&app, event.xbutton.x, event.xbutton.y);
            }
            draw(&app);
            break;
        case MotionNotify:
            while (XPending(display)) {
                XEvent next;
                XPeekEvent(display, &next);
                if (next.type != MotionNotify || next.xmotion.window != event.xmotion.window) break;
                XNextEvent(display, &next);
                event = next;
            }
            if (app.dragging) {
                Monitor *m = &app.monitors[app.drag_monitor];
                double scale = app.layout_scale > 0.02 ? app.layout_scale : 0.02;
                m->x = (int)(((app.drag_monitor_x +
                               (event.xmotion.x - app.drag_x) / scale) / 10.0) + 0.5) * 10;
                m->y = (int)(((app.drag_monitor_y +
                               (event.xmotion.y - app.drag_y) / scale) / 10.0) + 0.5) * 10;
                draw(&app);
            }
            break;
        case ButtonRelease:
            app.dragging = false;
            break;
        case KeyPress:
            handle_key(&app, &event.xkey);
            draw(&app);
            break;
        case ClientMessage:
            if ((Atom)event.xclient.data.l[0] == delete_window)
                running = false;
            break;
        }
    }
    if (app.font)
        XFreeFont(display, app.font);
    if (app.backbuffer)
        XFreePixmap(display, app.backbuffer);
    XFreeGC(display, app.gc);
    XDestroyWindow(display, app.window);
    XCloseDisplay(display);
    (void)config_path;
    return 0;
}


static void apply_system_theme(Settings *settings) {
    typedef struct { const char *name; const char *desktop_theme; const char *bg; } P;
    static const P presets[] = {
        {"Purple","gnuchan","#1a0b2e"},{"Black","dark","#101010"},{"White","light","#ffffff"},
        {"Gray","dark","#101010"},{"Blue","blue","#161e27"},{"Green","green","#17231a"},
        {"Orange","orange","#271e16"},{"Yellow","yellow","#252214"},{"Red","red","#27181a"},{"Pink","pink","#271a20"},
    };
    char sys[1024]; const char *xdg=getenv("XDG_CONFIG_HOME"), *home=getenv("HOME");
    if(xdg&&*xdg) snprintf(sys,sizeof(sys),"%s/GnuChanSettings/system.conf",xdg);
    else if(home&&*home) snprintf(sys,sizeof(sys),"%s/.config/GnuChanSettings/system.conf",home);
    else return;
    FILE *f=fopen(sys,"r"); if(!f) return; char line[512],name[64]="Purple";
    while(fgets(line,sizeof(line),f)){char *q=line; while(*q==' '||*q=='\t')q++; if(strncmp(q,"ThemeColor",10)!=0) continue; char *eq=strchr(q,'='); if(!eq) continue; char *v=eq+1; while(*v==' '||*v=='\t'||*v=='"'||*v=='\'')v++; size_t n=strcspn(v," \t\r\n\"'#;,"); if(n>0&&n<sizeof(name)){memcpy(name,v,n);name[n]='\0';} break;}
    fclose(f);
    for(size_t i=0;i<sizeof(presets)/sizeof(presets[0]);i++){ if(strcmp(presets[i].name,name)!=0) continue;
        snprintf(settings->theme,sizeof(settings->theme),"%s",presets[i].desktop_theme);
        snprintf(settings->background_color,sizeof(settings->background_color),"%s",presets[i].bg);
        return; }
}
int main(int argc, char **argv)
{
    (void)gnuchan_crash_notify_install("GnuChanDesktop");
    gnuchan_lang_init();
    char config_path[MAX_PATH];
    get_config_path(config_path, sizeof(config_path));
    bool check_config = false, apply_saved = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--version") == 0) {
            puts(VERSION);
            return 0;
        }
        if (strcmp(argv[i], "--help") == 0) {
            printf("%s %s\nUsage: GnuChanDesktop [--config FILE] "
                   "[--check-config|--apply-saved]\n", APP_NAME, VERSION);
            return 0;
        }
        if (strcmp(argv[i], "--check-config") == 0)
            check_config = true;
        else if (strcmp(argv[i], "--apply-saved") == 0)
            apply_saved = true;
        else if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
            const char *requested_path = argv[++i];
            int length = snprintf(config_path, sizeof(config_path), "%s",
                                  requested_path);
            if (length < 0 || (size_t)length >= sizeof(config_path)) {
                fprintf(stderr, "%s: config path is too long.\n", APP_NAME);
                return 2;
            }
        }
        else {
            fprintf(stderr, "%s: unknown or incomplete option '%s'.\n",
                    APP_NAME, argv[i]);
            return 2;
        }
    }
    Settings settings;
    settings_defaults(&settings);
    char error[512] = "";
    if (read_config(config_path, &settings, error, sizeof(error)) != 0) {
        fprintf(stderr, "%s: %s\n", APP_NAME, error);
        return 2;
    }
    apply_system_theme(&settings);
    if (check_config) {
        printf("Config OK: %s\n", config_path);
        return 0;
    }
    if (apply_saved) {
        Monitor monitors[MAX_MONITORS];
        int count = 0;
        if (query_monitors(monitors, &count, error, sizeof(error)) != 0) {
            fprintf(stderr, "%s: %s\n", APP_NAME, error);
            return 2;
        }
        merge_saved(monitors, count, &settings);
        if (apply_settings(&settings, monitors, count, error, sizeof(error)) != 0) {
            fprintf(stderr, "%s: %s\n", APP_NAME, error);
            return 2;
        }
        if (write_config(config_path, &settings, monitors, count,
                         error, sizeof(error)) != 0) {
            fprintf(stderr, "%s: %s\n", APP_NAME, error);
            return 2;
        }
        return 0;
    }
    if (!settings.wallpaper[0])
        default_wallpaper(settings.wallpaper, sizeof(settings.wallpaper));
    return run_gui(config_path, &settings);
}
