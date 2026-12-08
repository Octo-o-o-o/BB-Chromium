#include "anytls.h"
#include "crypto.h"
#include "netcheck.h"
#include "shadowsocks.h"
#include "socks5.h"
#include "tls13.h"

#include <netinet/tcp.h>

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

int anyRange(int lo, int hi, void* ctx) {
    (void)ctx;
    if (hi <= lo)
        return lo;
    unsigned char buf[2];
    if (!fillRandom(buf, 2))
        return lo;
    unsigned int span = static_cast<unsigned int>(hi - lo) + 1;
    return lo + static_cast<int>(((buf[0] << 8) | buf[1]) % span);
}

struct AnyStream {
    int client;
    unsigned int id;
    int phase;
    SocksReader socks;
    std::string toClient;
    std::string pending;
    bool replied;
    bool sentFin;
    bool gotFin;
    time_t touched;
    AnyStream() : client(-1), id(0), phase(0), replied(false), sentFin(false), gotFin(false), touched(0) {}
};

struct AnySession {
    int fd;
    int phase;
    TlsClient tls;
    PaddingScheme padding;
    std::string tcpOut;
    std::string plain;
    unsigned int nextId;
    int pkt;
    bool authed;
    int serverVersion;
    time_t touched;
    std::vector<AnyStream> streams;
    AnySession() : fd(-1), phase(0), nextId(1), pkt(0), authed(false), serverVersion(0), touched(0) {}
};

AnySession g_any;
PaddingScheme g_nextPad;

void drainTls() {
    if (!g_any.tls.outgoing.empty()) {
        g_any.tcpOut.append(g_any.tls.outgoing);
        g_any.tls.outgoing.clear();
    }
    if (!g_any.tls.appIn.empty()) {
        g_any.plain.append(g_any.tls.appIn);
        g_any.tls.appIn.clear();
    }
}

void failSession() {
    if (g_any.fd >= 0)
        close(g_any.fd);
    g_any.fd = -1;
    g_any.phase = 0;
    g_any.authed = false;
    g_any.tcpOut.clear();
    g_any.plain.clear();
    g_any.tls = TlsClient();
    for (size_t i = 0; i < g_any.streams.size(); ++i) {
        AnyStream& stream = g_any.streams[i];
        if (!stream.replied)
            socksFailReply(&stream.toClient, 5);
        stream.phase = 4;
        stream.gotFin = true;
    }
}

bool writeChunks(const std::string& payload) {
    if (!g_any.authed || g_any.tls.dead)
        return false;
    g_any.pkt += 1;
    std::vector<std::string> writes;
    anytlsChunk(g_any.padding, g_any.pkt, payload, anyRange, 0, &writes);
    for (size_t i = 0; i < writes.size(); ++i) {
        if (!g_any.tls.writeApp(reinterpret_cast<const unsigned char*>(writes[i].data()),
                                static_cast<int>(writes[i].size())))
            return false;
    }
    drainTls();
    return true;
}

bool sendFrame(unsigned char cmd, unsigned int id, const std::string& data) {
    std::string frame;
    if (!anytlsFrame(cmd, id, data, &frame))
        return false;
    return writeChunks(frame);
}

AnyStream* findStream(unsigned int id) {
    for (size_t i = 0; i < g_any.streams.size(); ++i) {
        if (g_any.streams[i].id == id && g_any.streams[i].phase != 4)
            return &g_any.streams[i];
    }
    return 0;
}

void openStream(AnyStream* stream) {
    if (stream->replied)
        return;
    socksSuccessReply(&stream->toClient);
    stream->replied = true;
    stream->phase = 3;
    if (!stream->pending.empty()) {
        std::string payload;
        if (anytlsFrame(kAnyPsh, stream->id, stream->pending, &payload))
            writeChunks(payload);
        stream->pending.clear();
    }
}

