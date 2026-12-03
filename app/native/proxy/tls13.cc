#include "tls13.h"

#include "crypto.h"

#include <cstring>

namespace {

typedef long long Field[16];

void car25519(Field o) {
    for (int i = 0; i < 16; ++i) {
        o[i] += (1LL << 16);
        long long c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c << 16;
    }
}

void sel25519(Field p, Field q, int b) {
    long long mask = ~((long long)b - 1);
    for (int i = 0; i < 16; ++i) {
        long long t = mask & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

void pack25519(unsigned char* o, const Field n) {
    Field t;
    Field m;
    for (int i = 0; i < 16; ++i)
        t[i] = n[i];
    car25519(t);
    car25519(t);
    car25519(t);
    for (int j = 0; j < 2; ++j) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; ++i) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int borrow = (m[15] >> 16) & 1;
        m[14] &= 0xffff;
        sel25519(t, m, 1 - borrow);
    }
    for (int i = 0; i < 16; ++i) {
        o[2 * i] = static_cast<unsigned char>(t[i] & 0xff);
        o[2 * i + 1] = static_cast<unsigned char>(t[i] >> 8);
    }
}

void unpack25519(Field o, const unsigned char* n) {
    for (int i = 0; i < 16; ++i)
        o[i] = n[2 * i] + (static_cast<long long>(n[2 * i + 1]) << 8);
    o[15] &= 0x7fff;
}

void fieldAdd(Field o, const Field a, const Field b) {
    for (int i = 0; i < 16; ++i)
        o[i] = a[i] + b[i];
}

void fieldSub(Field o, const Field a, const Field b) {
    for (int i = 0; i < 16; ++i)
        o[i] = a[i] - b[i];
}

void fieldMul(Field o, const Field a, const Field b) {
    long long t[31];
    for (int i = 0; i < 31; ++i)
        t[i] = 0;
    for (int i = 0; i < 16; ++i) {
        for (int j = 0; j < 16; ++j)
            t[i + j] += a[i] * b[j];
    }
    for (int i = 0; i < 15; ++i)
        t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; ++i)
        o[i] = t[i];
    car25519(o);
    car25519(o);
}

void fieldSq(Field o, const Field a) {
    fieldMul(o, a, a);
}

void inv25519(Field o, const Field in) {
    Field c;
    for (int i = 0; i < 16; ++i)
        c[i] = in[i];
    for (int a = 253; a >= 0; --a) {
        fieldSq(c, c);
        if (a != 2 && a != 4)
            fieldMul(c, c, in);
    }
    for (int i = 0; i < 16; ++i)
        o[i] = c[i];
}

const long long k121665[16] = {0xDB41, 1};

void put16(std::string* out, unsigned int value) {
    out->push_back(static_cast<char>((value >> 8) & 0xff));
    out->push_back(static_cast<char>(value & 0xff));
}

void put24(std::string* out, unsigned int value) {
    out->push_back(static_cast<char>((value >> 16) & 0xff));
    out->push_back(static_cast<char>((value >> 8) & 0xff));
    out->push_back(static_cast<char>(value & 0xff));
}

unsigned int load16(const unsigned char* p) {
    return (static_cast<unsigned int>(p[0]) << 8) | p[1];
}

unsigned int load24(const unsigned char* p) {
    return (static_cast<unsigned int>(p[0]) << 16) | (static_cast<unsigned int>(p[1]) << 8) | p[2];
}

