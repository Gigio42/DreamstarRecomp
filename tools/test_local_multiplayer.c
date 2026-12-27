// Kirby's local multiplayer: SDL virtual controllers -> the real input bridge -> the npad states the game reads.
// clang -O2 -ffunction-sections -Wl,--gc-sections $(pkg-config --cflags sdl3) tools/test_local_multiplayer.c \
//     $(pkg-config --libs sdl3) -lm -o build/test_local_multiplayer
// (the input entry points it doesn't use are dropped, and what they need with them)
#include <SDL3/SDL.h>
#include "../runtime/hle.h"
#undef HLE_FUNC
#define HLE_FUNC(sym, fn) __attribute__((unused)) static void fn(Cpu *c)
#undef RT_ON_RESET
#define RT_ON_RESET(fn) __attribute__((unused)) static void fn(void)
#include "../runtime/hle/input.c"
#undef NDEBUG
#include <assert.h>

static bool menu;
static uint64_t frame;
static int signals;
bool game_is_kirby(void) { return true; }
bool menu_input_captured(void) { return menu; }
bool menu_is_open(void) { return menu; }
uint64_t renderer_present_count(void) { return frame; }
uint64_t load_save_buttons(void) { return 0; }
void input_note_rstick(int32_t ry) { (void)ry; }
pthread_mutex_t g_klock = PTHREAD_MUTEX_INITIALIZER;
void kernel_signal(KObject *o) { o->signaled = true; signals++; }
KEvent *kernel_create_event_pair(uint32_t *w, uint32_t *r) { *w = *r = 1; return calloc(1, sizeof(KEvent)); }
uint64_t guest_sym(const char *n) { (void)n; return 0; }
void guest_call(Cpu *c, uint64_t a) { (void)c; (void)a; }
Settings g_settings;
uint64_t g_watch_lo, g_watch_hi;
int bind_pad_host(int slot) {  // by position, as the defaults
    static const int h[BIND_PAD_COUNT] = {
        [BIND_A] = SDL_GAMEPAD_BUTTON_EAST, [BIND_B] = SDL_GAMEPAD_BUTTON_SOUTH, [BIND_X] = SDL_GAMEPAD_BUTTON_NORTH,
        [BIND_Y] = SDL_GAMEPAD_BUTTON_WEST, [BIND_LSTICK] = SDL_GAMEPAD_BUTTON_LEFT_STICK, [BIND_RSTICK] = SDL_GAMEPAD_BUTTON_RIGHT_STICK,
        [BIND_L] = SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, [BIND_R] = SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, [BIND_ZL] = PADB_LTRIGGER,
        [BIND_ZR] = PADB_RTRIGGER, [BIND_PLUS] = SDL_GAMEPAD_BUTTON_START, [BIND_MINUS] = SDL_GAMEPAD_BUTTON_BACK,
        [BIND_LEFT] = SDL_GAMEPAD_BUTTON_DPAD_LEFT, [BIND_UP] = SDL_GAMEPAD_BUTTON_DPAD_UP,
        [BIND_RIGHT] = SDL_GAMEPAD_BUTTON_DPAD_RIGHT, [BIND_DOWN] = SDL_GAMEPAD_BUTTON_DPAD_DOWN};
    return h[slot];
}
int16_t g_bind_key[BIND_KEY_COUNT], g_bind_pad[BIND_PAD_COUNT];

