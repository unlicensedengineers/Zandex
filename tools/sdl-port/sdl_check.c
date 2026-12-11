/*
 * sdl-check: SDL2 on Zandex, from inside (tools/run-sdl-check.sh drives it).
 * A 400x300 window drawn with SDL's renderer (blue, a yellow square at
 * 50,50), every input event logged, a click on the square adds a green one,
 * half a second of 440 Hz through the audio driver, Escape ends it.
 * Lines go to stdout and /dev/console (the serial log): SDLCHECK ..., SDLEV ...
 */
#include <SDL.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static FILE* console;

static void say(const char* fmt, ...) {
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    printf("%s\n", line);
    fflush(stdout);
    if (console) { fprintf(console, "%s\n", line); fflush(console); }
}

static void draw(SDL_Renderer* r, int clicked) {
    SDL_Rect yellow = {50, 50, 100, 100}, green = {200, 50, 100, 100};
    SDL_SetRenderDrawColor(r, 0x2a, 0x7f, 0xd4, 255);
    SDL_RenderClear(r);
    SDL_SetRenderDrawColor(r, 0xff, 0xcc, 0x00, 255);
    SDL_RenderFillRect(r, &yellow);
    if (clicked) {
        SDL_SetRenderDrawColor(r, 0x22, 0xaa, 0x44, 255);
        SDL_RenderFillRect(r, &green);
    }
    SDL_RenderPresent(r);
}

int main(void) {
    console = fopen("/dev/console", "w");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        say("SDLCHECK init failed: %s", SDL_GetError());
        return 1;
    }
    say("SDLCHECK video=%s audio=%s", SDL_GetCurrentVideoDriver(), SDL_GetCurrentAudioDriver());
    SDL_DisplayMode mode;
    if (SDL_GetDesktopDisplayMode(0, &mode) == 0) say("SDLCHECK display %dx%d", mode.w, mode.h);

    SDL_Window* win = SDL_CreateWindow("SDL check", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 400, 300,
                                       SDL_WINDOW_RESIZABLE);
    if (!win) { say("SDLCHECK window failed: %s", SDL_GetError()); return 1; }
    SDL_Renderer* ren = SDL_CreateRenderer(win, -1, 0);
    if (!ren) { say("SDLCHECK renderer failed: %s", SDL_GetError()); return 1; }
    SDL_RendererInfo info;
    SDL_GetRendererInfo(ren, &info);
    int clicked = 0;
    draw(ren, clicked);
    say("SDLCHECK drawn renderer=%s", info.name);

    /* Sound: one second queued, playing; checked half-way. */
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    Uint32 queued = 0, audio_at = 0;
    if (!dev) {
        say("SDLCHECK audio open failed: %s", SDL_GetError());
    } else {
        static Sint16 tone[44100 * 2];
        for (int i = 0; i < 44100; ++i) {
            Sint16 v = (Sint16)(8000 * sin(2 * M_PI * 440 * i / 44100.0));
            tone[2 * i] = tone[2 * i + 1] = v;
        }
        SDL_QueueAudio(dev, tone, sizeof tone);
        queued = SDL_GetQueuedAudioSize(dev);
        SDL_PauseAudioDevice(dev, 0);
        audio_at = SDL_GetTicks() + 600;
        say("SDLCHECK audio opened %d Hz, %d channels, queued %u", have.freq, have.channels, queued);
    }

    Uint32 end = SDL_GetTicks() + 180000;
    int running = 1;
    while (running && SDL_GetTicks() < end) {
        SDL_Event e;
        if (audio_at && SDL_GetTicks() >= audio_at) {
            Uint32 left = SDL_GetQueuedAudioSize(dev);
            say("SDLCHECK audio %s: %u of %u bytes left", left < queued ? "plays" : "stuck", left, queued);
            audio_at = 0;
        }
        if (!SDL_WaitEventTimeout(&e, 100)) continue;
        switch (e.type) {
        case SDL_KEYDOWN:
            say("SDLEV keydown %s key=%s mod=%x repeat=%d", SDL_GetScancodeName(e.key.keysym.scancode),
                SDL_GetKeyName(e.key.keysym.sym), e.key.keysym.mod, e.key.repeat);
            if (e.key.keysym.sym == SDLK_ESCAPE) running = 0;
            break;
        case SDL_KEYUP:
            say("SDLEV keyup %s", SDL_GetScancodeName(e.key.keysym.scancode));
            break;
        case SDL_TEXTINPUT:
            say("SDLEV text %s", e.text.text);
            break;
        case SDL_MOUSEBUTTONDOWN:
            say("SDLEV button %d down at %d,%d", e.button.button, e.button.x, e.button.y);
            if (e.button.button == SDL_BUTTON_LEFT && e.button.x >= 50 && e.button.x < 150 && e.button.y >= 50 &&
                e.button.y < 150) {
                clicked = 1;
                draw(ren, clicked);
                say("SDLCHECK clicked the square");
            }
            break;
        case SDL_MOUSEBUTTONUP:
            say("SDLEV button %d up", e.button.button);
            break;
        case SDL_MOUSEWHEEL:
            say("SDLEV wheel %d", e.wheel.y);
            break;
        case SDL_WINDOWEVENT:
            if (e.window.event == SDL_WINDOWEVENT_RESIZED || e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                say("SDLEV resized %dx%d", e.window.data1, e.window.data2);
                draw(ren, clicked);
            } else if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                say("SDLEV focus");
            } else if (e.window.event == SDL_WINDOWEVENT_EXPOSED) {
                draw(ren, clicked);
            }
            break;
        case SDL_QUIT:
            say("SDLEV quit");
            running = 0;
            break;
        default:
            break;
        }
    }
    if (dev) SDL_CloseAudioDevice(dev);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    say("SDLCHECK bye");
    return 0;
}
