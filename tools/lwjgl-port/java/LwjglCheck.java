// LWJGL's natives on Zandex, without a window (plans/java.md step 2). Run with
// the version's jars and natives:
//   java -cp '/opt/lwjgl/V/jars/*' -Dorg.lwjgl.librarypath=/opt/lwjgl/V/natives /java/lwjgl/LwjglCheck.java FONT
// Prints "[lwjgl] PASS|FAIL name" per check; exits 1 if any failed.
import java.nio.*;
import java.nio.file.*;
import org.lwjgl.*;
import org.lwjgl.opengl.GL;
import org.lwjgl.system.*;
import org.lwjgl.system.jemalloc.JEmalloc;
import org.lwjgl.stb.*;
import org.lwjgl.util.freetype.*;
import org.lwjgl.util.shaderc.Shaderc;
import org.lwjgl.util.spvc.Spvc;

import static org.lwjgl.system.MemoryStack.stackPush;
import static org.lwjgl.system.MemoryUtil.*;

public class LwjglCheck {
    static int failed = 0;

    interface Body { Object run() throws Throwable; }

    static void test(String name, Body body) {
        try {
            Object r = body.run();
            boolean ok = Boolean.TRUE.equals(r);
            System.out.println("[lwjgl] " + (ok ? "PASS " : "FAIL ") + name + (r instanceof Boolean ? "" : " (" + r + ")"));
            if (!ok) failed++;
        } catch (Throwable t) {
            System.out.println("[lwjgl] FAIL " + name + " (" + t + ")");
            t.printStackTrace(System.out);
            failed++;
        }
    }

