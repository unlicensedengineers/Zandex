// relay PORT TARGET: TCP connections to PORT are passed on to 127.0.0.1:TARGET
// (chrome's DevTools port listens on loopback only; the host reaches it here).
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

static int target;
struct pair { int from, to; };
static void *copy(void *arg) {
    struct pair *p = arg;
    char buf[16384];
    ssize_t n;
    while ((n = read(p->from, buf, sizeof buf)) > 0)
        for (ssize_t at = 0; at < n;) {
            ssize_t w = write(p->to, buf + at, n - at);
            if (w <= 0) goto out;
            at += w;
        }
out:
    shutdown(p->to, SHUT_WR);
    shutdown(p->from, SHUT_RD);
    free(p);
    return 0;
}
static struct sockaddr_in at(uint32_t ip, int port) {
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(ip);
    a.sin_port = htons(port);
    return a;
}
static void start(int from, int to) {
    struct pair *p = malloc(sizeof *p);
    p->from = from; p->to = to;
    pthread_t t;
    pthread_create(&t, 0, copy, p);
    pthread_detach(t);
}
int main(int argc, char **argv) {
    if (argc < 3) return 2;
    target = atoi(argv[2]);
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = at(INADDR_ANY, atoi(argv[1]));
    if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 8)) { perror("relay"); return 1; }
    for (;;) {
        int c = accept(s, 0, 0);
        if (c < 0) { usleep(10000); continue; }
        int t = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in b = at(INADDR_LOOPBACK, target);
        if (connect(t, (struct sockaddr *)&b, sizeof b)) { close(c); close(t); continue; }
        start(c, t); start(t, c);
    }
}
