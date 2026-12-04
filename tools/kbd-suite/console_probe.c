// Keyboard suite: /bin/login of the probe image. Prints every read of the
// console (stdin with no terminal) in hex on the serial port, one line per
// read, for tools/kbd-suite/drive.py to compare with the keys it pressed.
// It also stands in for the compositor (no desktop runs in this image): it
// registers "graphics.compositor", to which the kernel posts every key
// event, and prints each as "[kbdkey] press|release|repeat KEYCODE TEXT",
// so keys that type nothing (the volume keys) can be checked by keycode.
#include "ostest.h"

// The kernel's Event (include/cpu/syscall/syscall.hpp) as far as keys go.
struct KeyEvent { u16 type, reserved0; u32 reserved1; u16 action, modifiers, keycode, reserved; char text[8]; };

static void hex2(char* out, unsigned v) {
    static const char hex[] = "0123456789abcdef";
    out[0] = hex[(v >> 4) & 15]; out[1] = hex[v & 15];
}

static void print_key_events(i64 queue) {
    for (;;) {
        struct IPCMessage msg;
        memset(&msg, 0, sizeof(msg));
        if (SC3(N_QUEUERECV, queue, &msg, 0) != 0) return;
        if (msg.size < sizeof(struct KeyEvent)) continue;
        const struct KeyEvent* e = (const struct KeyEvent*)msg.data;
        if (e->type != 1) continue;   // EventType::Key
        static const char* const actions[] = {"press", "release", "repeat"};
        char code[5]; hex2(code, e->keycode >> 8); hex2(code + 2, e->keycode); code[4] = 0;
        char text[3]; hex2(text, (unsigned char)e->text[0]); text[2] = 0;
        sw("[kbdkey] "); sw(e->action < 3 ? actions[e->action] : "?"); sw(" ");
        sw(code); sw(" "); sw(text); sw("\n");
    }
}

__attribute__((force_align_arg_pointer))
void _start(void){
    i64 queue = SC0(N_QUEUECREATE);
    if (queue <= 0 || SC2(N_SERVICEREG, "graphics.compositor", queue) < 0) {
        sw("\n[kbdprobe] no key events (queue or service_register failed)\n");
        queue = -1;
    }
    sw("\n[kbdprobe] ready\n");
    static const char hex[] = "0123456789abcdef";
    for(;;){
        if (queue > 0) print_key_events(queue);
        struct PollFD pfd = {0, POLLIN, 0};
        if (SC3(N_POLL, &pfd, 1, 20) <= 0 || !(pfd.revents & POLLIN)) continue;
        unsigned char buf[64];
        i64 n = t_read(0, buf, sizeof(buf));
        if(n <= 0){ msleep(10); continue; }
        char line[200]; int k = 0;
        for(i64 i = 0; i < n && k < 190; i++){ line[k++] = hex[buf[i] >> 4]; line[k++] = hex[buf[i] & 15]; }
        line[k] = 0;
        sw("[kbdprobe] "); sw(line); sw("\n");
    }
}