bool expandLabel(const unsigned char* secret, int secretLen, const char* label,
                 const unsigned char* ctx, int ctxLen, unsigned char* out, int outLen) {
    unsigned char info[160];
    int labelLen = 6 + static_cast<int>(std::strlen(label));
    if (labelLen > 255 || ctxLen < 0 || ctxLen > 32 || outLen <= 0 || outLen > 255)
        return false;
    int n = 0;
    info[n++] = static_cast<unsigned char>(outLen >> 8);
    info[n++] = static_cast<unsigned char>(outLen);
    info[n++] = static_cast<unsigned char>(labelLen);
    std::memcpy(info + n, "tls13 ", 6);
    n += 6;
    std::memcpy(info + n, label, std::strlen(label));
    n += static_cast<int>(std::strlen(label));
    info[n++] = static_cast<unsigned char>(ctxLen);
    if (ctxLen > 0)
        std::memcpy(info + n, ctx, ctxLen);
    n += ctxLen;
    return hkdfExpandSha256(secret, secretLen, info, n, out, outLen);
}

void xorSeq(unsigned char nonce[12], const unsigned char iv[12], unsigned long long seq) {
    std::memcpy(nonce, iv, 12);
    for (int i = 0; i < 8; ++i)
        nonce[4 + i] = static_cast<unsigned char>(nonce[4 + i] ^ static_cast<unsigned char>(seq >> (8 * (7 - i))));
}

bool sealRecord(const unsigned char key[16], const unsigned char iv[12], unsigned long long seq,
                unsigned char inner, const unsigned char* data, int len, std::string* out) {
    if (len < 0 || len > 16000)
        return false;
    int plainLen = len + 1;
    unsigned char* plain = new unsigned char[plainLen];
    if (len > 0)
        std::memcpy(plain, data, len);
    plain[len] = inner;
    unsigned char nonce[12];
    xorSeq(nonce, iv, seq);
    int cipherLen = plainLen + 16;
    unsigned char* cipher = new unsigned char[cipherLen];
    unsigned char aad[5] = {0x17, 0x03, 0x03, static_cast<unsigned char>(cipherLen >> 8),
                            static_cast<unsigned char>(cipherLen)};
    int wrote = 0;
    bool ok = aeadEncrypt("aes-128-gcm", key, nonce, aad, 5, plain, plainLen, cipher, &wrote) && wrote == cipherLen;
    delete[] plain;
    if (!ok) {
        delete[] cipher;
        return false;
    }
    out->append(reinterpret_cast<char*>(aad), 5);
    out->append(reinterpret_cast<char*>(cipher), cipherLen);
    delete[] cipher;
    return true;
}

bool openRecord(const unsigned char key[16], const unsigned char iv[12], unsigned long long seq,
                const unsigned char* cipher, int cipherLen, unsigned char* inner, std::string* plain) {
    if (cipherLen < 17)
        return false;
    unsigned char nonce[12];
    xorSeq(nonce, iv, seq);
    unsigned char aad[5] = {0x17, 0x03, 0x03, static_cast<unsigned char>(cipherLen >> 8),
                            static_cast<unsigned char>(cipherLen)};
    unsigned char* decoded = new unsigned char[cipherLen];
    int wrote = 0;
    bool ok = aeadDecrypt("aes-128-gcm", key, nonce, aad, 5, cipher, cipherLen, decoded, &wrote) && wrote >= 1;
    if (!ok) {
        delete[] decoded;
        return false;
    }
    int end = wrote - 1;
    while (end > 0 && decoded[end] == 0)
        --end;
    *inner = decoded[end];
    plain->append(reinterpret_cast<char*>(decoded), end);
    delete[] decoded;
    return true;
}

bool hashTranscript(const std::string& transcript, unsigned char out[32]) {
    return sha256(reinterpret_cast<const unsigned char*>(transcript.data()), static_cast<int>(transcript.size()), out);
}

