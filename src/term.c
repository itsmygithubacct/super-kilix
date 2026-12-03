/* Adapter over the shared Kitty framebuffer/keyboard terminal session.  term.c
 * is the only module that includes kitty_terminal_session.h.  It presents the
 * packed RGBA framebuffer render.c produces and funnels keyboard input up to
 * the game.  A failed present latches so a dead terminal ends the play loop. */
#include "super_kilix.h"
#include "kitty_terminal_session.h"

#include "kilix_game_loop.h"

#include <errno.h>
#include <stdlib.h>
#include <unistd.h>

/* A terminal that is still opening its tab can answer the graphics probe
 * late: give it longer, then probe once more, so a late reply still counts
 * instead of ending the game before it starts. */
static int start_terminal(kittyts_session *session, int input_fd,
                          int output_fd, const kittyts_options *options)
{
    kittyts_options patient = *options;
    if (patient.framebuffer.probe_timeout_ms < 3000)
        patient.framebuffer.probe_timeout_ms = 3000;
    if (kittyts_start(session, input_fd, output_fd, &patient) == 0) return 0;
    if (errno != ENOTSUP) return -1;
    return kittyts_start(session, input_fd, output_fd, &patient);
}

static kittyts_session terminal;
static bool presentation_failed;
static kittyin_gamepads pads;
static int stick_x, stick_y, pointer_x;
static bool pad_jump, pad_run, dragging;


bool term_init(int *out_width, int *out_height)
{
    kittyts_options options;
    presentation_failed = false;
    kittyts_session_init(&terminal);
    kittyts_options_init(&options);
    kittyin_gamepads_init(&pads);
    options.mouse_tracking = KITTYIN_MOUSE_TRACKING_DRAG;
    options.pixel_mouse = true;
    options.focus_events = true;
    /* The logical scene is 256x240 (16:15); keep the terminal framebuffer in
     * that neighbourhood so sr_scale_canvas need not distort the aspect. */
    options.framebuffer.min_width = 384;
    options.framebuffer.min_height = 360;
    options.framebuffer.max_width = 1536;
    options.framebuffer.max_height = 1440;
    if (getenv("SUPER_KILIX_SKIP_PROBE"))
        options.framebuffer.probe_graphics = false;
    if (start_terminal(&terminal, STDIN_FILENO, STDOUT_FILENO, &options) != 0)
        return false;
    *out_width = kittyts_width(&terminal);
    *out_height = kittyts_height(&terminal);
    return true;
}

bool term_check_resize(int *out_width, int *out_height)
{
    return kittyts_check_resize(&terminal, out_width, out_height);
}

void term_present(const uint8_t *rgba, int width, int height)
{
    if (!kittyts_present(&terminal, rgba, width, height))
        presentation_failed = true;
}

int term_read_input(void)
{
    if (presentation_failed) {
        errno = EIO;
        return -1;
    }
    kittyin_gamepads_poll(&pads, kilix_game_monotonic_ns() / 1000000);
    kittyin_gamepad_event pad;
    while (kittyin_gamepads_next(&pads, &pad)) {
        if (pad.gamepad != 0) continue;
        if (pad.kind == KITTYIN_GAMEPAD_DISCONNECTED) {
            stick_x = stick_y = 0;
            pad_jump = pad_run = false;
        } else if (pad.kind == KITTYIN_GAMEPAD_AXIS && pad.control < 2) {
            int direction = pad.value > 12000 ? 1 : pad.value < -12000 ? -1 : 0;
            int *axis = pad.control == 0 ? &stick_x : &stick_y;
            if (direction && direction != *axis && !pad.initial && (G.state != GS_PLAYING || G.demo))
                game_handle_key(pad.control == 0 ? (direction > 0 ? KEY_RIGHT : KEY_LEFT) :
                                                   (direction > 0 ? KEY_DOWN : KEY_UP));
            *axis = direction;
        } else if (pad.kind == KITTYIN_GAMEPAD_BUTTON) {
            if (pad.control == 0) pad_jump = pad.value != 0;
            if (pad.control == 4) pad_run = pad.value != 0;
            if (!pad.value || pad.initial) continue;
            if (pad.control == 0) {
                if (G.state == GS_PLAYING && !G.demo) G.player.buffer_tick = (int)G.tick;
                else game_handle_key(KEY_ENTER);
            } else if (pad.control == 1) game_handle_key(G.state == GS_PLAYING ? 'x' : KEY_ESC);
            else if (pad.control == 2) game_handle_key('c');
            else if (pad.control == 7) game_handle_key(G.state == GS_TITLE ? KEY_ENTER : KEY_ESC);
        }
    }
    return kittyts_read_input(&terminal);
}

bool term_next_key_event(kittykb_event *event)
{
    kittyin_event input;
    while (kittyts_next_event(&terminal, &input)) {
        if (input.kind == KITTYIN_EVENT_KEY) {
            *event = input.data.key;
            return true;
        }
        if (input.kind == KITTYIN_EVENT_FOCUS && !input.data.focus.focused) dragging = false;
        if (input.kind != KITTYIN_EVENT_MOUSE) continue;
        kittyin_mouse_event m = input.data.mouse;
        if (m.action == KITTYIN_MOUSE_RELEASE) {
            if (m.button == 1 || m.button == 0) dragging = false;
            continue;
        }
        int w = G.W, h = w * LOGICAL_H / LOGICAL_W;
        if (h > G.H) { h = G.H; w = h * LOGICAL_W / LOGICAL_H; }
        if (w <= 0 || h <= 0) continue;
        int px = m.x - kittyts_origin_x(&terminal) - (G.W-w)/2;
        int py = m.y - kittyts_origin_y(&terminal) - (G.H-h)/2;
        if (px < 0 || py < 0 || px >= w || py >= h) continue;
        pointer_x = px * LOGICAL_W / w;
        if (m.action == KITTYIN_MOUSE_PRESS) {
            if (m.button == 1) dragging = G.state == GS_PLAYING && !G.demo && py * LOGICAL_H / h < 208;
            game_pointer(pointer_x, py * LOGICAL_H / h, m.button);
        }
    }
    return false;
}

bool term_key_down(uint32_t key)
{
    float player_x = G.player.x - G.cam_x + PLAYER_W / 2;
    if (key == KITTYKB_KEY_LEFT && (stick_x < 0 || (dragging && (float)pointer_x < player_x-4))) return true;
    if (key == KITTYKB_KEY_RIGHT && (stick_x > 0 || (dragging && (float)pointer_x > player_x+4))) return true;
    if (key == KITTYKB_KEY_DOWN && stick_y > 0) return true;
    if (key == ' ' && (pad_jump || dragging)) return true;
    if (key == 'k' && pad_run) return true;
    return kittyts_key_down(&terminal, key);
}

bool term_has_release_events(void)
{
    return dragging || stick_x || stick_y || pad_jump || pad_run || kittyts_has_release_events(&terminal);
}

void term_shutdown(void)
{
    kittyin_gamepads_close(&pads);
    kittyts_stop(&terminal);
    presentation_failed = false;
}

void term_emergency_restore(void)
{
    kittyts_emergency_restore(&terminal);
}