bool startAnySession() {
    if (g_targets.empty())
        return false;
    const Endpoint& ep = g_targets[0];
    int fd = socket(ep.addr.ss_family, SOCK_STREAM, 0);
    if (fd < 0)
        return false;
    setNonblock(fd);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    int rc = connect(fd, reinterpret_cast<const sockaddr*>(&ep.addr), ep.len);
    if (rc != 0 && errno != EINPROGRESS) {
        close(fd);
        return false;
    }
    g_any.fd = fd;
    g_any.phase = 1;
    g_any.touched = time(0);
    g_any.tls = TlsClient();
    g_any.authed = false;
    g_any.pkt = 0;
    g_any.serverVersion = 0;
    g_any.tcpOut.clear();
    g_any.plain.clear();
    if (!(g_nextPad.stop > 0 ? (g_any.padding = g_nextPad, true) : paddingDefault(&g_any.padding))) {
        close(fd);
        g_any.fd = -1;
        g_any.phase = 0;
        return false;
    }
    return true;
}

bool beginTls() {
    unsigned char secret[96];
    if (!fillRandom(secret, 96))
        return false;
    std::string sni = g_node.sni;
    if (sni.empty()) {
        bool numeric = true;
        for (size_t i = 0; i < g_node.server.size(); ++i) {
            char c = g_node.server[i];
            if (!((c >= '0' && c <= '9') || c == '.' || c == ':'))
                numeric = false;
        }
        if (!numeric)
            sni = g_node.server;
    }
    if (!g_any.tls.start(sni, g_node.alpn, secret))
        return false;
    drainTls();
    g_any.phase = 2;
    return true;
}

bool sendAuth() {
    std::string auth;
    if (!anytlsAuth(g_node.password, anytlsInitialPadding(g_any.padding), &auth))
        return false;
    if (!g_any.tls.writeApp(reinterpret_cast<const unsigned char*>(auth.data()), static_cast<int>(auth.size())))
        return false;
    drainTls();
    g_any.authed = true;
    g_any.pkt = 0;
    g_any.touched = time(0);
    return true;
}

bool queueOpen(AnyStream* stream) {
    std::string addr;
    if (!ssEncodeAddress(stream->socks.atyp, stream->socks.host, stream->socks.port, &addr))
        return false;
    std::string payload;
    if (g_any.pkt == 0) {
        std::string settings;
        if (!anytlsSettings(g_any.padding, &settings))
            return false;
        payload.append(settings);
    }
    std::string syn;
    std::string psh;
    if (!anytlsFrame(kAnySyn, stream->id, std::string(), &syn) || !anytlsFrame(kAnyPsh, stream->id, addr, &psh))
        return false;
    payload.append(syn);
    payload.append(psh);
    if (!writeChunks(payload))
        return false;
    stream->phase = 2;
    if (g_any.serverVersion > 0 && g_any.serverVersion < 2)
        openStream(stream);
    return true;
}

void openWaitingStreams() {
    for (size_t i = 0; i < g_any.streams.size(); ++i) {
        if (g_any.streams[i].phase == 2)
            openStream(&g_any.streams[i]);
    }
}

void handleFrames() {
    while (true) {
        AnyFrame frame;
        int used = anytlsReadFrame(g_any.plain, &frame);
        if (used <= 0)
            break;
        g_any.plain.erase(0, used);
        if (frame.cmd == kAnyWaste)
            continue;
        if (frame.cmd == kAnyServerSettings) {
            int version = anytlsSettingValue(frame.data, "v");
            if (version > 0)
                g_any.serverVersion = version;
            if (g_any.serverVersion > 0 && g_any.serverVersion < 2)
                openWaitingStreams();
            continue;
        }
        if (frame.cmd == kAnyUpdatePadding) {
            PaddingScheme updated;
            if (paddingParse(frame.data, &updated))
                g_nextPad = updated;
            continue;
        }
        if (frame.cmd == kAnyHeartRequest) {
            sendFrame(kAnyHeartResponse, 0, std::string());
            continue;
        }
        if (frame.cmd == kAnyAlert) {
            failSession();
            return;
        }
        AnyStream* stream = findStream(frame.streamId);
        if (!stream)
            continue;
        if (frame.cmd == kAnySynAck) {
            if (!frame.data.empty()) {
                if (!stream->replied)
                    socksFailReply(&stream->toClient, 5);
                stream->replied = true;
                stream->phase = 4;
            } else {
                openStream(stream);
            }
        } else if (frame.cmd == kAnyPsh) {
            if (stream->phase == 2)
                openStream(stream);
            if (stream->toClient.size() + frame.data.size() > 256 * 1024)
                stream->phase = 4;
            else
                stream->toClient.append(frame.data);
        } else if (frame.cmd == kAnyFin) {
            stream->gotFin = true;
            if (stream->phase == 2)
                openStream(stream);
        }
    }
}

