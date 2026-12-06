// nc-demo: a small curses screen that uses what real programs use
// (tools/run-ncurses-check.sh; also a picture to look at in the Terminal).
// Keys are reported on the status line; q ends it and prints a summary.
// With NC_DEMO_LOG=FILE each key's name is also written there (the Terminal's
// check reads them from the serial log: FILE is /dev/console).
#include <curses.h>
#include <locale.h>
#include <panel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void frame(void) {
    erase();
    attron(A_REVERSE);
    mvhline(0, 0, ' ', COLS);
    mvprintw(0, 2, "nc-demo  %dx%d  colours %d  pairs %d", LINES, COLS, COLORS, COLOR_PAIRS);
    attroff(A_REVERSE);
    mvaddstr(2, 2, "plain ");
    attron(A_BOLD); addstr("bold "); attroff(A_BOLD);
    attron(A_UNDERLINE); addstr("underline"); attroff(A_UNDERLINE);
    addstr(" ");
    attron(A_DIM); addstr("dim"); attroff(A_DIM);
    addstr(" ");
    attron(A_STANDOUT); addstr("standout"); attroff(A_STANDOUT);
    for (int c = 1; c <= 7; ++c) {
        attron(COLOR_PAIR(c));
        mvprintw(4, 2 + (c - 1) * 9, " colour%d ", c);
        attroff(COLOR_PAIR(c));
    }
    for (int c = 0; c < 16 && COLORS >= 16; ++c) {
        attron(COLOR_PAIR(8 + c));
        mvaddstr(5, 2 + c * 3, "   ");
        attroff(COLOR_PAIR(8 + c));
    }
    mvaddstr(7, 2, "UTF-8: caf\xc3\xa9 \xe2\x9c\x93 \xe2\x86\x92 \xc2\xb7");
    mvaddstr(8, 2, "lines: ");
    addch(ACS_ULCORNER); addch(ACS_HLINE); addch(ACS_TTEE); addch(ACS_HLINE); addch(ACS_URCORNER);
    addch(' '); addch(ACS_VLINE); addch(' '); addch(ACS_LLCORNER); addch(ACS_BTEE); addch(ACS_LRCORNER);
    mvaddstr(LINES - 1, 0, "arrows, F2, Home, End, PgUp, PgDn; s scrolls, i/d insert and delete a line; q quits");
}

int main(void) {
    setlocale(LC_ALL, "");
    initscr();
    cbreak(); noecho(); keypad(stdscr, TRUE); curs_set(0);
    if (has_colors()) {
        start_color();
        use_default_colors();
        for (int c = 1; c <= 7; ++c) init_pair((short)c, COLOR_WHITE, (short)c);
        for (int c = 0; c < 16 && COLORS >= 16; ++c) init_pair((short)(8 + c), -1, (short)c);
    }
    frame();
    WINDOW* box_win = newwin(8, 36, 10, 2);
    PANEL* box_panel = new_panel(box_win);
    box(box_win, 0, 0);
    mvwaddstr(box_win, 0, 2, " a window ");
    WINDOW* log_win = derwin(box_win, 6, 34, 1, 1);
    scrollok(log_win, TRUE);
    wprintw(log_win, "ready\n");
    update_panels(); doupdate();
    FILE* log = getenv("NC_DEMO_LOG") ? fopen(getenv("NC_DEMO_LOG"), "w") : 0;
    if (log) { fprintf(log, "NCDEMO ready rows=%d cols=%d colours=%d\n", LINES, COLS, COLORS); fflush(log); }

    int keys = 0, resized = 0, line = 0;
    for (;;) {
        int ch = getch();
        const char* name = 0;
        char one[16];
        switch (ch) {
            case KEY_UP: name = "UP"; break;
            case KEY_DOWN: name = "DOWN"; break;
            case KEY_LEFT: name = "LEFT"; break;
            case KEY_RIGHT: name = "RIGHT"; break;
            case KEY_HOME: name = "HOME"; break;
            case KEY_END: name = "END"; break;
            case KEY_PPAGE: name = "PGUP"; break;
            case KEY_NPAGE: name = "PGDN"; break;
            case KEY_DC: name = "DELETE"; break;
            case KEY_BACKSPACE: case 127: name = "BACKSPACE"; break;
            case KEY_F(2): name = "F2"; break;
            case KEY_RESIZE:
                ++resized;
                frame();
                wnoutrefresh(stdscr);
                name = "RESIZE";
                break;
            default:
                snprintf(one, sizeof(one), ch >= 32 && ch < 127 ? "'%c'" : "%d", ch);
                name = one;
                break;
        }
        if (log) { fprintf(log, "NCKEY %s\n", name); fflush(log); }
        if (ch == 'q') break;
        ++keys;
        if (ch == 's') { for (int i = 0; i < 12; ++i) wprintw(log_win, "scrolled line %d\n", ++line); }
        else if (ch == 'i') { wmove(log_win, 0, 0); winsertln(log_win); mvwaddstr(log_win, 0, 0, "inserted"); }
        else if (ch == 'd') { wmove(log_win, 0, 0); wdeleteln(log_win); }
        else wprintw(log_win, "key=%s\n", name);
        touchwin(box_win);
        update_panels(); doupdate();
    }
    int rows = LINES, cols = COLS, colours = COLORS;
    del_panel(box_panel);
    endwin();
    if (log) { fprintf(log, "NCDEMO done keys=%d resized=%d\n", keys, resized); fclose(log); }
    printf("DEMO_DONE rows=%d cols=%d colours=%d keys=%d resized=%d\n", rows, cols, colours, keys, resized);
    return 0;
}
