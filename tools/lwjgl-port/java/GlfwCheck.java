import org.lwjgl.glfw.GLFW;
import org.lwjgl.glfw.GLFWErrorCallback;
import org.lwjgl.opengl.GL;
import org.lwjgl.opengl.GL11;
import org.lwjgl.opengl.GL30;
import org.lwjgl.system.MemoryStack;

import java.io.FileOutputStream;
import java.io.PrintStream;
import java.nio.ByteBuffer;
import java.nio.IntBuffer;

import static org.lwjgl.glfw.GLFW.*;

/**
 * GLFW through LWJGL on Zandex's GLFW platform, as Minecraft uses it
 * (tools/run-glfw-check.sh drives it over QMP with tools/lwjgl-port/glfw_check.py):
 * a window with an OpenGL 3.2 core context, keys, text, buttons, the wheel,
 * and GLFW_CURSOR_DISABLED (the compositor's pointer lock) with L, back with U.
 * The window is blue, green while the pointer is locked. Escape ends it.
 * Lines go to stdout and /dev/console (the serial log): GLFWCHECK ...
 */
public class GlfwCheck {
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
    static double lockStartX, lockStartY;

    public static void main(String[] args) throws Exception {
        try {
            console = new PrintStream(new FileOutputStream("/dev/console"), true);
        } catch (Exception e) {
            console = null;
        }
        GLFWErrorCallback.create((error, description) ->
            say("error " + Integer.toHexString(error) + " " + GLFWErrorCallback.getDescription(description))).set();

        say("version " + glfwGetVersionString());
        if (!glfwInit()) {
            say("init failed");
            System.exit(1);
        }
        int platform = glfwGetPlatform();
        say("platform=" + (platform == 0x00060006 ? "zandex" : Integer.toHexString(platform)));

        glfwDefaultWindowHints();
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
        glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
        long window = glfwCreateWindow(320, 240, "GLFW check", 0, 0);
        if (window == 0) {
            say("window failed");
            System.exit(1);
        }
        glfwMakeContextCurrent(window);
        glfwSwapInterval(1);
        GL.createCapabilities();
        say("context version=" + GL11.glGetString(GL11.GL_VERSION) + " renderer=" + GL11.glGetString(GL11.GL_RENDERER));

        glfwSetKeyCallback(window, (w, key, scancode, action, mods) -> {
            say("key key=" + key + " scancode=" + scancode + " action=" + action + " mods=" + mods);
            if (action != GLFW_PRESS) return;
            if (key == GLFW_KEY_ESCAPE) glfwSetWindowShouldClose(w, true);
            if (key == GLFW_KEY_L) {
                glfwSetInputMode(w, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
                if (glfwRawMouseMotionSupported()) glfwSetInputMode(w, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
                double[] x = new double[1], y = new double[1];
                glfwGetCursorPos(w, x, y);
                lockStartX = x[0];
                lockStartY = y[0];
                locked = true;
                say("locked at " + (int) x[0] + "," + (int) y[0]);
            }
            if (key == GLFW_KEY_U) {
                glfwSetInputMode(w, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
                double[] x = new double[1], y = new double[1];
                glfwGetCursorPos(w, x, y);
                locked = false;
                say("unlocked");
            }
        });
        glfwSetCharCallback(window, (w, codepoint) -> say("char " + codepoint));
        glfwSetMouseButtonCallback(window, (w, button, action, mods) -> {
            double[] x = new double[1], y = new double[1];
            glfwGetCursorPos(w, x, y);
            say("button " + button + " action=" + action + " at " + (int) x[0] + "," + (int) y[0]);
        });
        glfwSetCursorPosCallback(window, (w, x, y) -> {
            if (locked) say("moved " + (int) (x - lockStartX) + "," + (int) (y - lockStartY));
        });
        glfwSetScrollCallback(window, (w, dx, dy) -> say("scroll " + (int) dx + "," + (int) dy));
        glfwSetWindowFocusCallback(window, (w, focused) -> say("focus " + focused));
        glfwSetFramebufferSizeCallback(window, (w, width, height) -> say("size " + width + "x" + height));

        int frames = 0;
        boolean reported = false;
        boolean wasLocked = false;
        while (!glfwWindowShouldClose(window)) {
            if (locked) GL11.glClearColor(0f, 0.8f, 0.2f, 1f);
            else GL11.glClearColor(0f, 0.5f, 1f, 1f);
            GL11.glClear(GL11.GL_COLOR_BUFFER_BIT);
            if (!reported && ++frames == 3) {
                try (MemoryStack s = MemoryStack.stackPush()) {
                    ByteBuffer px = s.malloc(4);
                    GL11.glReadPixels(160, 120, 1, 1, GL11.GL_RGBA, GL11.GL_UNSIGNED_BYTE, px);
                    IntBuffer w = s.mallocInt(1), h = s.mallocInt(1);
                    glfwGetFramebufferSize(window, w, h);
                    say(String.format("ready centre=%02x%02x%02x size=%dx%d", px.get(0) & 255, px.get(1) & 255,
                                      px.get(2) & 255, w.get(0), h.get(0)));
                }
                reported = true;
            }
            if (locked != wasLocked) {
                frames = 0;
                wasLocked = locked;
            }
            glfwSwapBuffers(window);
            glfwPollEvents();
        }
        say("closing");
        glfwDestroyWindow(window);
        glfwTerminate();
        say("bye");
    }
}
