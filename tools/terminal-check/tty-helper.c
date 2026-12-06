// tty-helper: what the Terminal's check (tools/terminal-check) needs of a
// terminal and the image has no command for.
//   tty-helper read NAME COUNT   COUNT bytes from the terminal in raw mode (no
//                                CR to NL, no echo), written to /dev/console
//                                as "TCHECK key NAME <hex>"
//   tty-helper size              "ROWSxCOLS" on stdout
//   tty-helper wide              what the C library knows of characters beyond
//                                ASCII (classes, case, widths), to /dev/console
//                                as "TCHECK libc pass=N fail=M [what failed]"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include <ctype.h>
#include <langinfo.h>
#include <locale.h>
#include <wchar.h>
#include <wctype.h>

static int gPass, gFail;
static char gFailed[400];

static void expect(int ok, const char* what) {
    if (ok) {
        ++gPass;
        return;
    }
    ++gFail;
    if (strlen(gFailed) + strlen(what) + 2 < sizeof(gFailed)) {
        strcat(gFailed, " ");
        strcat(gFailed, what);
    }
}

static int wide(void) {
    setlocale(LC_ALL, "");
    wchar_t text[8];
    expect(mbstowcs(text, "\xe4\xb8\xad\xc3\xa9", 8) == 2 && text[0] == 0x4E2D && text[1] == 0xE9, "mbstowcs");
    // A character arriving a byte at a time, each try from a fresh state and
    // the whole buffer so far: how curses assembles what addstr gives it.
    {
        mbstate_t state;
        wchar_t got = 0;
        char bytes[8];
        memset(&state, 0, sizeof(state));
        long one = (long)mbrtowc(&got, "\xe2", 1, &state);
        memset(&state, 0, sizeof(state));
        long two = (long)mbrtowc(&got, "\xe2\x9c", 2, &state);
        memset(&state, 0, sizeof(state));
        long three = (long)mbrtowc(&got, "\xe2\x9c\x93", 3, &state);
        expect(one == -2 && two == -2, "mbrtowc-partial");
        expect(three == 3 && got == 0x2713, "mbrtowc-whole");
        memset(&state, 0, sizeof(state));
        expect(mbrtowc(&got, "\x9c", 1, &state) == (size_t)-1, "mbrtowc-stray");
        memset(&state, 0, sizeof(state));
        expect(wcrtomb(bytes, 0x2713, &state) == 3 && memcmp(bytes, "\xe2\x9c\x93", 3) == 0, "wcrtomb");
        expect(wctob(0xE2) == EOF && wctob(0x2713) == EOF && wctob('a') == 'a' && btowc(0xE2) == WEOF, "wctob");
        if (one != -2 || two != -2 || three != 3) {
            char note[80];
            snprintf(note, sizeof(note), "(mbrtowc gave %ld %ld %ld)", one, two, three);
            expect(0, note);
        }
    }
    expect(strcmp(nl_langinfo(CODESET), "UTF-8") == 0, "codeset");
    {
        // The terminal sets LANG; the locale takes its name though no locale
        // files exist, and one that is not UTF-8 is still refused.
        const char* name = setlocale(LC_CTYPE, NULL);
        const char* lang = getenv("LANG");
        expect(lang && name && strcmp(name, lang) == 0 && strstr(name, "UTF-8"), "locale-name");
        expect(setlocale(LC_ALL, "xx_XX.ISO-8859-1") == NULL, "locale-refused");
        expect(setlocale(LC_ALL, "C.UTF-8") && strcmp(setlocale(LC_ALL, NULL), "C.UTF-8") == 0, "locale-c-utf8");
        expect(setlocale(LC_ALL, "C") && strcmp(setlocale(LC_CTYPE, NULL), "C") == 0, "locale-c");
        setlocale(LC_ALL, "");
    }
    expect(wcwidth(0x4E2D) == 2, "wcwidth-cjk");
    expect(wcwidth(0x1F600) == 2 && wcwidth(0x1F680) == 2, "wcwidth-emoji");
    expect(wcwidth(0xE9) == 1 && wcwidth(0x2713) == 1 && wcwidth(0x2192) == 1, "wcwidth-narrow");
    expect(wcwidth(0x301) == 0 && wcwidth(0x200B) == 0 && wcwidth(0xFE0F) == 0, "wcwidth-zero");
    expect(wcwidth(0x7) == -1, "wcwidth-control");
    expect(wcswidth(L"a\x4e2d\x6587", 3) == 5, "wcswidth");
    expect(iswprint(0x2713) && iswprint(0x2192) && iswprint(0x4E2D) && iswprint(0x1F600) && iswprint(0xE9), "iswprint");
    expect(!iswprint(0x378) && !iswprint(0x7) && !iswprint(0x85), "iswprint-not");
    expect(iswalpha(0xE9) && iswalpha(0x416) && iswalpha(0x4E2D) && iswalpha(0x3042) && iswalpha(0xD55C), "iswalpha");
    expect(!iswalpha(0x2713) && !iswalpha(0x1F600) && !iswalpha('1'), "iswalpha-not");
    expect(iswupper(0x416) && !iswupper(0x436) && iswlower(0x436) && iswlower(0xDF), "iswupper-iswlower");
    expect(towlower(0x416) == 0x436 && towupper(0x3C9) == 0x3A9 && towupper(0xE9) == 0xC9 && towlower(0x130) == 'i', "case");
    expect(towupper(0x4E2D) == 0x4E2D && towupper('a') == 'A' && towlower('Z') == 'z', "case-plain");
    expect(iswpunct(0x2192) && iswpunct(0x2014) && !iswpunct(0xE9), "iswpunct");
    expect(iswspace(0x3000) && iswspace(0x2003) && !iswspace(0xA0) && iswblank(0x3000), "iswspace");
    expect(iswdigit('7') && !iswdigit(0x663) && iswalnum(0x663), "iswdigit");
    expect(iswcntrl(0x85) && iswcntrl(0x2028) && !iswcntrl(0x4E2D), "iswcntrl");
    expect(iswgraph(0x4E2D) && !iswgraph(0x3000), "iswgraph");
    expect(isalpha('a') && !isalpha(0xE9) && !isprint(0xC3), "bytes-are-not-characters");
    FILE* log = fopen("/dev/console", "w");
    if (!log) return 1;
    fprintf(log, "TCHECK libc pass=%d fail=%d%s\n", gPass, gFail, gFailed);
    fclose(log);
    return gFail != 0;
}

