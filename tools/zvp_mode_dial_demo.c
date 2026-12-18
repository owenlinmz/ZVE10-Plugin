#include "zvp_abi.h"
#include "zvp_core.h"
#include "zvp_mode_dial_driver.h"
#include "zvp_mode_dial_view.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Host demo: the real input mapping, event queue, driver and LVGL view, against a
 * mock camera. The mock imitates the stock behaviour the driver relies on:
 *   - exposure mode and picture profile writes land after SETTER_DELAY_MS;
 *   - the body control changes still/movie/S&Q independently of dial writes.
 * Nothing here talks to a camera. */
enum {
    WIDTH = 640, HEIGHT = 480, STREAM_SIZE = 320, HOST_SHUTTER_KEY = 0x15010020u,
    SETTER_DELAY_MS = 40,
};

static uint32_t draw_buffer[WIDTH * 32];
static uint32_t overlay[WIDTH * HEIGHT];
static unsigned flushed_pixels;

typedef struct {
    uint64_t now;
    uint8_t category;
    int32_t raw;
    int pp;
    bool recording;
    /* in-flight stock operations */
    int32_t raw_target;
    int pp_target;
    uint64_t raw_at;
    uint64_t pp_at;
    unsigned writes;
} mock_camera_t;

typedef struct {
    zvp_mode_dial_driver_t driver;
    zvp_mode_dial_event_queue_t queue;
    zvp_input_state_t input;
    mock_camera_t camera;
    zvp_mode_dial_step_result_t out;
    zvp_mode_dial_view_t view;
    lv_display_t *display;
    FILE *trace;
    bool physical_rocker;
} demo_t;

static const char *mode_name(zvp_mode_dial_mode_t mode)
{
    static const char *const names[] = {"P", "A", "S", "M", "1", "2", "3", "AUTO", "?"};
    return (unsigned)mode < ZVP_DIAL_MODE_COUNT ? names[mode] : names[ZVP_DIAL_MODE_UNKNOWN];
}

static const char *category_name(uint8_t category)
{
    switch (category) {
    case ZVP_DIAL_CATEGORY_STILL: return "still";
    case ZVP_DIAL_CATEGORY_MOVIE: return "movie";
    case ZVP_DIAL_CATEGORY_SQ: return "sq";
    default: return "unknown";
    }
}

static const char *exposure_name(int32_t raw)
{
    zvp_mode_dial_mode_t mode;
    return zvp_mode_dial_mode_from_raw(raw, &mode) ? mode_name(mode) : "?";
}

/* ---- Mock camera --------------------------------------------------------- */

static void camera_advance(mock_camera_t *cam, uint64_t now)
{
    cam->now = now;
    if (cam->raw_at && now >= cam->raw_at) {
        cam->raw = cam->raw_target;
        cam->raw_at = 0;
    }
    if (cam->pp_at && now >= cam->pp_at) {
        cam->pp = cam->pp_target;
        cam->pp_at = 0;
    }
}

static bool cam_read_raw(void *user, int32_t *out)
{
    *out = ((mock_camera_t *)user)->raw;
    return true;
}

static bool cam_apply_raw(void *user, int32_t raw)
{
    mock_camera_t *cam = user;
    cam->raw_target = raw;
    cam->raw_at = cam->now + SETTER_DELAY_MS;
    cam->writes++;
    return true;
}

static bool cam_read_pp(void *user, int *out)
{
    *out = ((mock_camera_t *)user)->pp;
    return true;
}

static bool cam_apply_pp(void *user, int pp)
{
    mock_camera_t *cam = user;
    cam->pp_target = pp;
    cam->pp_at = cam->now + SETTER_DELAY_MS;
    cam->writes++;
    return true;
}

static bool cam_read_category(void *user, uint8_t *out)
{
    *out = ((mock_camera_t *)user)->category;
    return true;
}

/* ---- Driver loop ---------------------------------------------------------- */