static SDL_JoystickID ids[4];
static SDL_Joystick *joy[4];
static void pump(void) { SDL_Event e; SDL_UpdateJoysticks(); while (SDL_PollEvent(&e)) input_handle_event(&e); }
static void attach(int i) {
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD, d.naxes = SDL_GAMEPAD_AXIS_COUNT, d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    ids[i] = SDL_AttachVirtualJoystick(&d);
    assert(ids[i]);
    joy[i] = SDL_OpenJoystick(ids[i]);
    // (triggers rest at the bottom of their range)
    SDL_SetJoystickVirtualAxis(joy[i], SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
    SDL_SetJoystickVirtualAxis(joy[i], SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);
    pump();
}
static void button(int i, int b, bool down) { SDL_SetJoystickVirtualButton(joy[i], b, down); pump(); }
static void stick(int i, int x) { SDL_SetJoystickVirtualAxis(joy[i], SDL_GAMEPAD_AXIS_LEFTX, (Sint16)x); pump(); }
typedef struct { int64_t n; uint64_t b; int32_t lx, ly, rx, ry; uint32_t attr, pad; } State;
static State state(uint32_t id) {
    State s; Cpu c = {0};
    c.x[0] = (uintptr_t)&s, c.x[1] = (uintptr_t)&id;
    hid_state_fullkey(&c);
    return s;
}
static uint64_t style(uint32_t id) { Cpu c = {0}; c.x[0] = (uintptr_t)&id; hid_style_set(&c); return c.x[0]; }
static int failed;
#define CHECK(x) do { if (!(x)) { failed++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
#define SOUTH SDL_GAMEPAD_BUTTON_SOUTH
#define B(x) (1ull << BTN_##x)

int main(void) {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    // only the virtual controllers: the machine's own stay out of it
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "0");
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x0000/0x0000");
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    assert(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD));
    for (uint32_t id = 0; id < 4; id++) {
        uint64_t ev[8];
        Cpu c = {0}; c.x[0] = (uintptr_t)&id, c.x[1] = (uintptr_t)ev;
        hid_bind_style_event(&c);
    }
    for (int i = 0; i < 4; i++) attach(i);
    CHECK(style(0) == 1 && !style(1) && !style(2) && !style(3));  // listed only: nobody has joined

    signals = 0;
    button(2, SOUTH, true);  // the first controller pressed is player 1, whichever is listed first
    CHECK(state(0).b == B(B) && !style(1));
    button(2, SOUTH, false);
    int order[3] = {0, 3, 1};
    for (int p = 1; p < 4; p++) {
        button(order[p - 1], SOUTH, true);
        CHECK(style(p) == 1 && state(p).attr == 1 && state(p).b == B(B));
        CHECK(state(0).b == 0);  // the bug: it was player 1's press
        button(order[p - 1], SOUTH, false);
        CHECK(state(p).b == 0);
    }
    CHECK(signals == 3);

    // all four at once, each its own
    stick(2, -32768), stick(0, 32767);
    button(3, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, true), button(1, SDL_GAMEPAD_BUTTON_EAST, true);
    CHECK(state(0).lx == -32767 && state(1).lx == 32767);
    CHECK(state(2).lx == 32767 && (state(2).b & B(RIGHT)));  // the d-pad walks, as player 1's
    CHECK(state(3).b == B(A) && state(3).lx == 0);
    menu = true;
    CHECK(state(1).lx == 0 && state(3).b == 0 && state(3).attr == 1);
    menu = false;
    stick(2, 0), stick(0, 0);
    button(3, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, false), button(1, SDL_GAMEPAD_BUTTON_EAST, false);

    // a tap between two polls still reaches the game, once
    button(0, SOUTH, true), button(0, SOUTH, false);
    CHECK(state(1).b == B(B));
    frame++;
    CHECK(state(1).b == 0);

    // player 2 leaves and comes back; the others keep their places
    SDL_CloseJoystick(joy[0]), SDL_DetachVirtualJoystick(ids[0]), pump();
    CHECK(!style(1) && state(1).attr == 0 && style(2) == 1 && style(3) == 1);
    attach(0);
    button(0, SOUTH, true);
    CHECK(style(1) == 1 && state(1).b == B(B) && state(0).b == 0);
    button(0, SOUTH, false);
    // player 1's disconnects: nobody else's controller becomes player 1's
    SDL_CloseJoystick(joy[2]), SDL_DetachVirtualJoystick(ids[2]), pump();
    button(3, SOUTH, true);
    CHECK(state(0).b == 0 && state(2).b == B(B));
    button(3, SOUTH, false);
    attach(2);
    button(2, SOUTH, true);
    CHECK(state(0).b == B(B));
    button(2, SOUTH, false);
    puts(failed ? "FAILED" : "PASS: join, separate players, d-pad, menu, taps, reconnect");
    SDL_Quit();
    return failed != 0;
}