bool installHandshake(TlsClient* tls, const unsigned char peer[32]) {
    unsigned char shared[32];
    if (!x25519(shared, tls->priv, peer))
        return false;
    unsigned char zeros[32];
    std::memset(zeros, 0, 32);
    unsigned char empty[32];
    if (!sha256(0, 0, empty))
        return false;
    unsigned char early[32];
    if (!hmacSha256(zeros, 32, zeros, 32, early))
        return false;
    unsigned char derived[32];
    if (!expandLabel(early, 32, "derived", empty, 32, derived, 32))
        return false;
    if (!hmacSha256(derived, 32, shared, 32, tls->hsSecret))
        return false;
    unsigned char th[32];
    if (!hashTranscript(tls->transcript, th))
        return false;
    unsigned char cSecret[32];
    unsigned char sSecret[32];
    if (!expandLabel(tls->hsSecret, 32, "c hs traffic", th, 32, cSecret, 32) ||
        !expandLabel(tls->hsSecret, 32, "s hs traffic", th, 32, sSecret, 32))
        return false;
    if (!expandLabel(cSecret, 32, "key", 0, 0, tls->cHsKey, 16) ||
        !expandLabel(cSecret, 32, "iv", 0, 0, tls->cHsIv, 12) ||
        !expandLabel(sSecret, 32, "key", 0, 0, tls->sHsKey, 16) ||
        !expandLabel(sSecret, 32, "iv", 0, 0, tls->sHsIv, 12))
        return false;
    std::memcpy(tls->cHsSecret, cSecret, 32);
    std::memcpy(tls->sHsSecret, sSecret, 32);
    std::memcpy(tls->readKey, tls->sHsKey, 16);
    std::memcpy(tls->readIv, tls->sHsIv, 12);
    std::memcpy(tls->writeKey, tls->cHsKey, 16);
    std::memcpy(tls->writeIv, tls->cHsIv, 12);
    tls->readSeq = 0;
    tls->writeSeq = 0;
    tls->stage = 1;
    return true;
}

bool sendClientFinished(TlsClient* tls) {
    unsigned char th[32];
    if (!hashTranscript(tls->transcript, th))
        return false;
    unsigned char finKey[32];
    if (!expandLabel(tls->cHsSecret, 32, "finished", 0, 0, finKey, 32))
        return false;
    unsigned char verify[32];
    if (!hmacSha256(finKey, 32, th, 32, verify))
        return false;
    unsigned char msg[36];
    msg[0] = 20;
    msg[1] = 0;
    msg[2] = 0;
    msg[3] = 32;
    std::memcpy(msg + 4, verify, 32);
    if (!sealRecord(tls->cHsKey, tls->cHsIv, tls->writeSeq, 22, msg, 36, &tls->outgoing))
        return false;
    ++tls->writeSeq;
    unsigned char zeros[32];
    std::memset(zeros, 0, 32);
    unsigned char empty[32];
    if (!sha256(0, 0, empty))
        return false;
    unsigned char derived[32];
    if (!expandLabel(tls->hsSecret, 32, "derived", empty, 32, derived, 32))
        return false;
    unsigned char master[32];
    if (!hmacSha256(derived, 32, zeros, 32, master))
        return false;
    unsigned char cApp[32];
    unsigned char sApp[32];
    if (!expandLabel(master, 32, "c ap traffic", th, 32, cApp, 32) ||
        !expandLabel(master, 32, "s ap traffic", th, 32, sApp, 32))
        return false;
    if (!expandLabel(cApp, 32, "key", 0, 0, tls->cAppKey, 16) ||
        !expandLabel(cApp, 32, "iv", 0, 0, tls->cAppIv, 12) ||
        !expandLabel(sApp, 32, "key", 0, 0, tls->sAppKey, 16) ||
        !expandLabel(sApp, 32, "iv", 0, 0, tls->sAppIv, 12))
        return false;
    std::memcpy(tls->writeKey, tls->cAppKey, 16);
    std::memcpy(tls->writeIv, tls->cAppIv, 12);
    tls->writeSeq = 0;
    tls->switchRead = true;
    return true;
}