static void driver_step(demo_t *demo, uint64_t now)
{
    camera_advance(&demo->camera, now);
    const mock_camera_t *cam = &demo->camera;
    zvp_mode_dial_env_t env = {
        .enabled = true,
        .standby = !cam->recording,
        .interrupted = cam->recording,
        .category = cam->category,
    };
    if (cam->recording || cam->category != demo->driver.env.category)
        zvp_input_set_center_ready(&demo->input, false);
    if (zvp_input_center_tick(&demo->input, now))
        zvp_mode_dial_queue_push(&demo->queue, ZVP_DIAL_EV_OPEN_WHEEL, now);
    zvp_mode_dial_driver_step(&demo->driver, &env, &demo->queue, now, &demo->out);
    /* Same wiring as runtime_step_mode_dial (src/zvp_entry.c). */
    const zvp_mode_dial_phase_t phase = demo->driver.dial.phase;
    zvp_input_set_center_ready(&demo->input, demo->input.dial_center_enabled &&
                              demo->out.ready && !demo->out.visible &&
                              (phase == ZVP_DIAL_HIDDEN || phase == ZVP_DIAL_CONFIRMED));
    demo->input.dial_wheel_active = demo->out.visible && demo->driver.dial.wheel &&
                                    phase == ZVP_DIAL_SELECTING;
    zvp_input_set_mode_dial_ready(&demo->input, demo->out.ready);
    zvp_input_set_mode_dial_visible(&demo->input, demo->out.visible);
    zvp_input_set_mode_dial_applying(&demo->input, phase == ZVP_DIAL_APPLYING);
    if (demo->trace && demo->out.confirmed) {
        fprintf(demo->trace, "%4" PRIu64 " ms  confirmed %s: %s, exposure %s, PP %d\n", now,
                mode_name(demo->driver.dial.candidate), category_name(cam->category),
                exposure_name(cam->raw), cam->pp);
    }
}

static void key(demo_t *demo, uint32_t code, bool pressed, uint64_t now)
{
    uint32_t act = zvp_input_process_key(&demo->input, code, pressed, now);
    if (demo->physical_rocker && (act & (ZVP_ACT_MODE_DIAL_W | ZVP_ACT_MODE_DIAL_T))) {
        /* Interactive W/T uses the same binary path as the physical rocker.
         * Keep the original scripted discrete-detent regression separately. */
        int direction = (act & ZVP_ACT_MODE_DIAL_W) ? -1 : 1;
        zvp_mode_dial_queue_rocker(&demo->queue, direction, pressed, now);
    } else {
        zvp_mode_dial_queue_push_actions(&demo->queue, act, pressed, now);
    }
}

static void lever_stroke(demo_t *demo, int direction, uint64_t now)
{
    uint32_t main = direction < 0 ? ZVP_KEY_ZOOM_W : ZVP_KEY_ZOOM_T;
    uint32_t aux = direction < 0 ? ZVP_KEY_ZOOM_W_AUX : ZVP_KEY_ZOOM_T_AUX;
    key(demo, main, true, now);
    key(demo, aux, true, now + 2);
    key(demo, main, true, now + 8);
    key(demo, main, false, now + 20);
    key(demo, aux, false, now + 22);
}

static void reset(demo_t *demo)
{
    zvp_mode_dial_driver_ops_t ops = {
        cam_read_raw, cam_apply_raw, cam_read_pp, cam_apply_pp,
        cam_read_category, &demo->camera,
    };
    demo->camera = (mock_camera_t){
        .category = ZVP_DIAL_CATEGORY_STILL, .raw = ZVP_EXP_RAW_P, .pp = ZVP_DIAL_PP_OFF,
    };
    zvp_mode_dial_driver_init(&demo->driver, &ops);
    if (demo->physical_rocker) {
        demo->driver.scenes[ZVP_DIAL_AUTO].exposure_raw = ZVP_EXP_CODE_IAUTO;
    }
    zvp_mode_dial_queue_init(&demo->queue);
    zvp_input_init(&demo->input, 0);
    demo->input.dial_center_enabled = demo->physical_rocker;
    zvp_input_set_zoom_map(&demo->input, ZVP_ZOOM_FUNC_MODE_DIAL, ZVP_ZOOM_FUNC_MODE_DIAL);
    demo->out = (zvp_mode_dial_step_result_t){0};
}

/* ---- Rendering ------------------------------------------------------------ */

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *map)
{
    int32_t width = area->x2 - area->x1 + 1;
    size_t row_bytes = (size_t)width * sizeof(uint32_t);
    flushed_pixels += (unsigned)(width * (area->y2 - area->y1 + 1));
    for (int32_t y = area->y1; y <= area->y2; ++y) {
        memcpy(&overlay[y * WIDTH + area->x1], map, row_bytes);
        map += row_bytes;
    }
    lv_display_flush_ready(display);
}

static void preview_pixel(int x, int y, uint8_t rgb[3])
{
    int ridge = 274 + (x - 320) / 12 + ((x / 48) % 2) * 8;
    if (y < ridge) {
        rgb[0] = (uint8_t)(60 + y / 4 + x / 16);
        rgb[1] = (uint8_t)(104 + y / 5 + x / 24);
        rgb[2] = (uint8_t)(122 + y / 5 + x / 24);
    } else {
        int tile = ((x / 24 + y / 24) % 2) * 9;
        rgb[0] = (uint8_t)(83 + x / 16 + tile);
        rgb[1] = (uint8_t)(104 + x / 27 + tile);
        rgb[2] = (uint8_t)(79 + x / 34 + tile);
    }
}