void anytlsLoop(int listenFd) {
    std::vector<pollfd> fds;
    while (true) {
        fds.clear();
        pollfd listenPoll;
        listenPoll.fd = listenFd;
        listenPoll.events = POLLIN;
        listenPoll.revents = 0;
        fds.push_back(listenPoll);
        if (g_any.fd >= 0) {
            pollfd remote;
            remote.fd = g_any.fd;
            remote.events = POLLIN;
            if (!g_any.tcpOut.empty() || g_any.phase == 1)
                remote.events = static_cast<short>(remote.events | POLLOUT);
            remote.revents = 0;
            fds.push_back(remote);
        }
        for (size_t i = 0; i < g_any.streams.size(); ++i) {
            pollfd client;
            client.fd = g_any.streams[i].client;
            client.events = POLLIN;
            if (!g_any.streams[i].toClient.empty())
                client.events = static_cast<short>(client.events | POLLOUT);
            client.revents = 0;
            fds.push_back(client);
        }
        int rc = poll(&fds[0], static_cast<nfds_t>(fds.size()), 1000);
        if (rc < 0 && errno != EINTR)
            continue;
        time_t now = time(0);
        if (fds[0].revents & POLLIN) {
            while (true) {
                int fd = accept(listenFd, 0, 0);
                if (fd < 0)
                    break;
                if (static_cast<int>(g_any.streams.size()) >= kMaxConn) {
                    unsigned char deny[12] = {5, 0, 5, 5, 0, 1, 0, 0, 0, 0, 0, 0};
                    send(fd, deny, sizeof(deny), 0);
                    close(fd);
                    continue;
                }
                setNonblock(fd);
                AnyStream stream;
                stream.client = fd;
                stream.phase = 1;
                stream.touched = now;
                g_any.streams.push_back(stream);
            }
        }
        int slot = 1;
        if (g_any.fd >= 0) {
            pollfd remote = fds[slot++];
            if (g_any.phase == 1 && (remote.revents & POLLOUT)) {
                int error = 0;
                socklen_t len = sizeof(error);
                getsockopt(g_any.fd, SOL_SOCKET, SO_ERROR, &error, &len);
                if (error != 0 || !beginTls())
                    failSession();
            } else if (g_any.phase >= 2) {
                if (remote.revents & (POLLERR | POLLHUP | POLLNVAL))
                    failSession();
                if (g_any.fd >= 0 && (remote.revents & POLLIN)) {
                    char buf[8192];
                    int n = static_cast<int>(recv(g_any.fd, buf, sizeof(buf), 0));
                    if (n <= 0)
                        failSession();
                    else if (!g_any.tls.intake(reinterpret_cast<unsigned char*>(buf), n))
                        failSession();
                    else {
                        drainTls();
                        if (g_any.tls.ready && !g_any.authed && !sendAuth())
                            failSession();
                        handleFrames();
                    }
                }
                if (g_any.fd >= 0 && (remote.revents & POLLOUT) && !g_any.tcpOut.empty()) {
                    int n = static_cast<int>(send(g_any.fd, g_any.tcpOut.data(), g_any.tcpOut.size(), 0));
                    if (n > 0)
                        g_any.tcpOut.erase(0, n);
                    else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
                        failSession();
                }
            }
        }
        for (size_t i = 0; i < g_any.streams.size();) {
            AnyStream& stream = g_any.streams[i];
            pollfd client = fds[slot++];
            bool drop = false;
            if (now - stream.touched > 90)
                drop = true;
            if (client.revents & (POLLERR | POLLHUP | POLLNVAL))
                drop = true;
            if (!drop && (client.revents & POLLIN) && stream.phase != 4) {
                char buf[4096];
                int n = static_cast<int>(recv(stream.client, buf, sizeof(buf), 0));
                if (n <= 0) {
                    if (stream.phase == 3 && !stream.sentFin) {
                        sendFrame(kAnyFin, stream.id, std::string());
                        stream.sentFin = true;
                    }
                    stream.gotFin = true;
                } else {
                    stream.touched = now;
                    if (stream.phase == 1) {
                        if (!socksPush(&stream.socks, reinterpret_cast<unsigned char*>(buf), n))
                            stream.phase = 4;
                        if (!stream.socks.reply.empty()) {
                            stream.toClient.append(stream.socks.reply);
                            stream.socks.reply.clear();
                        }
                        if (stream.socks.phase == 2) {
                            stream.socks.phase = 4;
                            bool forbidden = false;
                            if (stream.socks.atyp == 1 || stream.socks.atyp == 4) {
                                int family = stream.socks.atyp == 1 ? 4 : 6;
                                forbidden = rawAddressForbidden(family,
                                    reinterpret_cast<const unsigned char*>(stream.socks.host.data()),
                                    static_cast<int>(stream.socks.host.size()));
                            } else {
                                forbidden = hostForbidden(stream.socks.host);
                            }
                            if (forbidden) {
                                socksFailReply(&stream.toClient, 2);
                                stream.replied = true;
                                stream.phase = 4;
                            } else if (g_any.phase == 0 && !startAnySession()) {
                                socksFailReply(&stream.toClient, 5);
                                stream.replied = true;
                                stream.phase = 4;
                            } else if (g_any.authed) {
                                stream.id = g_any.nextId++;
                                if (!queueOpen(&stream))
                                    stream.phase = 4;
                            } else {
                                stream.phase = 5;
                            }
                        }
                    } else if (stream.phase == 2 || stream.phase == 5) {
                        if (stream.pending.size() + static_cast<size_t>(n) > 65536)
                            drop = true;
                        else
                            stream.pending.append(buf, n);
                    } else if (stream.phase == 3) {
                        std::string payload(buf, n);
                        std::string frame;
                        if (!anytlsFrame(kAnyPsh, stream.id, payload, &frame) || !writeChunks(frame))
                            drop = true;
                    }
                }
            }
            if (!drop && (client.revents & POLLOUT) && !stream.toClient.empty()) {
                int n = static_cast<int>(send(stream.client, stream.toClient.data(), stream.toClient.size(), 0));
                if (n > 0) {
                    stream.toClient.erase(0, n);
                    stream.touched = now;
                } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                    drop = true;
                }
            }
            if (stream.phase == 5 && g_any.authed) {
                stream.id = g_any.nextId++;
                if (!queueOpen(&stream))
                    drop = true;
            }
            if (stream.gotFin && stream.toClient.empty())
                drop = true;
            if (stream.phase == 4 && stream.toClient.empty())
                drop = true;
            if (drop) {
                if (stream.client >= 0)
                    close(stream.client);
                g_any.streams.erase(g_any.streams.begin() + static_cast<int>(i));
                continue;
            }
            ++i;
        }
        if (g_any.phase == 1 && now - g_any.touched > 15)
            failSession();
        if (g_any.authed && g_any.serverVersion == 0 && now - g_any.touched > 3)
            openWaitingStreams();
    }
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
        fprintf(stderr, "proxy_err_port_in_use\n");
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
            die("proxy_err_bad_cfg_path");
        std::string json;
        if (!readFile(argv[2], &json))
            die("proxy_err_cfg_unreadable");
        std::string error;
        if (!parseRuntimeJson(json, &g_node, &error))
            die(error.c_str());
        if (!resolveNode())
            die("proxy_err_bad_server");
    } else {
        die("proxy_err_bad_args");
    }
    int fd = listenLocal();
    if (fd < 0)
        die("proxy_err_port_in_use");
    fprintf(stdout, "READY\n");
    fflush(stdout);
    if (g_node.type == "anytls")
        anytlsLoop(fd);
    std::vector<Conn> conns;
    while (true)
        pump(&conns, fd);
    return 0;
}
