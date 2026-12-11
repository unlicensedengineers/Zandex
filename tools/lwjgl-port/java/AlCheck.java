import org.lwjgl.openal.AL;
import org.lwjgl.openal.ALC;
import org.lwjgl.openal.ALCCapabilities;
import org.lwjgl.system.MemoryUtil;

import java.io.FileOutputStream;
import java.io.PrintStream;
import java.nio.ShortBuffer;

import static org.lwjgl.openal.AL10.*;
import static org.lwjgl.openal.ALC10.*;
import static org.lwjgl.openal.ALC11.ALC_ALL_DEVICES_SPECIFIER;

/**
 * OpenAL Soft through LWJGL on Zandex's audio-manager backend, as Minecraft
 * plays its sound (tools/run-openal-check.sh records QEMU's HDA output and
 * tools/lwjgl-port/openal_check.py checks it): the device and context, then
 * three mono 44.1 kHz tones as 3D sources: 440 Hz in front (both sides
 * alike), 880 Hz to the left, 660 Hz to the right, 0.6 s of silence between.
 * Lines go to stdout and /dev/console: ALCHECK ...
 */
public class AlCheck {
    static PrintStream console;

    static void say(String s) {
        String line = "ALCHECK " + s;
        System.out.println(line);
        if (console != null) {
            console.println(line);
            console.flush();
        }
    }

    static void play(int hz, float x, String name) throws InterruptedException {
        final int rate = 44100, n = rate * 3 / 2;
        ShortBuffer pcm = MemoryUtil.memAllocShort(n);
        for (int i = 0; i < n; i++) {
            pcm.put(i, (short) (Math.sin(2 * Math.PI * hz * i / rate) * 12000));
        }
        int buffer = alGenBuffers();
        alBufferData(buffer, AL_FORMAT_MONO16, pcm, rate);
        MemoryUtil.memFree(pcm);
        int source = alGenSources();
        alSourcei(source, AL_BUFFER, buffer);
        alSource3f(source, AL_POSITION, x, 0f, -1f);
        alSourcePlay(source);
        long t0 = System.nanoTime();
        while (alGetSourcei(source, AL_SOURCE_STATE) == AL_PLAYING) Thread.sleep(10);
        say("played " + name + " " + hz + " Hz in " + (System.nanoTime() - t0) / 1000000 + " ms, error=" + alGetError());
        alDeleteSources(source);
        alDeleteBuffers(buffer);
        Thread.sleep(600);
    }

    public static void main(String[] args) throws Exception {
        try {
            console = new PrintStream(new FileOutputStream("/dev/console"), true);
        } catch (Exception e) {
            console = null;
        }
        say("devices " + alcGetString(0, ALC_ALL_DEVICES_SPECIFIER));
        long device = alcOpenDevice((CharSequence) null);
        if (device == 0) {
            say("open failed");
            System.exit(1);
        }
        ALCCapabilities alc = ALC.createCapabilities(device);
        long context = alcCreateContext(device, (int[]) null);
        alcMakeContextCurrent(context);
        AL.createCapabilities(alc);
        int[] freq = new int[1];
        alcGetIntegerv(device, ALC_FREQUENCY, freq);
        say("device=" + alcGetString(device, ALC_DEVICE_SPECIFIER) + " renderer=" + alGetString(AL_RENDERER)
            + " version=" + alGetString(AL_VERSION) + " rate=" + freq[0]);
        Thread.sleep(500);
        play(440, 0f, "front");
        play(880, -1f, "left");
        play(660, 1f, "right");
        alcMakeContextCurrent(0);
        alcDestroyContext(context);
        alcCloseDevice(device);
        say("bye");
    }
}
