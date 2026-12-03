#ifndef BB10_PROXY_SOCKS5_H
#define BB10_PROXY_SOCKS5_H

#include <string>

struct SocksReader {
    int phase;
    std::string pending;
    int atyp;
    std::string host;
    int port;
    int rep;
    std::string reply;
    SocksReader() : phase(0), atyp(0), port(0), rep(0) {}
};

bool socksPush(SocksReader* reader, const unsigned char* data, int len);
void socksSuccessReply(std::string* out);
void socksFailReply(std::string* out, unsigned char rep);

#endif