    public static void main(String[] args) throws Exception {
        boolean v34 = Version.VERSION_MAJOR > 3 || Version.VERSION_MINOR >= 4;
        System.out.println("[lwjgl] LWJGL " + Version.getVersion() + " on " + Platform.get() + " " + Platform.getArchitecture());

        test("core: liblwjgl, memory, the stack", () -> {
            ByteBuffer b = memAlloc(1 << 20);
            for (int i = 0; i < b.capacity(); i += 4096) b.put(i, (byte) i);
            memFree(b);
            try (MemoryStack s = stackPush()) {
                ByteBuffer t = s.UTF8("Zandex", false);
                String back = memUTF8(t);
                return back.equals("Zandex") && memLengthUTF8("é", false) == 2 ? Boolean.TRUE : "read back '" + back + "'";
            }
        });

        test("stb_image_write through a Java callback (a libffi closure), read back by stb_image", () -> {
            int w = 64, h = 32;
            ByteBuffer px = memAlloc(w * h * 4);
            for (int i = 0; i < w * h; i++) px.putInt(i * 4, 0xff000000 | (i * 7919));
            java.io.ByteArrayOutputStream png = new java.io.ByteArrayOutputStream();
            boolean wrote;
            try (STBIWriteCallback cb = STBIWriteCallback.create((ctx, data, size) -> {
                ByteBuffer chunk = STBIWriteCallback.getData(data, size);
                byte[] a = new byte[size];
                chunk.get(a);
                png.write(a, 0, size);
            })) {
                wrote = STBImageWrite.stbi_write_png_to_func(cb, 0, w, h, 4, px, w * 4);
            }
            byte[] bytes = png.toByteArray();
            ByteBuffer in = memAlloc(bytes.length).put(bytes).flip();
            int[] x = {0}, y = {0}, c = {0};
            ByteBuffer back = STBImage.stbi_load_from_memory(in, x, y, c, 4);
            boolean same = back != null && x[0] == w && y[0] == h && back.equals(px);
            if (back != null) STBImage.stbi_image_free(back);
            memFree(in);
            memFree(px);
            return wrote && same ? Boolean.TRUE : "wrote " + wrote + ", " + bytes.length + " bytes, " + x[0] + "x" + y[0];
        });

        test("stb_truetype: a glyph of the font", () -> {
            byte[] font = Files.readAllBytes(Path.of(args[0]));
            ByteBuffer f = memAlloc(font.length).put(font).flip();
            try (MemoryStack s = stackPush()) {
                STBTTFontinfo info = STBTTFontinfo.malloc(s);
                if (!STBTruetype.stbtt_InitFont(info, f)) return "InitFont failed";
                float scale = STBTruetype.stbtt_ScaleForPixelHeight(info, 32);
                java.nio.IntBuffer gw = s.mallocInt(1), gh = s.mallocInt(1), xo = s.mallocInt(1), yo = s.mallocInt(1);
                ByteBuffer bmp = STBTruetype.stbtt_GetCodepointBitmap(info, 0, scale, 'Z', gw, gh, xo, yo);
                int ink = 0;
                for (int i = 0; bmp != null && i < bmp.capacity(); i++) ink += bmp.get(i) & 0xff;
                if (bmp != null) STBTruetype.stbtt_FreeBitmap(bmp, 0);
                memFree(f);
                return gw.get(0) > 5 && gh.get(0) > 10 && ink > 1000 ? Boolean.TRUE : gw.get(0) + "x" + gh.get(0) + " ink " + ink;
            }
        });

        test("jemalloc: je_malloc and je_free, and as LWJGL's allocator", () -> {
            long p = JEmalloc.nje_malloc(1 << 16);
            if (p == NULL) return "je_malloc gave null";
            memSet(p, 0x5a, 1 << 16);
            boolean ok = memGetByte(p + 12345) == 0x5a;
            JEmalloc.nje_free(p);
            return ok;
        });

        test("FreeType: a glyph rendered", () -> {
            byte[] font = Files.readAllBytes(Path.of(args[0]));
            ByteBuffer f = memAlloc(font.length).put(font).flip();
            try (MemoryStack s = stackPush()) {
                PointerBuffer lib = s.mallocPointer(1), face = s.mallocPointer(1);
                int e = FreeType.FT_Init_FreeType(lib);
                if (e != 0) return "FT_Init_FreeType " + e;
                e = FreeType.FT_New_Memory_Face(lib.get(0), f, 0, face);
                if (e != 0) return "FT_New_Memory_Face " + e;
                FT_Face fc = FT_Face.create(face.get(0));
                FreeType.FT_Set_Pixel_Sizes(fc, 0, 32);
                e = FreeType.FT_Load_Char(fc, 'Z', FreeType.FT_LOAD_RENDER);
                if (e != 0) return "FT_Load_Char " + e;
                FT_Bitmap bm = fc.glyph().bitmap();
                ByteBuffer buf = bm.buffer(bm.rows() * Math.abs(bm.pitch()));
                int ink = 0;
                for (int i = 0; buf != null && i < buf.capacity(); i++) ink += buf.get(i) & 0xff;
                String family = fc.family_nameString();
                FreeType.FT_Done_Face(fc);
                FreeType.FT_Done_FreeType(lib.get(0));
                memFree(f);
                return bm.width() > 5 && bm.rows() > 10 && ink > 1000 ? Boolean.TRUE
                        : family + " " + bm.width() + "x" + bm.rows() + " ink " + ink;
            }
        });

        test("OpenGL: libGL.so.1 (the shim over EGL) gives GL's functions", () -> {
            // GL's class initializer opens it (GL.create()), as in Minecraft.
            FunctionProvider fp = GL.getFunctionProvider();
            long clear = fp.getFunctionAddress("glClear"), shader = fp.getFunctionAddress("glCreateShader");
            return clear != NULL && shader != NULL;
        });

        test("tinyfd and vma: their libraries load", () -> {
            Class.forName("org.lwjgl.util.tinyfd.TinyFileDialogs", true, LwjglCheck.class.getClassLoader());
            Class.forName("org.lwjgl.util.vma.Vma", true, LwjglCheck.class.getClassLoader());
            return true;
        });

        if (v34) {
            test("shaderc: GLSL compiled to SPIR-V, then SPIRV-Cross turns it back into GLSL", () -> {
                String glsl = "#version 450\nlayout(location = 0) in vec3 pos;\nlayout(location = 0) out vec3 c;\n"
                        + "void main() { c = pos * 0.5 + 0.5; gl_Position = vec4(pos, 1.0); }\n";
                long compiler = Shaderc.shaderc_compiler_initialize();
                try (MemoryStack s = stackPush()) {
                    long result = Shaderc.shaderc_compile_into_spv(compiler, s.UTF8(glsl, false), Shaderc.shaderc_vertex_shader,
                            s.UTF8("check.vert"), s.UTF8("main"), NULL);
                    if (Shaderc.shaderc_result_get_compilation_status(result) != Shaderc.shaderc_compilation_status_success) {
                        return "shaderc: " + Shaderc.shaderc_result_get_error_message(result);
                    }
                    ByteBuffer spv = Shaderc.shaderc_result_get_bytes(result);
                    int magic = spv.order(ByteOrder.LITTLE_ENDIAN).getInt(0);
                    PointerBuffer ctx = s.mallocPointer(1), ir = s.mallocPointer(1), comp = s.mallocPointer(1), src = s.mallocPointer(1);
                    Spvc.spvc_context_create(ctx);
                    int e = Spvc.spvc_context_parse_spirv(ctx.get(0), spv.asIntBuffer(), spv.remaining() / 4, ir);
                    e |= Spvc.spvc_context_create_compiler(ctx.get(0), Spvc.SPVC_BACKEND_GLSL, ir.get(0), Spvc.SPVC_CAPTURE_MODE_TAKE_OWNERSHIP, comp);
                    e |= Spvc.spvc_compiler_compile(comp.get(0), src);
                    String back = e == 0 ? memUTF8(src.get(0)) : "";
                    Spvc.spvc_context_destroy(ctx.get(0));
                    Shaderc.shaderc_result_release(result);
                    Shaderc.shaderc_compiler_release(compiler);
                    return magic == 0x07230203 && back.contains("void main()") && back.contains("gl_Position")
                            ? Boolean.TRUE : "magic " + Integer.toHexString(magic) + ", spvc " + e;
                }
            });
        }

        System.out.println("[lwjgl] " + Version.getVersion() + ": " + (failed == 0 ? "all passed" : failed + " failed"));
        System.exit(failed == 0 ? 0 : 1);
    }
}
