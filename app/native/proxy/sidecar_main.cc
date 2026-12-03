#include "crypto.h"
#include "netcheck.h"
#include "shadowsocks.h"
#include "socks5.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <vector>

namespace {

const int kPort = 17890;
const int kMaxConn = 64;
const int kMaxBuf = 65536;

struct Endpoint {
    sockaddr_storage addr;
    socklen_t len;
};

struct Conn {
    int client;
    int remote;
    int phase;
    SocksReader socks;
    SsStream send;
    SsStream recv;
    bool sendReady;
    bool recvReady;
    int saltNeed;
    int saltGot;
    unsigned char salt[32];
    std::string toClient;
    std::string toRemote;
    std::string pending;
    time_t touched;
    int addrAt;
    bool opened;
    Conn() : client(-1), remote(-1), phase(0), sendReady(false), recvReady(false),
             saltNeed(0), saltGot(0), touched(0), addrAt(0), opened(false) {}
};

std::vector<Endpoint> g_targets;
RuntimeNode g_node;
bool g_trace = false;

void die(const char* message) {
    fprintf(stderr, "%s\n", message);
    exit(1);
}

bool fillRandom(unsigned char* out, int n) {
    FILE* file = fopen("/dev/urandom", "rb");
    if (!file)
        file = fopen("/dev/random", "rb");
    if (!file)
        return false;
    size_t got = fread(out, 1, static_cast<size_t>(n), file);
    fclose(file);
    return got == static_cast<size_t>(n);
}

void setNonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

bool readFile(const char* path, std::string* out) {
    FILE* file = fopen(path, "rb");
    if (!file)
        return false;
    char buf[4096];
    while (true) {
        size_t n = fread(buf, 1, sizeof(buf), file);
        if (n > 0)
            out->append(buf, n);
        if (n < sizeof(buf))
            break;
    }
    fclose(file);
    return true;
}

bool resolveNode() {
    addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    char port[8];
    snprintf(port, sizeof(port), "%d", g_node.port);
    addrinfo* info = 0;
    if (getaddrinfo(g_node.server.c_str(), port, &hints, &info) != 0)
        return false;
    for (addrinfo* it = info; it; it = it->ai_next) {
        if (!it->ai_addr || it->ai_addrlen > sizeof(sockaddr_storage))
            continue;
        const unsigned char* raw = 0;
        int family = 0;
        int len = 0;
        if (it->ai_family == AF_INET) {
            raw = reinterpret_cast<const unsigned char*>(&reinterpret_cast<sockaddr_in*>(it->ai_addr)->sin_addr);
            family = 4;
            len = 4;
        } else if (it->ai_family == AF_INET6) {
            raw = reinterpret_cast<const unsigned char*>(&reinterpret_cast<sockaddr_in6*>(it->ai_addr)->sin6_addr);
            family = 6;
            len = 16;
        } else {
            continue;
        }
        if (rawAddressForbidden(family, raw, len)) {
            freeaddrinfo(info);
            g_targets.clear();
            return false;
        }
        Endpoint ep;
        memset(&ep, 0, sizeof(ep));
        memcpy(&ep.addr, it->ai_addr, it->ai_addrlen);
        ep.len = static_cast<socklen_t>(it->ai_addrlen);
        g_targets.push_back(ep);
    }
    freeaddrinfo(info);
    return !g_targets.empty();
}

int listenLocal() {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(kPort);
    addr.sin_addr.s_addr = htonl(0x7f000001);
    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    if (listen(fd, 16) != 0) {
        close(fd);
        return -1;
    }
    setNonblock(fd);
    return fd;
}

void closeConn(Conn* conn) {
    if (conn->client >= 0)
        close(conn->client);
    if (conn->remote >= 0)
        close(conn->remote);
    conn->client = -1;
    conn->remote = -1;
}

bool startConnect(Conn* conn) {
    if (conn->addrAt >= static_cast<int>(g_targets.size()))
        return false;
    const Endpoint& ep = g_targets[conn->addrAt];
    int fd = socket(ep.addr.ss_family, SOCK_STREAM, 0);
    if (fd < 0)
        return false;
    setNonblock(fd);
    int rc = connect(fd, reinterpret_cast<const sockaddr*>(&ep.addr), ep.len);
    if (rc != 0 && errno != EINPROGRESS) {
        close(fd);
        conn->addrAt += 1;
        return startConnect(conn);
    }
    conn->remote = fd;
    conn->phase = 2;
    conn->touched = time(0);
    return true;
}

bool beginTunnel(Conn* conn) {
    if (conn->socks.atyp == 1 || conn->socks.atyp == 4) {
        int family = conn->socks.atyp == 1 ? 4 : 6;
        if (rawAddressForbidden(family, reinterpret_cast<const unsigned char*>(conn->socks.host.data()),
                                static_cast<int>(conn->socks.host.size()))) {
            socksFailReply(&conn->toClient, 2);
            return false;
        }
    } else if (hostForbidden(conn->socks.host)) {
        socksFailReply(&conn->toClient, 2);
        return false;
    }
    if (g_trace) {
        std::string shown = conn->socks.host;
        if (conn->socks.atyp == 1 && conn->socks.host.size() == 4) {
            char text[32];
            const unsigned char *ip = reinterpret_cast<const unsigned char *>(conn->socks.host.data());
            snprintf(text, sizeof(text), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
            shown = text;
        } else if (conn->socks.atyp != 3) {
            shown = "ipv6";
        }
        if (shown.size() > 255)
            shown.resize(255);
        fprintf(stdout, "CONNECT %s %d\n", shown.c_str(), conn->socks.port);
        fflush(stdout);
        socksFailReply(&conn->toClient, 5);
        return false;
    }
    std::string addr;
    if (!ssEncodeAddress(conn->socks.atyp, conn->socks.host, conn->socks.port, &addr)) {
        socksFailReply(&conn->toClient, 1);
        return false;
    }
    unsigned char salt[32];
    if (!fillRandom(salt, g_node.cipher == "aes-128-gcm" ? 16 : 32)) {
        socksFailReply(&conn->toClient, 1);
        return false;
    }
    unsigned char master[32];
    int keyLen = g_node.cipher == "aes-128-gcm" ? 16 : 32;
    if (!deriveKey(g_node.password.c_str(), static_cast<int>(g_node.password.size()), keyLen, master)) {
        socksFailReply(&conn->toClient, 1);
        return false;
    }
    if (!ssDeriveSubkey(g_node.cipher.c_str(), master, keyLen, salt, &conn->send)) {
        socksFailReply(&conn->toClient, 1);
        return false;
    }
    conn->saltNeed = keyLen;
    conn->toRemote.append(reinterpret_cast<char*>(salt), keyLen);
    if (!ssSeal(&conn->send, reinterpret_cast<const unsigned char*>(addr.data()), static_cast<int>(addr.size()),
                &conn->toRemote)) {
        socksFailReply(&conn->toClient, 1);
        return false;
    }
    conn->sendReady = true;
    return true;
}

void acceptClient(int listenFd, std::vector<Conn>* conns) {
    while (true) {
        int fd = accept(listenFd, 0, 0);
        if (fd < 0)
            return;
        if (static_cast<int>(conns->size()) >= kMaxConn) {
            unsigned char deny[12] = {5, 0, 5, 5, 0, 1, 0, 0, 0, 0, 0, 0};
            send(fd, deny, sizeof(deny), 0);
            close(fd);
            continue;
        }
        setNonblock(fd);
        Conn conn;
        conn.client = fd;
        conn.phase = 1;
        conn.touched = time(0);
        conns->push_back(conn);
    }
}

void pump(std::vector<Conn>* conns, int listenFd) {
    std::vector<pollfd> fds;
    pollfd lfd;
    lfd.fd = listenFd;
    lfd.events = POLLIN;
    lfd.revents = 0;
    fds.push_back(lfd);
    for (size_t i = 0; i < conns->size(); ++i) {
        Conn& conn = (*conns)[i];
        pollfd a;
        a.fd = conn.client;
        a.events = POLLIN;
        if (!conn.toClient.empty())
            a.events = static_cast<short>(a.events | POLLOUT);
        a.revents = 0;
        fds.push_back(a);
        if (conn.remote >= 0) {
            pollfd b;
            b.fd = conn.remote;
            b.events = POLLIN;
            if (conn.phase == 2 || !conn.toRemote.empty())
                b.events = static_cast<short>(b.events | POLLOUT);
            b.revents = 0;
            fds.push_back(b);
        }
    }
    int rc = poll(&fds[0], static_cast<nfds_t>(fds.size()), 200);
    if (rc < 0 && errno == EINTR)
        return;
    time_t now = time(0);
    bool acceptNow = (fds[0].revents & POLLIN) != 0;
    size_t count = conns->size();
    size_t slot = 1;
    for (size_t i = 0; i < count;) {
        Conn& conn = (*conns)[i];
        pollfd clientFd = fds[slot++];
        pollfd remoteFd;
        memset(&remoteFd, 0, sizeof(remoteFd));
        bool hasRemote = conn.remote >= 0;
        if (hasRemote)
            remoteFd = fds[slot++];
        bool drop = false;
        if (now - conn.touched > 90)
            drop = true;
        if (!drop && (clientFd.revents & (POLLERR | POLLHUP | POLLNVAL)))
            drop = true;
        char buf[4096];
        if (!drop && (clientFd.revents & POLLIN)) {
            int n = static_cast<int>(recv(conn.client, buf, sizeof(buf), 0));
            if (n <= 0) {
                drop = true;
            } else {
                conn.touched = now;
                if (conn.phase == 1) {
                    if (!socksPush(&conn.socks, reinterpret_cast<unsigned char*>(buf), n))
                        conn.phase = 4;
                    if (!conn.socks.reply.empty()) {
                        conn.toClient.append(conn.socks.reply);
                        conn.socks.reply.clear();
                    }
                    if (conn.socks.phase == 2) {
                        conn.socks.phase = 4;
                        if (!beginTunnel(&conn))
                            conn.phase = 4;
                        else if (!startConnect(&conn)) {
                            socksFailReply(&conn.toClient, 5);
                            conn.phase = 4;
                        }
                    }
                } else if (conn.sendReady) {
                    if (static_cast<int>(conn.toRemote.size()) + n > kMaxBuf) {
                        drop = true;
                    } else if (!ssSeal(&conn.send, reinterpret_cast<unsigned char*>(buf), n, &conn.toRemote)) {
                        drop = true;
                    }
                }
            }
        }
        if (!drop && (clientFd.revents & POLLOUT) && !conn.toClient.empty()) {
            int n = static_cast<int>(send(conn.client, conn.toClient.data(), conn.toClient.size(), 0));
            if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
                drop = true;
            else if (n > 0)
                conn.toClient.erase(0, n);
        }
        if (!drop && hasRemote && conn.phase == 2 && (remoteFd.revents & POLLOUT)) {
            int err = 0;
            socklen_t elen = sizeof(err);
            getsockopt(conn.remote, SOL_SOCKET, SO_ERROR, &err, &elen);
            if (err != 0) {
                close(conn.remote);
                conn.remote = -1;
                conn.addrAt += 1;
                if (!startConnect(&conn))
                    drop = true;
            } else {
                if (!conn.opened) {
                    conn.toClient.append("\x05\x00\x00\x01\x00\x00\x00\x00\x00\x00", 10);
                    conn.opened = true;
                }
                conn.phase = 3;
            }
        }
        if (!drop && hasRemote && conn.phase == 3 && (remoteFd.revents & POLLIN)) {
            int n = static_cast<int>(recv(conn.remote, buf, sizeof(buf), 0));
            if (n <= 0) {
                drop = true;
            } else {
                conn.touched = now;
                conn.pending.append(buf, n);
                if (!conn.recvReady) {
                    if (static_cast<int>(conn.pending.size()) >= conn.saltNeed) {
                        unsigned char master[32];
                        if (!deriveKey(g_node.password.c_str(), static_cast<int>(g_node.password.size()),
                                       conn.saltNeed, master) ||
                            !ssDeriveSubkey(g_node.cipher.c_str(), master, conn.saltNeed,
                                            reinterpret_cast<const unsigned char*>(conn.pending.data()), &conn.recv)) {
                            drop = true;
                        } else {
                            conn.pending.erase(0, conn.saltNeed);
                            conn.recvReady = true;
                        }
                    }
                }
                if (!drop && conn.recvReady && !conn.pending.empty()) {
                    std::string plain;
                    int used = ssOpen(&conn.recv, reinterpret_cast<const unsigned char*>(conn.pending.data()),
                                      static_cast<int>(conn.pending.size()), &plain);
                    if (used < 0)
                        drop = true;
                    else {
                        conn.pending.erase(0, used);
                        if (static_cast<int>(conn.toClient.size() + plain.size()) > kMaxBuf)
                            drop = true;
                        else
                            conn.toClient.append(plain);
                    }
                }
            }
        }
        if (!drop && hasRemote && (remoteFd.revents & POLLOUT) && conn.phase == 3 && !conn.toRemote.empty()) {
            int n = static_cast<int>(send(conn.remote, conn.toRemote.data(), conn.toRemote.size(), 0));
            if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
                drop = true;
            else if (n > 0) {
                conn.toRemote.erase(0, n);
                conn.touched = now;
            }
        }
        if (conn.phase == 4 && conn.toClient.empty())
            drop = true;
        if (drop) {
            closeConn(&conn);
            conns->erase(conns->begin() + static_cast<int>(i));
            --count;
            continue;
        }
        ++i;
    }
    if (acceptNow)
        acceptClient(listenFd, conns);
}

int selfTest() {
    unsigned char master[16];
    if (!deriveKey("password", 8, 16, master))
        return 1;
    unsigned char salt[16];
    for (int i = 0; i < 16; ++i)
        salt[i] = static_cast<unsigned char>(i + 1);
    SsStream a, b;
    if (!ssDeriveSubkey("aes-128-gcm", master, 16, salt, &a))
        return 1;
    if (!ssDeriveSubkey("aes-128-gcm", master, 16, salt, &b))
        return 1;
    std::string addr;
    if (!ssEncodeAddress(3, "example.com", 443, &addr))
        return 1;
    std::string boxed;
    if (!ssSeal(&a, reinterpret_cast<const unsigned char*>(addr.data()), static_cast<int>(addr.size()), &boxed))
        return 1;
    std::string plain;
    if (ssOpen(&b, reinterpret_cast<const unsigned char*>(boxed.data()), static_cast<int>(boxed.size()), &plain) !=
            static_cast<int>(boxed.size()) ||
        plain != addr)
        return 1;
    int fd = listenLocal();
    if (fd < 0) {
        fprintf(stderr, "本机端口 17890 被占用\n");
        return 1;
    }
    close(fd);
    fprintf(stdout, "SELFTEST_OK\n");
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0)
        return selfTest();
    if (argc == 2 && strcmp(argv[1], "--trace") == 0) {
        g_trace = true;
    } else if (argc == 3 && strcmp(argv[1], "--config") == 0) {
        if (!runtimePathAllowed(argv[2]))
            die("配置路径无效");
        std::string json;
        if (!readFile(argv[2], &json))
            die("配置无法读取");
        std::string error;
        if (!parseRuntimeJson(json, &g_node, &error))
            die(error.c_str());
        if (!resolveNode())
            die("节点地址无效");
    } else {
        die("参数无效");
    }
    int fd = listenLocal();
    if (fd < 0)
        die("本机端口 17890 被占用");
    fprintf(stdout, "READY\n");
    fflush(stdout);
    std::vector<Conn> conns;
    while (true)
        pump(&conns, fd);
    return 0;
}
