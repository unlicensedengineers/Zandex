/*
 * sdl-gl-check: SDL2's OpenGL on Zandex, from inside (tools/run-sdl-check.sh
 * with SDL_GL=1 drives it). Three 240x180 windows, each drawn through Mesa's
 * EGL on the InstantOS platform (softpipe in QEMU, the GPU on a PC):
 *   es2       an OpenGL ES 2.0 context: cleared blue, a red triangle by shader
 *   gl        a desktop OpenGL compatibility context: cleared yellow, a green
 *             triangle with glBegin (functions through SDL_GL_GetProcAddress)
 *   renderer  SDL's opengles2 renderer: magenta with a white square
 * Each reads its centre and corner back (glReadPixels) and says what it got,
 * then all three are presented again every 500 ms until Escape.
 * Lines go to stdout and /dev/console (the serial log): SDLGL ...
 */
#include <SDL.h>
#include <SDL_opengl.h>
#include <SDL_opengles2.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static FILE* console;

static void say(const char* fmt, ...) {
    char line[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    printf("%s\n", line);
    fflush(stdout);
    if (console) { fprintf(console, "%s\n", line); fflush(console); }
}

enum { W = 240, H = 180 };

/* The functions both contexts use, looked up per context. */
typedef struct {
    void (*Viewport)(GLint, GLint, GLsizei, GLsizei);
    void (*ClearColor)(GLfloat, GLfloat, GLfloat, GLfloat);
    void (*Clear)(GLbitfield);
    void (*ReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
    void (*Finish)(void);
    const GLubyte* (*GetString)(GLenum);
} Common;

static int load_common(Common* c) {
#define L(name) if (!(*(void**)&c->name = SDL_GL_GetProcAddress("gl" #name))) { say("SDLGL missing gl" #name); return 0; }
    L(Viewport) L(ClearColor) L(Clear) L(ReadPixels) L(Finish) L(GetString)
#undef L
    return 1;
}

static void report(const char* what, Common* c) {
    unsigned char mid[4] = {0}, corner[4] = {0};
    c->Finish();
    c->ReadPixels(W / 2, H / 2 - 10, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, mid);
    c->ReadPixels(2, 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, corner);
    say("SDLGL %s centre=%02x%02x%02x corner=%02x%02x%02x", what, mid[0], mid[1], mid[2], corner[0], corner[1],
        corner[2]);
}

/* ---- es2 ---- */

static const char* kVertex =
    "attribute vec2 p;\n"
    "void main() { gl_Position = vec4(p, 0.0, 1.0); }\n";
static const char* kFragment =
    "precision mediump float;\n"
    "void main() { gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }\n";

typedef struct {
    Common c;
    GLuint (*CreateShader)(GLenum);
    void (*ShaderSource)(GLuint, GLsizei, const GLchar* const*, const GLint*);
    void (*CompileShader)(GLuint);
    GLuint (*CreateProgram)(void);
    void (*AttachShader)(GLuint, GLuint);
    void (*BindAttribLocation)(GLuint, GLuint, const GLchar*);
    void (*LinkProgram)(GLuint);
    void (*GetProgramiv)(GLuint, GLenum, GLint*);
    void (*UseProgram)(GLuint);
    void (*VertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);
    void (*EnableVertexAttribArray)(GLuint);
    void (*DrawArrays)(GLenum, GLint, GLsizei);
} Es2;

static int es2_load(Es2* g) {
    if (!load_common(&g->c)) return 0;
#define L(name) if (!(*(void**)&g->name = SDL_GL_GetProcAddress("gl" #name))) { say("SDLGL missing gl" #name); return 0; }
    L(CreateShader) L(ShaderSource) L(CompileShader) L(CreateProgram) L(AttachShader) L(BindAttribLocation)
    L(LinkProgram) L(GetProgramiv) L(UseProgram) L(VertexAttribPointer) L(EnableVertexAttribArray) L(DrawArrays)
#undef L
    return 1;
}

static void es2_draw(Es2* g) {
    static const GLfloat tri[] = {-0.6f, -0.6f, 0.6f, -0.6f, 0.0f, 0.7f};
    g->c.Viewport(0, 0, W, H);
    g->c.ClearColor(0.0f, 0.5f, 1.0f, 1.0f);
    g->c.Clear(GL_COLOR_BUFFER_BIT);
    g->VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, tri);
    g->EnableVertexAttribArray(0);
    g->DrawArrays(GL_TRIANGLES, 0, 3);
}

/* ---- gl ---- */

typedef struct {
    Common c;
    void (*Begin)(GLenum);
    void (*End)(void);
    void (*Color3ub)(GLubyte, GLubyte, GLubyte);
    void (*Vertex2f)(GLfloat, GLfloat);
} Gl;

static int gl_load(Gl* g) {
    if (!load_common(&g->c)) return 0;
#define L(name) if (!(*(void**)&g->name = SDL_GL_GetProcAddress("gl" #name))) { say("SDLGL missing gl" #name); return 0; }
    L(Begin) L(End) L(Color3ub) L(Vertex2f)
#undef L
    return 1;
}

static void gl_draw(Gl* g) {
    g->c.Viewport(0, 0, W, H);
    g->c.ClearColor(1.0f, 0.8f, 0.0f, 1.0f);
    g->c.Clear(GL_COLOR_BUFFER_BIT);
    g->Begin(GL_TRIANGLES);
    g->Color3ub(0x00, 0xaa, 0x44);
    g->Vertex2f(-0.6f, -0.6f);
    g->Vertex2f(0.6f, -0.6f);
    g->Vertex2f(0.0f, 0.7f);
    g->End();
}

/* ---- renderer ---- */

static void renderer_draw(SDL_Renderer* r) {
    SDL_Rect white = {W / 2 - 40, H / 2 - 40, 80, 80};
    SDL_SetRenderDrawColor(r, 0xc8, 0x00, 0xc8, 255);
    SDL_RenderClear(r);
    SDL_SetRenderDrawColor(r, 0xff, 0xff, 0xff, 255);
    SDL_RenderFillRect(r, &white);
    SDL_RenderPresent(r);
}

static SDL_Window* gl_window(const char* title, int x) {
    SDL_Window* w = SDL_CreateWindow(title, x, 60, W, H, SDL_WINDOW_OPENGL);
    if (!w) say("SDLGL %s window failed: %s", title, SDL_GetError());
    return w;
}

int main(void) {
    console = fopen("/dev/console", "w");
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        say("SDLGL init failed: %s", SDL_GetError());
        return 1;
    }
    say("SDLGL video=%s", SDL_GetCurrentVideoDriver());

    /* OpenGL ES 2.0 */
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_Window* wes = gl_window("GL ES 2", 40);
    SDL_GLContext ces = wes ? SDL_GL_CreateContext(wes) : NULL;
    Es2 es2;
    int es2_ok = 0;
    if (wes && !ces) say("SDLGL es2 context failed: %s", SDL_GetError());
    if (ces && es2_load(&es2)) {
        const char* src[1];
        GLuint p = es2.CreateProgram(), s;
        GLint linked = 0;
        src[0] = kVertex;
        s = es2.CreateShader(GL_VERTEX_SHADER); es2.ShaderSource(s, 1, src, NULL); es2.CompileShader(s);
        es2.AttachShader(p, s);
        src[0] = kFragment;
        s = es2.CreateShader(GL_FRAGMENT_SHADER); es2.ShaderSource(s, 1, src, NULL); es2.CompileShader(s);
        es2.AttachShader(p, s);
        es2.BindAttribLocation(p, 0, "p");
        es2.LinkProgram(p);
        es2.GetProgramiv(p, GL_LINK_STATUS, &linked);
        es2.UseProgram(p);
        say("SDLGL es2 context version=%s renderer=%s linked=%d", es2.c.GetString(GL_VERSION),
            es2.c.GetString(GL_RENDERER), linked);
        es2_draw(&es2);
        report("es2", &es2.c);
        SDL_GL_SwapWindow(wes);
        es2_ok = 1;
    }

    /* Desktop OpenGL, compatibility profile */
    SDL_GL_ResetAttributes();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_Window* wgl = gl_window("GL 2.1", 320);
    SDL_GLContext cgl = wgl ? SDL_GL_CreateContext(wgl) : NULL;
    Gl gl;
    int gl_ok = 0;
    if (wgl && !cgl) say("SDLGL gl context failed: %s", SDL_GetError());
    if (cgl && gl_load(&gl)) {
        say("SDLGL gl context version=%s renderer=%s", gl.c.GetString(GL_VERSION), gl.c.GetString(GL_RENDERER));
        gl_draw(&gl);
        report("gl", &gl.c);
        SDL_GL_SwapWindow(wgl);
        gl_ok = 1;
    }

    /* SDL's opengles2 renderer, asked for by name */
    SDL_GL_ResetAttributes();
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengles2");
    SDL_Window* wr = SDL_CreateWindow("GL renderer", 600, 60, W, H, 0);
    SDL_Renderer* ren = wr ? SDL_CreateRenderer(wr, -1, SDL_RENDERER_ACCELERATED) : NULL;
    if (ren) {
        SDL_RendererInfo info;
        SDL_GetRendererInfo(ren, &info);
        renderer_draw(ren);
        say("SDLGL renderer drawn name=%s", info.name);
    } else {
        say("SDLGL renderer failed: %s", SDL_GetError());
    }
    say("SDLGL ready es2=%d gl=%d renderer=%d", es2_ok, gl_ok, ren != NULL);

    int running = 1;
    Uint32 last = SDL_GetTicks();
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT || (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE)) running = 0;
            if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_CLOSE) running = 0;
            /* N closes the top window (the compositor cascades them, so each
               lower one is checked once those above it are gone). */
            if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_n) {
                if (ren) {
                    SDL_DestroyRenderer(ren); ren = NULL;
                    SDL_DestroyWindow(wr); wr = NULL;
                    say("SDLGL closed renderer");
                } else if (gl_ok) {
                    SDL_GL_MakeCurrent(wgl, NULL);
                    SDL_GL_DeleteContext(cgl); cgl = NULL;
                    SDL_DestroyWindow(wgl); wgl = NULL;
                    gl_ok = 0;
                    say("SDLGL closed gl");
                }
            }
        }
        if (SDL_GetTicks() - last >= 500) {
            last = SDL_GetTicks();
            if (es2_ok) { SDL_GL_MakeCurrent(wes, ces); es2_draw(&es2); SDL_GL_SwapWindow(wes); }
            if (gl_ok) { SDL_GL_MakeCurrent(wgl, cgl); gl_draw(&gl); SDL_GL_SwapWindow(wgl); }
            if (ren) renderer_draw(ren);
        }
        SDL_Delay(10);
    }
    if (ren) SDL_DestroyRenderer(ren);
    if (cgl) SDL_GL_DeleteContext(cgl);
    if (ces) SDL_GL_DeleteContext(ces);
    if (wr) SDL_DestroyWindow(wr);
    if (wgl) SDL_DestroyWindow(wgl);
    if (wes) SDL_DestroyWindow(wes);
    SDL_Quit();
    say("SDLGL bye");
    return 0;
}