static bool capture(const char *folder, const char *name)
{
    char path[1024];
    int used = snprintf(path, sizeof(path), "%s/%s.ppm", folder, name);
    if (used < 0 || (size_t)used >= sizeof(path)) {
        return false;
    }
    FILE *output = fopen(path, "wb");
    if (!output) {
        perror(path);
        return false;
    }
    fprintf(output, "P6\n%d %d\n255\n", WIDTH, HEIGHT);
    for (int y = 0; y < HEIGHT; ++y) {
        uint8_t row[WIDTH * 3];
        for (int x = 0; x < WIDTH; ++x) {
            uint32_t pixel = overlay[y * WIDTH + x];
            unsigned alpha = pixel >> 24;
            uint8_t *rgb = &row[x * 3];
            preview_pixel(x, y, rgb);
            for (int c = 0; c < 3; ++c) {
                unsigned color = (pixel >> (16 - 8 * c)) & 255u;
                rgb[c] = (uint8_t)((color * alpha + rgb[c] * (255u - alpha) + 127u) / 255u);
            }
        }
        if (fwrite(row, sizeof(row), 1, output) != 1) {
            fclose(output);
            return false;
        }
    }
    return fclose(output) == 0;
}

static void render(demo_t *demo, uint64_t now)
{
    flushed_pixels = 0;
    zvp_mode_dial_view_sync(&demo->view, &demo->driver.dial, now, WIDTH, HEIGHT);
    lv_refr_now(demo->display);
    if (demo->out.visible && getenv("ZVP_DIAL_CHECK_REDRAW")) {
        static uint32_t reference[WIDTH * HEIGHT];
        memcpy(reference, overlay, sizeof(overlay));
        unsigned pixels = flushed_pixels;
        bool standalone = demo->view.standalone, direct = demo->view.direct_draw;
        demo->view.standalone = false;
        lv_obj_invalidate(demo->view.panel);
        lv_refr_now(demo->display);
        for (unsigned i = 0; i < WIDTH*HEIGHT; ++i) {
            if (reference[i] != overlay[i] && ((reference[i] | overlay[i]) >> 24)) {
                fprintf(stderr, "dirty redraw at %" PRIu64 " (%u,%u) %08x != %08x\n",
                        now, i % WIDTH, i / WIDTH, reference[i], overlay[i]);
                exit(1);
            }
        }
        demo->view.standalone = standalone;
        demo->view.direct_draw = direct;
        flushed_pixels = pixels;
    }
}

static bool frame(demo_t *demo, const char *folder, const char *name, uint64_t now)
{
    driver_step(demo, now);
    render(demo, now);
    if (demo->trace) {
        fprintf(demo->trace, "%4" PRIu64 " ms  frame %-22s phase=%u candidate=%s camera=%s/%s/PP%d\n",
                now, name, (unsigned)demo->driver.dial.phase,
                mode_name(demo->driver.dial.candidate), category_name(demo->camera.category),
                exposure_name(demo->camera.raw), demo->camera.pp);
    }
    return capture(folder, name);
}

/* ---- Browser stream --------------------------------------------------------- */

static bool stream_frame(demo_t *demo, uint64_t now)
{
    driver_step(demo, now);
    const mock_camera_t *cam = &demo->camera;
    zvp_mode_dial_reading_t reading = {.active = ZVP_DIAL_MODE_UNKNOWN};
    bool placed = zvp_mode_dial_driver_read(&demo->driver, &reading);
    bool visible = demo->out.visible;
    if (visible) {
        render(demo, now);
        zvp_mode_dial_note_presented(&demo->driver.dial, demo->view.layout.rotation_mdeg, now);
    }
    printf("{\"phase\":%u,\"category\":\"%s\",\"recording\":%u,"
           "\"exposure\":\"%s\",\"pp\":%d,\"active\":\"%s\",\"exact\":%u,"
           "\"candidate\":\"%s\",\"detents\":%" PRIu32 ",\"writes\":%u,"
           "\"wheel\":%u,\"reverse\":%u,\"pixels\":%u,"
           "\"angle_mdeg\":%" PRId32 ",\"moving\":%u,\"direct\":%u,\"size\":%u}\n",
           (unsigned)demo->driver.dial.phase, category_name(cam->category),
           cam->recording ? 1u : 0u, exposure_name(cam->raw), cam->pp,
           placed ? mode_name(reading.active) : "?", placed && reading.exact ? 1u : 0u,
           mode_name(demo->driver.dial.candidate), demo->driver.dial.detents, cam->writes,
           demo->driver.dial.wheel ? 1u : 0u, demo->input.dial_reverse ? 1u : 0u,
           visible ? flushed_pixels : 0u,
           zvp_mode_dial_rotation(&demo->driver.dial, now), demo->driver.dial.moving ? 1u : 0u,
           visible && demo->view.direct_draw ? 1u : 0u, visible ? STREAM_SIZE : 0u);
    if (visible) {
        for (int y = (HEIGHT - STREAM_SIZE) / 2; y < (HEIGHT + STREAM_SIZE) / 2; ++y) {
            const uint32_t *start = &overlay[y * WIDTH + (WIDTH - STREAM_SIZE) / 2];
            if (fwrite(start, sizeof(uint32_t), STREAM_SIZE, stdout) != STREAM_SIZE) {
                return false;
            }
        }
    }
    return fflush(stdout) == 0;
}

