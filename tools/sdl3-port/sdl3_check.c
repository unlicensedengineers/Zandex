/* A quick SDL3 smoke test for Zandex (tools/build-sdl3.sh builds it): the
 * video and audio drivers' names, a window filled through
 * SDL_GetWindowSurface, then a GL window's context and clear colour read
 * back. Lines go to stdout and /dev/console: SDL3CHECK ... */
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <stdarg.h>
#include <stdio.h>

static FILE *console;

static void say(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    printf("SDL3CHECK %s\n", line);
    fflush(stdout);
    if (console) {
        fprintf(console, "SDL3CHECK %s\n", line);
        fflush(console);
    }
}

int main(void)
{
    console = fopen("/dev/console", "w");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        say("init failed: %s", SDL_GetError());
        return 1;
    }
    say("version %d video=%s audio=%s", SDL_GetVersion(), SDL_GetCurrentVideoDriver(),
        SDL_GetCurrentAudioDriver());

    SDL_Window *w = SDL_CreateWindow("SDL3 check", 320, 240, 0);
    if (!w) { say("window failed: %s", SDL_GetError()); return 1; }
    SDL_Surface *s = SDL_GetWindowSurface(w);
    if (!s) { say("surface failed: %s", SDL_GetError()); return 1; }
    SDL_FillSurfaceRect(s, NULL, SDL_MapSurfaceRGB(s, 0xff, 0x80, 0x00));
    say("surface %dx%d ok=%d", s->w, s->h, SDL_UpdateWindowSurface(w));
    SDL_Delay(500);
    SDL_DestroyWindow(w);

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    w = SDL_CreateWindow("SDL3 GL check", 320, 240, SDL_WINDOW_OPENGL);
    if (!w) { say("gl window failed: %s", SDL_GetError()); return 1; }
    SDL_GLContext c = SDL_GL_CreateContext(w);
    if (!c) { say("gl context failed: %s", SDL_GetError()); return 1; }
    void (*clearColor)(float, float, float, float) = (void (*)(float, float, float, float))SDL_GL_GetProcAddress("glClearColor");
    void (*clear)(unsigned) = (void (*)(unsigned))SDL_GL_GetProcAddress("glClear");
    void (*readPixels)(int, int, int, int, unsigned, unsigned, void *) =
        (void (*)(int, int, int, int, unsigned, unsigned, void *))SDL_GL_GetProcAddress("glReadPixels");
    const unsigned char *(*getString)(unsigned) = (const unsigned char *(*)(unsigned))SDL_GL_GetProcAddress("glGetString");
    say("gl version=%s", getString ? (const char *)getString(GL_VERSION) : "?");
    unsigned char px[4] = {0};
    for (int i = 0; i < 3; i++) {
        clearColor(0.0f, 0.5f, 1.0f, 1.0f);
        clear(GL_COLOR_BUFFER_BIT);
        if (i == 2) readPixels(160, 120, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        SDL_GL_SwapWindow(w);
    }
    say("gl centre=%02x%02x%02x", px[0], px[1], px[2]);
    SDL_GL_DestroyContext(c);
    SDL_DestroyWindow(w);
    SDL_Quit();
    say("bye");
    return 0;
}