bool onHandshake(TlsClient* tls, const std::string& msg) {
    if (msg.size() < 4)
        return false;
    unsigned char type = static_cast<unsigned char>(msg[0]);
    if (type == 2) {
        if (tls->stage != 0)
            return false;
        tls->transcript.append(msg);
        const unsigned char* p = reinterpret_cast<const unsigned char*>(msg.data());
        unsigned int len = load24(p + 1);
        if (len + 4 != msg.size() || len < 34 + 1 + 2 + 1 + 2)
            return false;
        size_t at = 4 + 2 + 32;
        unsigned int sidLen = p[at];
        at += 1 + sidLen;
        if (at + 3 > msg.size())
            return false;
        unsigned int cipher = load16(p + at);
        if (cipher != 0x1301)
            return false;
        at += 3;
        if (at + 2 > msg.size())
            return false;
        unsigned int extLen = load16(p + at);
        at += 2;
        if (at + extLen != msg.size())
            return false;
        bool found = false;
        unsigned char peer[32];
        size_t extEnd = at + extLen;
        while (at + 4 <= extEnd) {
            unsigned int kind = load16(p + at);
            unsigned int elen = load16(p + at + 2);
            at += 4;
            if (at + elen > extEnd)
                return false;
            if (kind == 51 && elen >= 36) {
                unsigned int group = load16(p + at);
                unsigned int klen = load16(p + at + 2);
                if (group == 0x001d && klen == 32 && elen >= 4 + 32) {
                    std::memcpy(peer, p + at + 4, 32);
                    found = true;
                }
            }
            if (kind == 43 && elen == 2 && load16(p + at) != 0x0304)
                return false;
            at += elen;
        }
        if (!found)
            return false;
        return installHandshake(tls, peer);
    }
    tls->transcript.append(msg);
    if (type == 20) {
        if (msg.size() != 36)
            return false;
        unsigned char th[32];
        if (tls->transcript.size() < msg.size())
            return false;
        std::string before = tls->transcript.substr(0, tls->transcript.size() - msg.size());
        if (!hashTranscript(before, th))
            return false;
        unsigned char finKey[32];
        if (!expandLabel(tls->sHsSecret, 32, "finished", 0, 0, finKey, 32))
            return false;
        unsigned char expect[32];
        if (!hmacSha256(finKey, 32, th, 32, expect))
            return false;
        unsigned char diff = 0;
        for (int i = 0; i < 32; ++i)
            diff = static_cast<unsigned char>(diff | (expect[i] ^ static_cast<unsigned char>(msg[4 + i])));
        if (diff != 0)
            return false;
        return sendClientFinished(tls);
    }
    return true;
}

bool parseHandshake(TlsClient* tls) {
    const unsigned char* p = reinterpret_cast<const unsigned char*>(tls->pendingHs.data());
    size_t size = tls->pendingHs.size();
    size_t at = 0;
    while (at + 4 <= size) {
        unsigned int len = load24(p + at + 1);
        if (len > 65535)
            return false;
        if (at + 4 + len > size)
            break;
        std::string msg(tls->pendingHs, at, 4 + len);
        at += 4 + len;
        if (!onHandshake(tls, msg))
            return false;
    }
    if (at > 0)
        tls->pendingHs.erase(0, at);
    return true;
}

bool handleEncrypted(TlsClient* tls, const unsigned char* body, int len) {
    if (tls->stage == 0)
        return false;
    unsigned char inner = 0;
    std::string plain;
    if (!openRecord(tls->readKey, tls->readIv, tls->readSeq, body, len, &inner, &plain))
        return false;
    ++tls->readSeq;
    if (inner == 21)
        return false;
    if (tls->stage == 1) {
        if (inner != 22)
            return false;
        tls->pendingHs.append(plain);
        if (!parseHandshake(tls))
            return false;
        if (tls->switchRead) {
            std::memcpy(tls->readKey, tls->sAppKey, 16);
            std::memcpy(tls->readIv, tls->sAppIv, 12);
            tls->readSeq = 0;
            tls->stage = 2;
            tls->ready = true;
            tls->switchRead = false;
        }
        return true;
    }
    if (inner == 23)
        tls->appIn.append(plain);
    return true;
}

}  // namespace