static bool interactive(demo_t *demo)
{
    char line[64];
    uint64_t last_time = 0;
    while (fgets(line, sizeof(line), stdin)) {
        uint64_t now;
        char action;
        if (sscanf(line, "%" SCNu64 " %c", &now, &action) != 2) {
            return false;
        }
        if (action == 'r') {
            reset(demo);
            last_time = now;
            continue;
        }
        if (now < last_time) now = last_time;
        last_time = now;
        mock_camera_t *cam = &demo->camera;
        switch (action) {
            case 'i': demo->input.dial_reverse = !demo->input.dial_reverse; break;
            case 'h':
            case 'H': {
                bool down = action == 'h';
                zvp_center_action_t a = zvp_input_center_event(&demo->input,
                    down ? ZVP_EV_ENTER_PRESS : ZVP_EV_ENTER_RELEASE, now);
                if (a == ZVP_CENTER_OPEN)
                    zvp_mode_dial_queue_push(&demo->queue, ZVP_DIAL_EV_OPEN_WHEEL, now);
                else if (a == ZVP_CENTER_PASS)
                    key(demo, ZVP_KEY_ENTER, down, now);
                break;
            }
            case '[':
            case ']':
                if (zvp_input_owns_wheel(&demo->input, ZVP_KEY_DIAL_WHEEL))
                    zvp_mode_dial_queue_wheel(&demo->queue, action == ']' ? 1 : -1, now);
                break;
            case 'w': key(demo, ZVP_KEY_ZOOM_W, true, now); break;
            case 'W': key(demo, ZVP_KEY_ZOOM_W, false, now); break;
            case 't': key(demo, ZVP_KEY_ZOOM_T, true, now); break;
            case 'T': key(demo, ZVP_KEY_ZOOM_T, false, now); break;
            case 'c': key(demo, ZVP_KEY_ENTER, true, now); key(demo, ZVP_KEY_ENTER, false, now); break;
            case 'x': key(demo, ZVP_KEY_MENU, true, now); key(demo, ZVP_KEY_MENU, false, now); break;
            /* Independent body MODE selection for the browser demo. */
            case 'p': cam->category = ZVP_DIAL_CATEGORY_STILL; break;
            case 'v': cam->category = ZVP_DIAL_CATEGORY_MOVIE; break;
            case 'q': cam->category = ZVP_DIAL_CATEGORY_SQ; break;
            case 'e': cam->recording = !cam->recording; break;
            case '.': if (!stream_frame(demo, now)) return false; break;
            default: return false;
        }
    }
    return !ferror(stdin);
}

/* ---- Scripted smoke run ------------------------------------------------------ */

static bool expect(bool condition, const char *what)
{
    if (!condition) {
        fprintf(stderr, "demo check failed: %s\n", what);
    }
    return condition;
}

