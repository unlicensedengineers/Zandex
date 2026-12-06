// rl-demo: a prompt read with GNU Readline (tools/run-ncurses-check.sh).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <readline/history.h>
#include <readline/readline.h>

static char* words[] = { "instantos", "install", "interrupt", "ninja", 0 };
static char* word(const char* text, int state) {
    static int at;
    if (!state) at = 0;
    while (words[at]) { char* w = words[at++]; if (strncmp(w, text, strlen(text)) == 0) return strdup(w); }
    return 0;
}
static char** complete(const char* text, int start, int end) {
    (void)start; (void)end;
    rl_attempted_completion_over = 1;
    return rl_completion_matches(text, word);
}

int main(void) {
    rl_attempted_completion_function = complete;
    using_history();
    for (;;) {
        char* line = readline("rl> ");
        if (!line) { printf("RL_EOF history=%d\n", history_length); return 0; }
        if (*line) add_history(line);
        printf("LINE[%s]\n", line);
        fflush(stdout);
        free(line);
    }
}
