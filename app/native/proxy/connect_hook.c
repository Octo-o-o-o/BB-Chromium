/* Redirect non-loopback TCP connects through a local SOCKS5 proxy.
 * Enabled only when BB10_SOCKS=127.0.0.1:17890 is set. The handshake finishes
 * before connect() returns, including when the caller used a non-blocking socket.
 */
#include "rules.h"

#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int (*real_connect)(int, const struct sockaddr *, socklen_t);
static int (*real_getaddrinfo)(const char *, const char *, const struct addrinfo *, struct addrinfo **);
static int inside;

struct Remembered {
    char host[256];
    unsigned char ip[16];
    int len;
};

static struct Remembered g_seen[64];
static int g_seen_at;

static void remember_addr(const char *host, const void *ip, int len) {
    struct Remembered *slot;
    if (!host || !host[0] || !ip || (len != 4 && len != 16))
        return;
    slot = &g_seen[g_seen_at++ % 64];
    memset(slot, 0, sizeof(*slot));
    strncpy(slot->host, host, sizeof(slot->host) - 1);
    memcpy(slot->ip, ip, (size_t)len);
    slot->len = len;
}

static int copy_host_for_addr(const void *ip, int len, char *out, int out_len) {
    int i;
    for (i = 0; i < 64; ++i) {
        if (g_seen[i].len == len && memcmp(g_seen[i].ip, ip, (size_t)len) == 0) {
            strncpy(out, g_seen[i].host, (size_t)(out_len - 1));
            out[out_len - 1] = 0;
            return 1;
        }
    }
    return 0;
}

static int wait_fd(int fd, int writing) {
    struct pollfd pollfd;
    int rc;
    pollfd.fd = fd;
    pollfd.events = writing ? POLLOUT : POLLIN;
    do {
        rc = poll(&pollfd, 1, 8000);
    } while (rc < 0 && errno == EINTR);
    return rc > 0;
}

static int write_full(int fd, const unsigned char *data, int size) {
    int sent = 0;
    while (sent < size) {
        int wrote;
        if (!wait_fd(fd, 1))
            return -1;
        wrote = send(fd, data + sent, (size_t)(size - sent), 0);
        if (wrote <= 0)
            return -1;
        sent += wrote;
    }
    return 0;
}

static int read_full(int fd, unsigned char *data, int size) {
    int got = 0;
    while (got < size) {
        int piece;
        if (!wait_fd(fd, 0))
            return -1;
        piece = recv(fd, data + got, (size_t)(size - got), 0);
        if (piece <= 0)
            return -1;
        got += piece;
    }
    return 0;
}

static int loopback(const struct sockaddr *addr) {
    if (addr->sa_family == AF_INET) {
        unsigned int ip = ntohl(((const struct sockaddr_in *)addr)->sin_addr.s_addr);
        return (ip >> 24) == 127 || ip == 0;
    }
    if (addr->sa_family == AF_INET6) {
        const unsigned char *bytes = ((const struct sockaddr_in6 *)addr)->sin6_addr.s6_addr;
        int i;
        for (i = 0; i < 10; ++i) {
            if (bytes[i] != 0)
                break;
        }
        if (i == 10 && bytes[10] == 0xff && bytes[11] == 0xff)
            return bytes[12] == 127 || (bytes[12] == 0 && bytes[13] == 0 && bytes[14] == 0 && bytes[15] == 0);
        for (i = 0; i < 15; ++i) {
            if (bytes[i] != 0)
                return 0;
        }
        return bytes[15] == 1 || bytes[15] == 0;
    }
    return 0;
}

static int socks_connect(int fd, const struct sockaddr *dest) {
    unsigned char hello[3];
    unsigned char reply[2];
    unsigned char request[22];
    unsigned char response[22];
    int request_len;
    hello[0] = 5;
    hello[1] = 1;
    hello[2] = 0;
    if (write_full(fd, hello, 3) != 0 || read_full(fd, reply, 2) != 0 || reply[0] != 5 || reply[1] != 0)
        return -1;
    request[0] = 5;
    request[1] = 1;
    request[2] = 0;
    if (dest->sa_family == AF_INET) {
        const struct sockaddr_in *in = (const struct sockaddr_in *)dest;
        request[3] = 1;
        memcpy(request + 4, &in->sin_addr, 4);
        memcpy(request + 8, &in->sin_port, 2);
        request_len = 10;
    } else if (dest->sa_family == AF_INET6) {
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)dest;
        request[3] = 4;
        memcpy(request + 4, &in6->sin6_addr, 16);
        memcpy(request + 20, &in6->sin6_port, 2);
        request_len = 22;
    } else {
        return -1;
    }
    if (write_full(fd, request, request_len) != 0 || read_full(fd, response, 4) != 0 || response[1] != 0)
        return -1;
    if (response[3] == 1)
        return read_full(fd, response, 6);
    if (response[3] == 4)
        return read_full(fd, response, 18);
    if (response[3] == 3) {
        unsigned char length;
        if (read_full(fd, &length, 1) != 0)
            return -1;
        return read_full(fd, response, length + 2);
    }
    return -1;
}

