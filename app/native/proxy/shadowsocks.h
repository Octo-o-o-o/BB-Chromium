#ifndef BB10_PROXY_SHADOWSOCKS_H
#define BB10_PROXY_SHADOWSOCKS_H

#include <string>

struct SsStream {
    char cipher[40];
    unsigned char subkey[32];
    int keyLen;
    unsigned int nonce;
    SsStream() : keyLen(0), nonce(0) { cipher[0] = 0; }
};

bool ssDeriveSubkey(const char* cipher, const unsigned char* master, int keyLen,
                    const unsigned char* salt, SsStream* out);
bool ssSeal(SsStream* stream, const unsigned char* plain, int len, std::string* out);
int ssOpen(SsStream* stream, const unsigned char* data, int len, std::string* plain);
bool ssEncodeAddress(int atyp, const std::string& host, int port, std::string* out);

#endif
