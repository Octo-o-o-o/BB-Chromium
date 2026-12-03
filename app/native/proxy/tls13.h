#ifndef BB10_PROXY_TLS13_H
#define BB10_PROXY_TLS13_H

#include <string>

/* TLS 1.3 client for one connection. Certificate is not checked.
 * secret is 96 bytes: client random, legacy session id, X25519 scalar. */
struct TlsClient {
    std::string incoming;
    std::string outgoing;
    std::string pendingHs;
    std::string transcript;
    std::string appIn;
    unsigned char priv[32];
    unsigned char hsSecret[32];
    unsigned char cHsSecret[32];
    unsigned char sHsSecret[32];
    unsigned char cHsKey[16];
    unsigned char cHsIv[12];
    unsigned char sHsKey[16];
    unsigned char sHsIv[12];
    unsigned char cAppKey[16];
    unsigned char cAppIv[12];
    unsigned char sAppKey[16];
    unsigned char sAppIv[12];
    unsigned char readKey[16];
    unsigned char readIv[12];
    unsigned char writeKey[16];
    unsigned char writeIv[12];
    unsigned long long readSeq;
    unsigned long long writeSeq;
    int stage;
    bool dead;
    bool ready;
    bool switchRead;

    TlsClient();
    bool start(const std::string& sni, const std::string& alpn, const unsigned char secret[96]);
    bool intake(const unsigned char* data, int len);
    bool writeApp(const unsigned char* data, int len);
};

bool x25519(unsigned char out[32], const unsigned char scalar[32], const unsigned char point[32]);
bool x25519Base(unsigned char out[32], const unsigned char scalar[32]);

#endif