int main(int argc, char** argv) {
    if (argc == 2 && strcmp(argv[1], "size") == 0) {
        struct winsize size;
        if (ioctl(0, TIOCGWINSZ, &size) != 0) return 1;
        printf("%dx%d\n", size.ws_row, size.ws_col);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "wide") == 0) {
        return wide();
    }
    if (argc == 4 && strcmp(argv[1], "read") == 0) {
        struct termios old, raw;
        if (tcgetattr(0, &old) != 0) return 1;
        raw = old;
        raw.c_iflag &= ~(tcflag_t)(ICRNL | INLCR | IGNCR | IXON);
        raw.c_lflag &= ~(tcflag_t)(ICANON | ECHO | ISIG);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        tcsetattr(0, TCSANOW, &raw);
        char hex[64] = "";
        int count = atoi(argv[3]);
        for (int i = 0; i < count && i < 30; ++i) {
            unsigned char byte;
            if (read(0, &byte, 1) != 1) break;
            sprintf(hex + i * 2, "%02x", byte);
        }
        tcsetattr(0, TCSANOW, &old);
        FILE* log = fopen("/dev/console", "w");
        if (!log) return 1;
        fprintf(log, "TCHECK key %s %s\n", argv[2], hex);
        fclose(log);
        return 0;
    }
    fprintf(stderr, "usage: tty-helper read NAME COUNT | size | wide\n");
    return 2;
}
