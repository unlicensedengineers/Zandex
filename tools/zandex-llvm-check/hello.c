#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    char *s = malloc(64);
    strcpy(s, "built by clang inside Zandex");
    printf("[zllvm] %s (argc %d)\n", s, argc);
    free(s);
    return 0;
}