bool x25519(unsigned char out[32], const unsigned char scalar[32], const unsigned char point[32]) {
    if (!out || !scalar || !point)
        return false;
    unsigned char z[32];
    long long x[80];
    Field a, b, c, d, e, f;
    for (int i = 0; i < 31; ++i)
        z[i] = scalar[i];
    z[31] = static_cast<unsigned char>((scalar[31] & 127) | 64);
    z[0] = static_cast<unsigned char>(z[0] & 248);
    unpack25519(x, point);
    for (int i = 0; i < 16; ++i) {
        b[i] = x[i];
        d[i] = a[i] = c[i] = 0;
    }
    a[0] = d[0] = 1;
    for (int i = 254; i >= 0; --i) {
        int r = (z[i >> 3] >> (i & 7)) & 1;
        sel25519(a, b, r);
        sel25519(c, d, r);
        fieldAdd(e, a, c);
        fieldSub(a, a, c);
        fieldAdd(c, b, d);
        fieldSub(b, b, d);
        fieldSq(d, e);
        fieldSq(f, a);
        fieldMul(a, c, a);
        fieldMul(c, b, e);
        fieldAdd(e, a, c);
        fieldSub(a, a, c);
        fieldSq(b, a);
        fieldSub(c, d, f);
        fieldMul(a, c, k121665);
        fieldAdd(a, a, d);
        fieldMul(c, c, a);
        fieldMul(a, d, f);
        fieldMul(d, b, x);
        fieldSq(b, e);
        sel25519(a, b, r);
        sel25519(c, d, r);
    }
    for (int i = 0; i < 16; ++i) {
        x[i + 16] = a[i];
        x[i + 32] = c[i];
        x[i + 48] = b[i];
        x[i + 64] = d[i];
    }
    inv25519(x + 32, x + 32);
    fieldMul(x + 16, x + 16, x + 32);
    pack25519(out, x + 16);
    return true;
}

bool x25519Base(unsigned char out[32], const unsigned char scalar[32]) {
    unsigned char base[32];
    std::memset(base, 0, 32);
    base[0] = 9;
    return x25519(out, scalar, base);
}

TlsClient::TlsClient() : readSeq(0), writeSeq(0), stage(0), dead(false), ready(false), switchRead(false) {
    std::memset(priv, 0, sizeof(priv));
    std::memset(hsSecret, 0, sizeof(hsSecret));
    std::memset(cHsSecret, 0, sizeof(cHsSecret));
    std::memset(sHsSecret, 0, sizeof(sHsSecret));
    std::memset(cHsKey, 0, sizeof(cHsKey));
    std::memset(cHsIv, 0, sizeof(cHsIv));
    std::memset(sHsKey, 0, sizeof(sHsKey));
    std::memset(sHsIv, 0, sizeof(sHsIv));
    std::memset(cAppKey, 0, sizeof(cAppKey));
    std::memset(cAppIv, 0, sizeof(cAppIv));
    std::memset(sAppKey, 0, sizeof(sAppKey));
    std::memset(sAppIv, 0, sizeof(sAppIv));
    std::memset(readKey, 0, sizeof(readKey));
    std::memset(readIv, 0, sizeof(readIv));
    std::memset(writeKey, 0, sizeof(writeKey));
    std::memset(writeIv, 0, sizeof(writeIv));
}

