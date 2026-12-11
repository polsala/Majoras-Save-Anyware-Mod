// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

/* Disposable Linux input fixture. Build against the SDL2 headers used by the runtime. */
#include <SDL.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SDL_Joystick* joystick;
static Uint32 last_poll;
static char last_input[32];

static void poll_controller(const char* path) {
    if (!joystick) {
        const int index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
                                                    SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
        joystick = index >= 0 ? SDL_JoystickOpen(index) : NULL;
        if (!joystick) {
            fprintf(stderr, "Virtual controller setup failed: %s\n", SDL_GetError());
            return;
        }
    }

    const Uint32 now = SDL_GetTicks();
    if (now == last_poll) return;
    last_poll = now;
    FILE* state = fopen(path, "r");
    if (!state) return;
    char input[sizeof(last_input)] = {0};
    const int read = fscanf(state, "%31s", input);
    fclose(state);
    if (read != 1 || strcmp(input, last_input) == 0) return;
    strcpy(last_input, input);

    const int turn_left = strcmp(input, "turn-left") == 0;
    const int turn_right = strcmp(input, "turn-right") == 0;
    const int turn_back = strcmp(input, "turn-back") == 0;
    const int save = strcmp(input, "save") == 0 || turn_left || turn_right || turn_back;
    const int load = strcmp(input, "load") == 0;
    const int manager = strcmp(input, "manager") == 0;
    const int cancel = strcmp(input, "cancel") == 0;
    const int ambiguous = strcmp(input, "ambiguous") == 0;
    const int held = save || load || manager || cancel || ambiguous;
    SDL_JoystickSetVirtualButton(joystick, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, held);
    SDL_JoystickSetVirtualAxis(joystick, SDL_CONTROLLER_AXIS_TRIGGERLEFT, held ? 32767 : -32768);
    SDL_JoystickSetVirtualButton(joystick, SDL_CONTROLLER_BUTTON_DPAD_RIGHT, save || ambiguous);
    SDL_JoystickSetVirtualButton(joystick, SDL_CONTROLLER_BUTTON_DPAD_DOWN, load || strcmp(input, "down") == 0);
    SDL_JoystickSetVirtualButton(joystick, SDL_CONTROLLER_BUTTON_DPAD_UP, manager || ambiguous);
    SDL_JoystickSetVirtualButton(joystick, SDL_CONTROLLER_BUTTON_DPAD_LEFT, cancel);
    const int stick_x = turn_left ? -6200 : turn_right ? 6200 : strcmp(input, "walk") == 0 ? 24000 : 0;
    SDL_JoystickSetVirtualAxis(joystick, SDL_CONTROLLER_AXIS_LEFTX, stick_x);
    SDL_JoystickSetVirtualAxis(joystick, SDL_CONTROLLER_AXIS_LEFTY, turn_back ? 6200 : 0);
}

int SDL_PollEvent(SDL_Event* event) {
    static int (*real_poll)(SDL_Event*);
    if (!real_poll) real_poll = (int (*)(SDL_Event*))dlsym(RTLD_NEXT, "SDL_PollEvent");
    const char* path = getenv("SA_TEST_PAD_STATE");
    if (path && SDL_WasInit(SDL_INIT_GAMECONTROLLER)) poll_controller(path);
    return real_poll(event);
}
