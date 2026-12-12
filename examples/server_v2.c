/* Version 2: the Host header length is checked (the security fix), the timeout constant
 * changed, legacy_auth() was removed and header validation was added. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NOINLINE __attribute__((noinline))
#define TIMEOUT_MS 5000

struct request {
    char method[8];
    char path[64];
    char host[32];
    int keep_alive;
    int timeout;
};

NOINLINE static unsigned hash_path(const char* p) {
    unsigned h = 2166136261u;
    while (*p) h = (h ^ (unsigned char)*p++) * 16777619u;
    return h;
}

NOINLINE static int parse_method(struct request* r, const char* line) {
    const char* sp = strchr(line, ' ');
    if (!sp || sp - line >= (long)sizeof r->method) return -1;
    memcpy(r->method, line, (size_t)(sp - line));
    r->method[sp - line] = 0;
    return strcmp(r->method, "GET") == 0 || strcmp(r->method, "POST") == 0 ? 0 : -1;
}

NOINLINE static int parse_header(struct request* r, const char* line) {
    if (strncmp(line, "Host: ", 6) == 0) {
        const char* v = line + 6;
        size_t n = strcspn(v, "\r\n");
        if (n >= sizeof r->host) return -1;   /* fixed: reject oversized values */
        memcpy(r->host, v, n);
        r->host[n] = 0;
        return 1;
    }
    if (strncmp(line, "Connection: keep-alive", 22) == 0) {
        r->keep_alive = 1;
        return 1;
    }
    return 0;
}

NOINLINE static int valid_header(const char* line) {
    for (const char* p = line; *p; ++p)
        if ((unsigned char)*p < 0x20 && *p != '\r' && *p != '\n') return 0;
    return strchr(line, ':') != NULL;
}

NOINLINE static int route(const struct request* r) {
    switch (hash_path(r->path) % 7) {
        case 0: return 200;
        case 1: return 301;
        case 2: return 403;
        case 3: return 404;
        case 4: return 500;
        case 5: return 503;
        default: return 418;
    }
}

NOINLINE static void log_request(const struct request* r, int status) {
    fprintf(stderr, "%s %s host=%s status=%d keep-alive=%d timeout=%d\n", r->method, r->path, r->host, status,
            r->keep_alive, r->timeout);
}

int main(int argc, char** argv) {
    struct request r;
    memset(&r, 0, sizeof r);
    r.timeout = TIMEOUT_MS;
    if (argc < 3 || parse_method(&r, argv[1]) < 0) return 2;
    snprintf(r.path, sizeof r.path, "%s", argv[2]);
    for (int i = 3; i < argc; ++i) {
        if (!valid_header(argv[i]) || parse_header(&r, argv[i]) < 0) return 4;
    }
    int status = route(&r);
    log_request(&r, status);
    return status == 200 ? 0 : 1;
}