bool TlsClient::start(const std::string& sni, const std::string& alpn, const unsigned char secret[96]) {
    if (dead || !secret)
        return false;
    std::memcpy(priv, secret + 64, 32);
    unsigned char pub[32];
    if (!x25519Base(pub, priv))
        return false;
    std::string body;
    put16(&body, 0x0303);
    body.append(reinterpret_cast<const char*>(secret), 32);
    body.push_back(32);
    body.append(reinterpret_cast<const char*>(secret + 32), 32);
    put16(&body, 2);
    put16(&body, 0x1301);
    body.push_back(1);
    body.push_back(0);
    std::string ext;
    if (!sni.empty() && sni.size() < 253) {
        std::string name;
        name.push_back(0);
        put16(&name, static_cast<unsigned int>(sni.size()));
        name.append(sni);
        std::string list;
        put16(&list, static_cast<unsigned int>(name.size()));
        list.append(name);
        put16(&ext, 0);
        put16(&ext, static_cast<unsigned int>(list.size()));
        ext.append(list);
    }
    {
        unsigned char groups[4] = {0x00, 0x02, 0x00, 0x1d};
        put16(&ext, 10);
        put16(&ext, 4);
        ext.append(reinterpret_cast<char*>(groups), 4);
    }
    {
        unsigned char sigs[8] = {0x00, 0x06, 0x04, 0x03, 0x08, 0x04, 0x04, 0x01};
        put16(&ext, 13);
        put16(&ext, 8);
        ext.append(reinterpret_cast<char*>(sigs), 8);
    }
    if (!alpn.empty() && alpn.size() < 32) {
        std::string item;
        item.push_back(static_cast<char>(alpn.size()));
        item.append(alpn);
        std::string list;
        put16(&list, static_cast<unsigned int>(item.size()));
        list.append(item);
        put16(&ext, 16);
        put16(&ext, static_cast<unsigned int>(list.size()));
        ext.append(list);
    }
    {
        unsigned char versions[5] = {0x02, 0x03, 0x04};
        put16(&ext, 43);
        put16(&ext, 3);
        ext.append(reinterpret_cast<char*>(versions), 3);
    }
    {
        std::string share;
        put16(&share, 0x001d);
        put16(&share, 32);
        share.append(reinterpret_cast<char*>(pub), 32);
        std::string list;
        put16(&list, static_cast<unsigned int>(share.size()));
        list.append(share);
        put16(&ext, 51);
        put16(&ext, static_cast<unsigned int>(list.size()));
        ext.append(list);
    }
    put16(&body, static_cast<unsigned int>(ext.size()));
    body.append(ext);
    std::string hello;
    hello.push_back(1);
    put24(&hello, static_cast<unsigned int>(body.size()));
    hello.append(body);
    transcript = hello;
    outgoing.push_back(22);
    put16(&outgoing, 0x0301);
    put16(&outgoing, static_cast<unsigned int>(hello.size()));
    outgoing.append(hello);
    return true;
}

bool TlsClient::writeApp(const unsigned char* data, int len) {
    if (!ready || dead)
        return false;
    if (!sealRecord(writeKey, writeIv, writeSeq, 23, data, len, &outgoing)) {
        dead = true;
        return false;
    }
    ++writeSeq;
    return true;
}

bool TlsClient::intake(const unsigned char* data, int len) {
    if (dead)
        return false;
    if (len > 0 && data)
        incoming.append(reinterpret_cast<const char*>(data), len);
    if (incoming.size() > 256 * 1024) {
        dead = true;
        return false;
    }
    while (incoming.size() >= 5) {
        const unsigned char* p = reinterpret_cast<const unsigned char*>(incoming.data());
        unsigned int recLen = load16(p + 3);
        if (recLen > 18000) {
            dead = true;
            return false;
        }
        if (incoming.size() < 5 + recLen)
            break;
        unsigned char type = p[0];
        std::string body(incoming, 5, recLen);
        incoming.erase(0, 5 + recLen);
        bool ok = true;
        if (type == 20) {
            ok = true;
        } else if (type == 21) {
            ok = false;
        } else if (type == 22) {
            if (stage != 0)
                ok = false;
            else {
                pendingHs.append(body);
                ok = parseHandshake(this);
            }
        } else if (type == 23) {
            ok = handleEncrypted(this, reinterpret_cast<const unsigned char*>(body.data()), static_cast<int>(body.size()));
        } else {
            ok = false;
        }
        if (!ok) {
            dead = true;
            return false;
        }
    }
    return true;
}
