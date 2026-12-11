import org.lwjgl.opengl.GL;
import org.lwjgl.opengl.GL11;
import org.lwjgl.sdl.SDL_Event;
import org.lwjgl.system.MemoryStack;

import java.io.FileOutputStream;
import java.io.PrintStream;
import java.nio.ByteBuffer;
import java.nio.FloatBuffer;
import java.nio.IntBuffer;

import static org.lwjgl.sdl.SDLError.*;
import static org.lwjgl.sdl.SDLEvents.*;
import static org.lwjgl.sdl.SDLInit.*;
import static org.lwjgl.sdl.SDLKeyboard.*;
import static org.lwjgl.sdl.SDLMouse.*;
import static org.lwjgl.sdl.SDLScancode.*;
import static org.lwjgl.sdl.SDLVideo.*;

/**
 * SDL3 through LWJGL 3.4.3 on Zandex's SDL video driver, as Minecraft 26.3+
 * uses it (tools/run-glfw-check.sh with LWJGL=3.4.3 drives it over QMP with
 * tools/lwjgl-port/glfw_check.py): a window with an OpenGL 3.2 core context,
 * keys, text, buttons, the wheel, and relative mouse mode (the compositor's
 * pointer lock) with L, back with U. The window is blue, green while the
 * pointer is locked. Escape ends it. It prints the GLFW check's lines
 * (GLFWCHECK ..., GLFW's key and button numbers) so one driver checks both.
 */
public class SdlCheck {
    static PrintStream console;

    static void say(String s) {
        String line = "GLFWCHECK " + s;
        System.out.println(line);
        if (console != null) {
            console.println(line);
            console.flush();
        }
    }

    static boolean locked;
    static float relX, relY;

    /** GLFW's key number for the few keys the check presses. */
    static int glfwKey(int scancode) {
        if (scancode >= SDL_SCANCODE_A && scancode <= SDL_SCANCODE_Z) return 65 + scancode - SDL_SCANCODE_A;
        if (scancode >= SDL_SCANCODE_1 && scancode <= SDL_SCANCODE_9) return 49 + scancode - SDL_SCANCODE_1;
        if (scancode == SDL_SCANCODE_ESCAPE) return 256;
        if (scancode == SDL_SCANCODE_LSHIFT) return 340;
        return -1;
    }

    static int glfwMods(short mod) {
        int m = 0;
        if ((mod & 0x0003) != 0) m |= 1;   // SDL_KMOD_SHIFT
        if ((mod & 0x00C0) != 0) m |= 2;   // CTRL
        if ((mod & 0x0300) != 0) m |= 4;   // ALT
        return m;
    }

    public static void main(String[] args) throws Exception {
        try {
            console = new PrintStream(new FileOutputStream("/dev/console"), true);
        } catch (Exception e) {
            console = null;
        }
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            say("init failed " + SDL_GetError());
            System.exit(1);
        }
        say("platform=" + SDL_GetCurrentVideoDriver());

        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
        long window = SDL_CreateWindow("SDL check", 320, 240, SDL_WINDOW_OPENGL);
        if (window == 0) {
            say("window failed " + SDL_GetError());
            System.exit(1);
        }
        long context = SDL_GL_CreateContext(window);
        if (context == 0) {
            say("context failed " + SDL_GetError());
            System.exit(1);
        }
        SDL_GL_MakeCurrent(window, context);
        SDL_GL_SetSwapInterval(1);
        GL.createCapabilities();
        say("context version=" + GL11.glGetString(GL11.GL_VERSION) + " renderer=" + GL11.glGetString(GL11.GL_RENDERER));
        SDL_StartTextInput(window);

        SDL_Event ev = SDL_Event.malloc();
        int frames = 0;
        boolean reported = false, wasLocked = false, running = true;
        while (running) {
            while (SDL_PollEvent(ev)) {
                int type = ev.type();
                if (type == SDL_EVENT_QUIT || type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                    running = false;
                } else if (type == SDL_EVENT_KEY_DOWN || type == SDL_EVENT_KEY_UP) {
                    boolean down = type == SDL_EVENT_KEY_DOWN;
                    int sc = ev.key().scancode();
                    int action = !down ? 0 : ev.key().repeat() ? 2 : 1;
                    say("key key=" + glfwKey(sc) + " scancode=" + sc + " action=" + action + " mods=" + glfwMods(ev.key().mod()));
                    if (!down || ev.key().repeat()) continue;
                    if (sc == SDL_SCANCODE_ESCAPE) running = false;
                    if (sc == SDL_SCANCODE_L) {
                        relX = relY = 0;
                        if (SDL_SetWindowRelativeMouseMode(window, true)) {
                            locked = true;
                            say("locked at 0,0");
                        } else {
                            say("lock failed " + SDL_GetError());
                        }
                    }
                    if (sc == SDL_SCANCODE_U) {
                        SDL_SetWindowRelativeMouseMode(window, false);
                        locked = false;
                        say("unlocked");
                    }
                } else if (type == SDL_EVENT_TEXT_INPUT) {
                    String t = ev.text().textString();
                    if (t != null) t.codePoints().forEach(cp -> say("char " + cp));
                } else if (type == SDL_EVENT_MOUSE_BUTTON_DOWN || type == SDL_EVENT_MOUSE_BUTTON_UP) {
                    int b = ev.button().button() & 255;
                    int glfwButton = b == 1 ? 0 : b == 3 ? 1 : b == 2 ? 2 : b - 1;
                    say("button " + glfwButton + " action=" + (type == SDL_EVENT_MOUSE_BUTTON_DOWN ? 1 : 0) + " at "
                        + (int) ev.button().x() + "," + (int) ev.button().y());
                } else if (type == SDL_EVENT_MOUSE_MOTION) {
                    if (locked) {
                        relX += ev.motion().xrel();
                        relY += ev.motion().yrel();
                        say("moved " + (int) relX + "," + (int) relY);
                    }
                } else if (type == SDL_EVENT_MOUSE_WHEEL) {
                    say("scroll " + (int) ev.wheel().x() + "," + (int) ev.wheel().y());
                } else if (type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
                    say("focus true");
                } else if (type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                    say("focus false");
                }
            }
            if (locked) GL11.glClearColor(0f, 0.8f, 0.2f, 1f);
            else GL11.glClearColor(0f, 0.5f, 1f, 1f);
            GL11.glClear(GL11.GL_COLOR_BUFFER_BIT);
            if (!reported && ++frames == 3) {
                try (MemoryStack s = MemoryStack.stackPush()) {
                    ByteBuffer px = s.malloc(4);
                    GL11.glReadPixels(160, 120, 1, 1, GL11.GL_RGBA, GL11.GL_UNSIGNED_BYTE, px);
                    IntBuffer w = s.mallocInt(1), h = s.mallocInt(1);
                    SDL_GetWindowSizeInPixels(window, w, h);
                    say(String.format("ready centre=%02x%02x%02x size=%dx%d", px.get(0) & 255, px.get(1) & 255,
                                      px.get(2) & 255, w.get(0), h.get(0)));
                }
                reported = true;
            }
            if (locked != wasLocked) {
                frames = 0;
                wasLocked = locked;
            }
            SDL_GL_SwapWindow(window);
        }
        say("closing");
        ev.free();
        SDL_GL_DestroyContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        say("bye");
    }
}