static bool scripted(demo_t *demo, const char *folder)
{
    printf("Host LVGL renderer, synthetic preview, mock camera (still P, PP off)\n");
    if (!frame(demo, folder, "00-baseline", 0)) return false;

    /* W from P skips the unavailable AUTO and lands at 3. */
    lever_stroke(demo, -1, 20);
    if (!frame(demo, folder, "01-open-w", 42) ||
        !frame(demo, folder, "02-auto-skipped", 200) ||
        !expect(demo->driver.dial.candidate == ZVP_DIAL_MEMORY_3, "AUTO skipped")) {
        return false;
    }
    key(demo, ZVP_KEY_MENU, true, 220);
    key(demo, ZVP_KEY_MENU, false, 230);
    if (!frame(demo, folder, "03-skip-cancelled", 700) ||
        !expect(demo->driver.dial.phase == ZVP_DIAL_HIDDEN && demo->camera.writes == 0,
                "skip demonstration cancelled")) return false;
    driver_step(demo, 1700);

    /* T, T: P -> A -> S, settles 600 ms after release. */
    lever_stroke(demo, 1, 1720);
    lever_stroke(demo, 1, 1800);
    if (!frame(demo, folder, "04-candidate-s", 1900)) return false;
    driver_step(demo, 1822 + ZVP_DIAL_SETTLE_MS);
    if (!frame(demo, folder, "05-applying-s", 1822 + ZVP_DIAL_SETTLE_MS + 5) ||
        !frame(demo, folder, "06-applied-s", 1822 + ZVP_DIAL_SETTLE_MS + 60) ||
        !expect(demo->camera.raw == ZVP_EXP_RAW_S && demo->camera.pp == ZVP_DIAL_PP_OFF,
                "S applied")) {
        return false;
    }
    driver_step(demo, 3000);

    /* Choose S&Q with the body control. The dial leaves it selected. */
    demo->camera.category = ZVP_DIAL_CATEGORY_SQ;
    driver_step(demo, 3010);
    for (int i = 0; i < 3; ++i) {
        lever_stroke(demo, 1, 3020 + 60 * (uint64_t)i); /* S -> M -> 1 -> 2 */
    }
    if (!frame(demo, folder, "07-candidate-2", 3200)) return false;
    key(demo, ZVP_KEY_ENTER, true, 3250);
    key(demo, ZVP_KEY_ENTER, false, 3260);
    if (!frame(demo, folder, "08-applying-m-pp7", 3270)) return false;
    driver_step(demo, 3330); /* M has landed, so the driver can request PP7. */
    if (!frame(demo, folder, "09-sq-m-pp7", 3420) ||
        !expect(demo->camera.category == ZVP_DIAL_CATEGORY_SQ &&
                demo->camera.raw == ZVP_EXP_RAW_M && demo->camera.pp == 7 &&
                demo->driver.dial.phase == ZVP_DIAL_CONFIRMED, "S&Q M, PP7")) {
        return false;
    }
    driver_step(demo, 6000);

    /* W from 2 to 1 sets PP Off, with M and S&Q preserved. */
    lever_stroke(demo, -1, 6020);
    if (!frame(demo, folder, "10-candidate-1", 6200)) return false;
    key(demo, ZVP_KEY_ENTER, true, 6250);
    key(demo, ZVP_KEY_ENTER, false, 6260);
    if (!frame(demo, folder, "11-applying-pp-off", 6270) ||
        !frame(demo, folder, "12-sq-m-pp-off", 6400) ||
        !expect(demo->camera.category == ZVP_DIAL_CATEGORY_SQ &&
                demo->camera.raw == ZVP_EXP_RAW_M && demo->camera.pp == ZVP_DIAL_PP_OFF,
                "S&Q M, PP off")) {
        return false;
    }

    /* MENU cancels a selection without writing. */
    driver_step(demo, 10000);
    unsigned writes = demo->camera.writes;
    lever_stroke(demo, 1, 10020);
    if (!frame(demo, folder, "13-candidate-2", 10100)) return false;
    key(demo, ZVP_KEY_MENU, true, 10150);
    key(demo, ZVP_KEY_MENU, false, 10160);
    if (!frame(demo, folder, "14-cancelled", 10200) ||
        !expect(!demo->out.visible && demo->camera.writes == writes, "cancel")) {
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "Usage: %s EXISTING_OUTPUT_DIRECTORY | --stream\n", argv[0]);
        return EXIT_FAILURE;
    }
    bool stream = strcmp(argv[1], "--stream") == 0;
    static demo_t demo;
    demo.physical_rocker = stream;
    demo.trace = stream ? NULL : stdout;
    reset(&demo);

    lv_init();
    demo.display = lv_display_create(WIDTH, HEIGHT);
    lv_display_set_color_format(demo.display, LV_COLOR_FORMAT_ARGB8888);
    lv_display_set_buffers(demo.display, draw_buffer, NULL, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(demo.display, flush);
    lv_obj_t *screen = lv_display_get_screen_active(demo.display);
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_opa(screen, LV_OPA_TRANSP, 0);
    zvp_mode_dial_view_init(&demo.view, screen);
    demo.view.standalone = stream;
    zvp_mode_dial_view_set_scenes(&demo.view, demo.driver.scenes);

    bool success = stream ? interactive(&demo) : scripted(&demo, argv[1]);
    lv_deinit();
    return success ? EXIT_SUCCESS : EXIT_FAILURE;
}