int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **res) {
    int rc;
    const struct addrinfo *item;
    if (!real_getaddrinfo)
        real_getaddrinfo = (int (*)(const char *, const char *, const struct addrinfo *, struct addrinfo **))dlsym(RTLD_NEXT, "getaddrinfo");
    rc = real_getaddrinfo(node, service, hints, res);
    if (rc != 0 || !node || !res || !*res)
        return rc;
    for (item = *res; item; item = item->ai_next) {
        if (item->ai_family == AF_INET && item->ai_addr)
            remember_addr(node, &((struct sockaddr_in *)item->ai_addr)->sin_addr, 4);
        else if (item->ai_family == AF_INET6 && item->ai_addr)
            remember_addr(node, &((struct sockaddr_in6 *)item->ai_addr)->sin6_addr, 16);
    }
    return rc;
}

int connect(int fd, const struct sockaddr *addr, socklen_t len) {
    const char *spec;
    const char *mode;
    const char *host = 0;
    char host_buf[256];
    char mode_buf[16];
    unsigned char ip[16];
    int ip_len = 0;
    int decision;
    char *rules;
    FILE *rules_file;
    int type = 0;
    socklen_t type_len = sizeof(type);
    int flags;
    int rc;
    struct sockaddr_in proxy;
    if (!real_connect)
        real_connect = (int (*)(int, const struct sockaddr *, socklen_t))dlsym(RTLD_NEXT, "connect");
    spec = getenv("BB10_SOCKS");
    if (!spec || !addr || inside || getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &type_len) != 0 ||
        type != SOCK_STREAM || loopback(addr))
        return real_connect(fd, addr, len);
    if (addr->sa_family == AF_INET) {
        memcpy(ip, &((const struct sockaddr_in *)addr)->sin_addr, 4);
        ip_len = 4;
        if (copy_host_for_addr(ip, 4, host_buf, (int)sizeof(host_buf)))
            host = host_buf;
    } else if (addr->sa_family == AF_INET6) {
        memcpy(ip, &((const struct sockaddr_in6 *)addr)->sin6_addr, 16);
        ip_len = 16;
        if (copy_host_for_addr(ip, 16, host_buf, (int)sizeof(host_buf)))
            host = host_buf;
    }
    mode = getenv("BB10_PROXY_MODE");
    if (!mode || !mode[0])
        mode = "global";
    rules = (char *)malloc(1024 * 1024);
    if (rules)
        rules[0] = 0;
    if (rules && getenv("BB10_PROXY_RULES")) {
        rules_file = fopen(getenv("BB10_PROXY_RULES"), "rb");
        if (rules_file) {
            int got = (int)fread(rules, 1, 1024 * 1024 - 1, rules_file);
            fclose(rules_file);
            if (got < 0)
                got = 0;
            rules[got] = 0;
        }
    }
    {
        const char *scan = rules ? rules : "";
        while (*scan) {
            const char *eol = strchr(scan, '\n');
            int length;
            if (!eol)
                eol = scan + strlen(scan);
            while (*scan == ' ' || *scan == '\t')
                ++scan;
            length = (int)(eol - scan);
            if (length > 5 && (scan[0] == 'M' || scan[0] == 'm') && (scan[1] == 'O' || scan[1] == 'o') &&
                (scan[2] == 'D' || scan[2] == 'd') && (scan[3] == 'E' || scan[3] == 'e') && scan[4] == ' ') {
                int copy = length - 5;
                if (copy > (int)sizeof(mode_buf) - 1)
                    copy = (int)sizeof(mode_buf) - 1;
                memcpy(mode_buf, scan + 5, (size_t)copy);
                mode_buf[copy] = 0;
                mode = mode_buf;
                break;
            }
            if (*eol == 0)
                break;
            scan = eol + 1;
        }
    }
    decision = rule_decide(mode, host, ip_len ? ip : 0, ip_len, rules ? rules : "");
    free(rules);
    if (decision == 0)
        return real_connect(fd, addr, len);
    if (decision == 2) {
        errno = ECONNREFUSED;
        return -1;
    }
    inside = 1;
    memset(&proxy, 0, sizeof(proxy));
    proxy.sin_family = AF_INET;
    proxy.sin_port = htons(17890);
    proxy.sin_addr.s_addr = htonl(0x7f000001);
    flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0 && (flags & O_NONBLOCK))
        fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
    rc = real_connect(fd, (struct sockaddr *)&proxy, sizeof(proxy));
    if (rc != 0 && errno == EINPROGRESS) {
        int error = 0;
        socklen_t error_len = sizeof(error);
        if (wait_fd(fd, 1))
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &error_len);
        else
            error = ETIMEDOUT;
        if (error != 0) {
            if (flags >= 0)
                fcntl(fd, F_SETFL, flags);
            errno = error;
            inside = 0;
            return -1;
        }
        rc = 0;
    }
    if (rc == 0 && socks_connect(fd, addr) != 0)
        rc = -1;
    if (flags >= 0)
        fcntl(fd, F_SETFL, flags);
    if (rc != 0)
        errno = ECONNREFUSED;
    inside = 0;
    return rc;
}
