#include "shadowsocks.h"

#include "crypto.h"

#include <cstring>

namespace {

void nonceBytes(unsigned int counter, unsigned char out[12]) {
    std::memset(out, 0, 12);
    out[0] = static_cast<unsigned char>(counter);
    out[1] = static_cast<unsigned char>(counter >> 8);
    out[2] = static_cast<unsigned char>(counter >> 16);
    out[3] = static_cast<unsigned char>(counter >> 24);
}

bool sealOnce(SsStream* stream, const unsigned char* plain, int len, std::string* out) {
    unsigned char nonce[12];
    nonceBytes(stream->nonce, nonce);
    unsigned char buf[16 + 0x3FFF + 16];
    int n = 0;
    if (!aeadEncrypt(stream->cipher, stream->subkey, nonce, 0, 0, plain, len, buf, &n))
        return false;
    stream->nonce += 1;
    out->append(reinterpret_cast<char*>(buf), n);
    return true;
}

}  // namespace

bool ssDeriveSubkey(const char* cipher, const unsigned char* master, int keyLen,
                    const unsigned char* salt, SsStream* out) {
    if (!cipher || !master || !salt || !out || keyLen <= 0 || keyLen > 32)
        return false;
    std::memset(out, 0, sizeof(*out));
    for (int i = 0; cipher[i] && i < static_cast<int>(sizeof(out->cipher) - 1); ++i)
        out->cipher[i] = cipher[i];
    out->keyLen = keyLen;
    const char info[] = "ss-subkey";
    return hkdfSha1(master, keyLen, salt, keyLen,
                    reinterpret_cast<const unsigned char*>(info), 9,
                    out->subkey, keyLen);
}

bool ssSeal(SsStream* stream, const unsigned char* plain, int len, std::string* out) {
    if (!stream || !out || len < 0 || (len > 0 && !plain))
        return false;
    int off = 0;
    do {
        int n = len - off;
        if (n > 0x3FFF)
            n = 0x3FFF;
        unsigned char hdr[2];
        hdr[0] = static_cast<unsigned char>((n >> 8) & 0x3f);
        hdr[1] = static_cast<unsigned char>(n);
        if (!sealOnce(stream, hdr, 2, out))
            return false;
        if (!sealOnce(stream, plain + off, n, out))
            return false;
        off += n;
    } while (off < len);
    return true;
}

int ssOpen(SsStream* stream, const unsigned char* data, int len, std::string* plain) {
    if (!stream || !data || !plain || len < 0)
        return -1;
    int off = 0;
    while (off + 2 + 16 <= len) {
        unsigned char nonce[12];
        nonceBytes(stream->nonce, nonce);
        unsigned char hdr[8];
        int hdrLen = 0;
        if (!aeadDecrypt(stream->cipher, stream->subkey, nonce, 0, 0, data + off, 2 + 16, hdr, &hdrLen) ||
            hdrLen != 2)
            return -1;
        int size = (hdr[0] << 8) | hdr[1];
        if (size > 0x3FFF)
            return -1;
        if (off + 2 + 16 + size + 16 > len)
            return off;
        stream->nonce += 1;
        nonceBytes(stream->nonce, nonce);
        unsigned char body[0x3FFF];
        int bodyLen = 0;
        if (!aeadDecrypt(stream->cipher, stream->subkey, nonce, 0, 0,
                         data + off + 2 + 16, size + 16, body, &bodyLen) ||
            bodyLen != size)
            return -1;
        stream->nonce += 1;
        if (size > 0)
            plain->append(reinterpret_cast<char*>(body), size);
        off += 2 + 16 + size + 16;
    }
    return off;
}

bool ssEncodeAddress(int atyp, const std::string& host, int port, std::string* out) {
    if (!out || port < 1 || port > 65535)
        return false;
    out->clear();
    if (atyp == 1) {
        if (host.size() != 4)
            return false;
        out->push_back(1);
        out->append(host);
    } else if (atyp == 4) {
        if (host.size() != 16)
            return false;
        out->push_back(4);
        out->append(host);
    } else if (atyp == 3) {
        if (host.empty() || host.size() > 255)
            return false;
        out->push_back(3);
        out->push_back(static_cast<char>(host.size()));
        out->append(host);
    } else {
        return false;
    }
    out->push_back(static_cast<char>((port >> 8) & 0xff));
    out->push_back(static_cast<char>(port & 0xff));
    return true;
}
