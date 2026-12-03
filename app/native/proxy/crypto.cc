#include "crypto.h"

#include <cstring>

namespace {

void store32le(unsigned char* p, unsigned int v) {
    p[0] = static_cast<unsigned char>(v);
    p[1] = static_cast<unsigned char>(v >> 8);
    p[2] = static_cast<unsigned char>(v >> 16);
    p[3] = static_cast<unsigned char>(v >> 24);
}

unsigned int load32le(const unsigned char* p) {
    return static_cast<unsigned int>(p[0]) |
           (static_cast<unsigned int>(p[1]) << 8) |
           (static_cast<unsigned int>(p[2]) << 16) |
           (static_cast<unsigned int>(p[3]) << 24);
}

void store64le(unsigned char* p, unsigned long long v) {
    for (int i = 0; i < 8; ++i)
        p[i] = static_cast<unsigned char>(v >> (8 * i));
}

unsigned int rotl(unsigned int x, int n) {
    return (x << n) | (x >> (32 - n));
}

void md5(const unsigned char* msg, int len, unsigned char out[16]) {
    static const unsigned int s[64] = {
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
        5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
        4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
        6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21
    };
    static const unsigned int k[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391
    };
    unsigned int a0 = 0x67452301, b0 = 0xefcdab89, c0 = 0x98badcfe, d0 = 0x10325476;
    unsigned long long bits = static_cast<unsigned long long>(len) * 8;
    int padded = ((len + 8) / 64 + 1) * 64;
    unsigned char* buf = new unsigned char[padded];
    std::memset(buf, 0, padded);
    if (len > 0)
        std::memcpy(buf, msg, len);
    buf[len] = 0x80;
    for (int i = 0; i < 8; ++i)
        buf[padded - 8 + i] = static_cast<unsigned char>(bits >> (8 * i));
    for (int off = 0; off < padded; off += 64) {
        unsigned int m[16];
        for (int i = 0; i < 16; ++i)
            m[i] = load32le(buf + off + i * 4);
        unsigned int a = a0, b = b0, c = c0, d = d0;
        for (int i = 0; i < 64; ++i) {
            unsigned int f, g;
            if (i < 16) {
                f = (b & c) | (~b & d);
                g = i;
            } else if (i < 32) {
                f = (d & b) | (~d & c);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = (3 * i + 5) % 16;
            } else {
                f = c ^ (b | ~d);
                g = (7 * i) % 16;
            }
            unsigned int t = d;
            d = c;
            c = b;
            b = b + rotl(a + f + k[i] + m[g], s[i]);
            a = t;
        }
        a0 += a;
        b0 += b;
        c0 += c;
        d0 += d;
    }
    delete[] buf;
    store32le(out, a0);
    store32le(out + 4, b0);
    store32le(out + 8, c0);
    store32le(out + 12, d0);
}

unsigned int sha1rotl(unsigned int x, int n) {
    return (x << n) | (x >> (32 - n));
}

void sha1(const unsigned char* msg, int len, unsigned char out[20]) {
    unsigned int h0 = 0x67452301, h1 = 0xEFCDAB89, h2 = 0x98BADCFE, h3 = 0x10325476, h4 = 0xC3D2E1F0;
    unsigned long long bits = static_cast<unsigned long long>(len) * 8;
    int padded = ((len + 8) / 64 + 1) * 64;
    unsigned char* buf = new unsigned char[padded];
    std::memset(buf, 0, padded);
    if (len > 0)
        std::memcpy(buf, msg, len);
    buf[len] = 0x80;
    for (int i = 0; i < 8; ++i)
        buf[padded - 8 + i] = static_cast<unsigned char>(bits >> (56 - 8 * i));
    for (int off = 0; off < padded; off += 64) {
        unsigned int w[80];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<unsigned int>(buf[off + i * 4]) << 24) |
                   (static_cast<unsigned int>(buf[off + i * 4 + 1]) << 16) |
                   (static_cast<unsigned int>(buf[off + i * 4 + 2]) << 8) |
                   static_cast<unsigned int>(buf[off + i * 4 + 3]);
        }
        for (int i = 16; i < 80; ++i)
            w[i] = sha1rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        unsigned int a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            unsigned int f, k;
            if (i < 20) {
                f = (b & c) | (~b & d);
                k = 0x5A827999;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDC;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6;
            }
            unsigned int t = sha1rotl(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = sha1rotl(b, 30);
            b = a;
            a = t;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }
    delete[] buf;
    unsigned int hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        out[i * 4] = static_cast<unsigned char>(hs[i] >> 24);
        out[i * 4 + 1] = static_cast<unsigned char>(hs[i] >> 16);
        out[i * 4 + 2] = static_cast<unsigned char>(hs[i] >> 8);
        out[i * 4 + 3] = static_cast<unsigned char>(hs[i]);
    }
}

void hmacSha1(const unsigned char* key, int keyLen,
              const unsigned char* msg, int msgLen,
              unsigned char out[20]) {
    unsigned char k[64];
    std::memset(k, 0, 64);
    if (keyLen > 64) {
        sha1(key, keyLen, k);
    } else if (keyLen > 0) {
        std::memcpy(k, key, keyLen);
    }
    unsigned char ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) {
        ipad[i] = static_cast<unsigned char>(k[i] ^ 0x36);
        opad[i] = static_cast<unsigned char>(k[i] ^ 0x5c);
    }
    unsigned char* inner = new unsigned char[64 + msgLen];
    std::memcpy(inner, ipad, 64);
    if (msgLen > 0)
        std::memcpy(inner + 64, msg, msgLen);
    unsigned char ih[20];
    sha1(inner, 64 + msgLen, ih);
    delete[] inner;
    unsigned char outer[84];
    std::memcpy(outer, opad, 64);
    std::memcpy(outer + 64, ih, 20);
    sha1(outer, 84, out);
}

const unsigned char kSbox[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16
};

const unsigned char kRcon[11] = {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36};

void aesExpand(const unsigned char* key, int nk, unsigned char* roundKey) {
    int nr = nk + 6;
    int bytes = 16 * (nr + 1);
    std::memcpy(roundKey, key, nk * 4);
    int generated = nk * 4;
    int rcon = 1;
    unsigned char t[4];
    while (generated < bytes) {
        t[0] = roundKey[generated - 4];
        t[1] = roundKey[generated - 3];
        t[2] = roundKey[generated - 2];
        t[3] = roundKey[generated - 1];
        if (generated % (nk * 4) == 0) {
            unsigned char tmp = t[0];
            t[0] = kSbox[t[1]];
            t[1] = kSbox[t[2]];
            t[2] = kSbox[t[3]];
            t[3] = kSbox[tmp];
            t[0] = static_cast<unsigned char>(t[0] ^ kRcon[rcon++]);
        } else if (nk > 6 && generated % (nk * 4) == 16) {
            t[0] = kSbox[t[0]];
            t[1] = kSbox[t[1]];
            t[2] = kSbox[t[2]];
            t[3] = kSbox[t[3]];
        }
        for (int i = 0; i < 4; ++i)
            roundKey[generated] = static_cast<unsigned char>(roundKey[generated - nk * 4] ^ t[i]), ++generated;
    }
}

unsigned char xtime(unsigned char x) {
    return static_cast<unsigned char>((x << 1) ^ ((x & 0x80) ? 0x1b : 0));
}

void aesEncryptBlock(const unsigned char* roundKey, int nr, const unsigned char in[16], unsigned char out[16]) {
    unsigned char s[16];
    for (int i = 0; i < 16; ++i)
        s[i] = static_cast<unsigned char>(in[i] ^ roundKey[i]);
    for (int round = 1; round <= nr; ++round) {
        for (int i = 0; i < 16; ++i)
            s[i] = kSbox[s[i]];
        unsigned char t[16];
        t[0] = s[0]; t[1] = s[5]; t[2] = s[10]; t[3] = s[15];
        t[4] = s[4]; t[5] = s[9]; t[6] = s[14]; t[7] = s[3];
        t[8] = s[8]; t[9] = s[13]; t[10] = s[2]; t[11] = s[7];
        t[12] = s[12]; t[13] = s[1]; t[14] = s[6]; t[15] = s[11];
        if (round < nr) {
            for (int c = 0; c < 4; ++c) {
                unsigned char a0 = t[c * 4], a1 = t[c * 4 + 1], a2 = t[c * 4 + 2], a3 = t[c * 4 + 3];
                t[c * 4] = static_cast<unsigned char>(xtime(a0) ^ xtime(a1) ^ a1 ^ a2 ^ a3);
                t[c * 4 + 1] = static_cast<unsigned char>(a0 ^ xtime(a1) ^ xtime(a2) ^ a2 ^ a3);
                t[c * 4 + 2] = static_cast<unsigned char>(a0 ^ a1 ^ xtime(a2) ^ xtime(a3) ^ a3);
                t[c * 4 + 3] = static_cast<unsigned char>(xtime(a0) ^ a0 ^ a1 ^ a2 ^ xtime(a3));
            }
        }
        const unsigned char* rk = roundKey + round * 16;
        for (int i = 0; i < 16; ++i)
            s[i] = static_cast<unsigned char>(t[i] ^ rk[i]);
    }
    std::memcpy(out, s, 16);
}

void xorBlock(unsigned char* d, const unsigned char* a, const unsigned char* b) {
    for (int i = 0; i < 16; ++i)
        d[i] = static_cast<unsigned char>(a[i] ^ b[i]);
}

void ghashMul(unsigned char x[16], const unsigned char h[16]) {
    unsigned char z[16];
    unsigned char v[16];
    std::memset(z, 0, 16);
    std::memcpy(v, h, 16);
    for (int i = 0; i < 128; ++i) {
        if (x[(i / 8)] & (1 << (7 - (i % 8)))) {
            for (int j = 0; j < 16; ++j)
                z[j] = static_cast<unsigned char>(z[j] ^ v[j]);
        }
        int lsb = v[15] & 1;
        for (int j = 15; j > 0; --j)
            v[j] = static_cast<unsigned char>((v[j] >> 1) | ((v[j - 1] & 1) << 7));
        v[0] = static_cast<unsigned char>(v[0] >> 1);
        if (lsb)
            v[0] = static_cast<unsigned char>(v[0] ^ 0xe1);
    }
    std::memcpy(x, z, 16);
}

void ghashUpdate(unsigned char y[16], const unsigned char h[16], const unsigned char* data, int len) {
    int off = 0;
    while (off < len) {
        unsigned char block[16];
        std::memset(block, 0, 16);
        int n = len - off;
        if (n > 16)
            n = 16;
        std::memcpy(block, data + off, n);
        for (int i = 0; i < 16; ++i)
            y[i] = static_cast<unsigned char>(y[i] ^ block[i]);
        ghashMul(y, h);
        off += n;
    }
}

void inc32(unsigned char counter[16]) {
    for (int i = 15; i >= 12; --i) {
        if (++counter[i] != 0)
            break;
    }
}

bool aesGcm(bool encrypt, const unsigned char* key, int keyLen,
            const unsigned char* nonce,
            const unsigned char* aad, int aadLen,
            const unsigned char* input, int inputLen,
            unsigned char* out, int* outLen) {
    if (keyLen != 16 && keyLen != 32)
        return false;
    int nk = keyLen / 4;
    int nr = nk + 6;
    unsigned char roundKey[240];
    aesExpand(key, nk, roundKey);
    unsigned char h[16], zero[16];
    std::memset(zero, 0, 16);
    aesEncryptBlock(roundKey, nr, zero, h);
    unsigned char j0[16];
    std::memset(j0, 0, 16);
    std::memcpy(j0, nonce, 12);
    j0[15] = 1;
    int dataLen = inputLen;
    if (!encrypt) {
        if (inputLen < 16)
            return false;
        dataLen = inputLen - 16;
    }
    unsigned char counter[16];
    std::memcpy(counter, j0, 16);
    inc32(counter);
    int off = 0;
    while (off < dataLen) {
        unsigned char stream[16];
        aesEncryptBlock(roundKey, nr, counter, stream);
        inc32(counter);
        int n = dataLen - off;
        if (n > 16)
            n = 16;
        for (int i = 0; i < n; ++i)
            out[off + i] = static_cast<unsigned char>(input[off + i] ^ stream[i]);
        off += n;
    }
    const unsigned char* cipher = encrypt ? out : input;
    int cipherLen = dataLen;
    unsigned char y[16];
    std::memset(y, 0, 16);
    if (aad && aadLen > 0)
        ghashUpdate(y, h, aad, aadLen);
    if (cipherLen > 0)
        ghashUpdate(y, h, cipher, cipherLen);
    unsigned char lengths[16];
    std::memset(lengths, 0, 16);
    unsigned long long aadBits = static_cast<unsigned long long>(aadLen) * 8;
    unsigned long long cipherBits = static_cast<unsigned long long>(cipherLen) * 8;
    for (int i = 0; i < 8; ++i) {
        lengths[7 - i] = static_cast<unsigned char>(aadBits >> (8 * i));
        lengths[15 - i] = static_cast<unsigned char>(cipherBits >> (8 * i));
    }
    ghashUpdate(y, h, lengths, 16);
    unsigned char s[16];
    aesEncryptBlock(roundKey, nr, j0, s);
    unsigned char tag[16];
    xorBlock(tag, y, s);
    if (encrypt) {
        std::memcpy(out + dataLen, tag, 16);
        *outLen = dataLen + 16;
        return true;
    }
    if (inputLen < 16)
        return false;
    const unsigned char* given = input + (inputLen - 16);
    unsigned char diff = 0;
    for (int i = 0; i < 16; ++i)
        diff = static_cast<unsigned char>(diff | (tag[i] ^ given[i]));
    if (diff != 0)
        return false;
    *outLen = inputLen - 16;
    return true;
}

unsigned int chachaLoad(const unsigned char* p) {
    return load32le(p);
}

void chachaStore(unsigned char* p, unsigned int v) {
    store32le(p, v);
}

void quarter(unsigned int& a, unsigned int& b, unsigned int& c, unsigned int& d) {
    a += b; d ^= a; d = rotl(d, 16);
    c += d; b ^= c; b = rotl(b, 12);
    a += b; d ^= a; d = rotl(d, 8);
    c += d; b ^= c; b = rotl(b, 7);
}

void chachaBlock(const unsigned int in[16], unsigned char out[64]) {
    unsigned int x[16];
    for (int i = 0; i < 16; ++i)
        x[i] = in[i];
    for (int i = 0; i < 10; ++i) {
        quarter(x[0], x[4], x[8], x[12]);
        quarter(x[1], x[5], x[9], x[13]);
        quarter(x[2], x[6], x[10], x[14]);
        quarter(x[3], x[7], x[11], x[15]);
        quarter(x[0], x[5], x[10], x[15]);
        quarter(x[1], x[6], x[11], x[12]);
        quarter(x[2], x[7], x[8], x[13]);
        quarter(x[3], x[4], x[9], x[14]);
    }
    for (int i = 0; i < 16; ++i)
        chachaStore(out + i * 4, x[i] + in[i]);
}

void chachaInit(unsigned int st[16], const unsigned char key[32], const unsigned char nonce[12], unsigned int counter) {
    st[0] = 0x61707865;
    st[1] = 0x3320646e;
    st[2] = 0x79622d32;
    st[3] = 0x6b206574;
    for (int i = 0; i < 8; ++i)
        st[4 + i] = chachaLoad(key + i * 4);
    st[12] = counter;
    st[13] = chachaLoad(nonce);
    st[14] = chachaLoad(nonce + 4);
    st[15] = chachaLoad(nonce + 8);
}

void chachaXor(const unsigned char key[32], const unsigned char nonce[12], unsigned int counter,
               const unsigned char* in, int len, unsigned char* out) {
    unsigned int st[16];
    int off = 0;
    while (off < len) {
        chachaInit(st, key, nonce, counter++);
        unsigned char block[64];
        chachaBlock(st, block);
        int n = len - off;
        if (n > 64)
            n = 64;
        for (int i = 0; i < n; ++i)
            out[off + i] = static_cast<unsigned char>(in[off + i] ^ block[i]);
        off += n;
    }
}

void polyClamp(unsigned char r[16]) {
    r[3] &= 15;
    r[7] &= 15;
    r[11] &= 15;
    r[15] &= 15;
    r[4] &= 252;
    r[8] &= 252;
    r[12] &= 252;
}

void polyAdd(unsigned char acc[17], const unsigned char block[17]) {
    unsigned int carry = 0;
    for (int i = 0; i < 17; ++i) {
        carry += static_cast<unsigned int>(acc[i]) + block[i];
        acc[i] = static_cast<unsigned char>(carry);
        carry >>= 8;
    }
}

void polyMul(unsigned char acc[17], const unsigned char r[16]) {
    unsigned char result[17];
    std::memset(result, 0, 17);
    for (int i = 0; i < 17; ++i) {
        unsigned int carry = 0;
        for (int j = 0; j < 17 - i; ++j) {
            unsigned int v = static_cast<unsigned int>(result[i + j]) +
                             static_cast<unsigned int>(acc[i]) * (j < 16 ? r[j] : 0) + carry;
            // r is 16 bytes; the high limb of the field element is 1 from the block, handled below
            result[i + j] = static_cast<unsigned char>(v);
            carry = v >> 8;
        }
    }
    // The loop above is wrong for the 2^130 term. Use schoolbook on 17-byte acc and 17-byte r (r[16]=0).
    unsigned int prod[34];
    std::memset(prod, 0, sizeof(prod));
    unsigned char rr[17];
    std::memcpy(rr, r, 16);
    rr[16] = 0;
    for (int i = 0; i < 17; ++i) {
        unsigned int carry = 0;
        for (int j = 0; j < 17; ++j) {
            unsigned int v = prod[i + j] + static_cast<unsigned int>(acc[i]) * rr[j] + carry;
            prod[i + j] = v & 0xff;
            carry = v >> 8;
        }
        prod[i + 17] += carry;
    }
    // reduce mod 2^130 - 5
    unsigned char out[17];
    std::memset(out, 0, 17);
    unsigned int carry = 0;
    for (int i = 0; i < 17; ++i) {
        carry += prod[i];
        out[i] = static_cast<unsigned char>(carry);
        carry >>= 8;
    }
    // fold bits above 130: prod[16] high 6 bits and prod[17..] * 5, since 2^130 ≡ 5
    unsigned long long extra = carry;
    extra += static_cast<unsigned long long>(out[16] >> 2);
    out[16] = static_cast<unsigned char>(out[16] & 3);
    for (int i = 17; i < 34; ++i)
        extra += static_cast<unsigned long long>(prod[i]) << ((i - 17) * 8);
    extra *= 5;
    // also the 6 bits already included via out[16]>>2. Wait, those bits are part of the 130+ region
    // which starts at bit 130 = byte 16 bit 2. I cleared them from out and put them in extra.
    // Higher prod bytes were NOT copied into out except through the first 17 bytes of prod.
    // prod[17..] were only in `extra` from the second loop... I double-counted?
    // Let me redo reduction cleanly below by ignoring this broken attempt.
    (void)extra;
    (void)result;
}

// Correct Poly1305 multiplication. acc is 17 bytes little-endian, value < 2^130.
void polyMulReduce(unsigned char acc[17], const unsigned char r[16]) {
    unsigned int p[34];
    std::memset(p, 0, sizeof(p));
    for (int i = 0; i < 17; ++i) {
        unsigned int carry = 0;
        for (int j = 0; j < 16; ++j) {
            unsigned int v = p[i + j] + acc[i] * static_cast<unsigned int>(r[j]) + carry;
            p[i + j] = v & 255;
            carry = v >> 8;
        }
        p[i + 16] += carry;
    }
    // p holds acc * r, at most 17+16-1 = 32 bytes.
    unsigned char out[17];
    std::memset(out, 0, 17);
    // take low 130 bits
    for (int i = 0; i < 16; ++i)
        out[i] = static_cast<unsigned char>(p[i]);
    out[16] = static_cast<unsigned char>(p[16] & 3);
    // remaining value * 5
    unsigned int hi[20];
    std::memset(hi, 0, sizeof(hi));
    // shift p right by 130 bits = 16 bytes + 2 bits
    unsigned int spill = 0;
    for (int i = 0; i < 18; ++i) {
        unsigned int word = (i + 16 < 34) ? p[i + 16] : 0;
        unsigned int val = (word >> 2) | (spill << 6);
        // This indexing is getting messy. Use a big integer helper instead.
        (void)val;
    }
    (void)hi;
    (void)out;
}

struct U131 {
    unsigned char b[17];
};

void u131FromBlock(U131* n, const unsigned char* block, int len, int hibit) {
    std::memset(n->b, 0, 17);
    if (len > 0)
        std::memcpy(n->b, block, len);
    if (hibit)
        n->b[len] = static_cast<unsigned char>(n->b[len] | (1 << 0));
    // hibit means append a 1 byte 0x01 after the data, which is byte index `len` if len<16,
    // or if len==16 the 0x01 is the 17th byte.
    std::memset(n->b, 0, 17);
    int ncopy = len > 16 ? 16 : len;
    if (ncopy > 0)
        std::memcpy(n->b, block, ncopy);
    if (hibit) {
        if (len < 16)
            n->b[len] = 1;
        else
            n->b[16] = 1;
    }
}

void u131Add(U131* a, const U131& b) {
    unsigned int carry = 0;
    for (int i = 0; i < 17; ++i) {
        carry += static_cast<unsigned int>(a->b[i]) + b.b[i];
        a->b[i] = static_cast<unsigned char>(carry);
        carry >>= 8;
    }
}

void u131MulR(U131* acc, const unsigned char r[16]) {
    unsigned int wide[48];
    std::memset(wide, 0, sizeof(wide));
    for (int i = 0; i < 17; ++i) {
        for (int j = 0; j < 16; ++j)
            wide[i + j] += static_cast<unsigned int>(acc->b[i]) * r[j];
    }
    unsigned int carry = 0;
    for (int i = 0; i < 48; ++i) {
        carry += wide[i];
        wide[i] = carry & 255;
        carry >>= 8;
    }
    for (int round = 0; round < 3; ++round) {
        unsigned int hi[32];
        std::memset(hi, 0, sizeof(hi));
        for (int k = 0; k < 30; ++k) {
            unsigned int next = (16 + k + 1 < 48) ? wide[16 + k + 1] : 0;
            hi[k] = (wide[16 + k] >> 2) | ((next & 3) << 6);
        }
        wide[16] &= 3;
        for (int i = 17; i < 48; ++i)
            wide[i] = 0;
        carry = 0;
        for (int i = 0; i < 32; ++i) {
            carry += wide[i] + hi[i] * 5;
            wide[i] = carry & 255;
            carry >>= 8;
        }
    }
    for (int i = 0; i < 17; ++i)
        acc->b[i] = static_cast<unsigned char>(wide[i]);
}

void poly1305(const unsigned char key[32], const unsigned char* msg, int len, unsigned char out[16]) {
    unsigned char r[16];
    std::memcpy(r, key, 16);
    polyClamp(r);
    unsigned char s[16];
    std::memcpy(s, key + 16, 16);
    U131 acc;
    std::memset(acc.b, 0, 17);
    int off = 0;
    while (off < len) {
        int n = len - off;
        if (n > 16)
            n = 16;
        U131 block;
        u131FromBlock(&block, msg + off, n, 1);
        u131Add(&acc, block);
        u131MulR(&acc, r);
        off += n;
    }
    unsigned int c = 0;
    for (int i = 0; i < 16; ++i) {
        c += static_cast<unsigned int>(acc.b[i]) + s[i];
        out[i] = static_cast<unsigned char>(c);
        c >>= 8;
    }
}

bool chachaAead(bool encrypt, const unsigned char key[32], const unsigned char nonce[12],
                const unsigned char* aad, int aadLen,
                const unsigned char* input, int inputLen,
                unsigned char* out, int* outLen) {
    unsigned char polyKey[64];
    std::memset(polyKey, 0, 64);
    unsigned int st[16];
    chachaInit(st, key, nonce, 0);
    unsigned char block[64];
    chachaBlock(st, block);
    std::memcpy(polyKey, block, 32);
    const unsigned char* plainOrCipher = input;
    int dataLen = encrypt ? inputLen : (inputLen >= 16 ? inputLen - 16 : -1);
    if (dataLen < 0)
        return false;
    if (dataLen > 0)
        chachaXor(key, nonce, 1, plainOrCipher, dataLen, out);
    const unsigned char* cipher = encrypt ? out : input;
    int padA = (16 - (aadLen % 16)) % 16;
    int padC = (16 - (dataLen % 16)) % 16;
    int macLen = aadLen + padA + dataLen + padC + 16;
    unsigned char* mac = new unsigned char[macLen];
    std::memset(mac, 0, macLen);
    int p = 0;
    if (aadLen > 0) {
        std::memcpy(mac, aad, aadLen);
        p += aadLen + padA;
    }
    if (dataLen > 0) {
        std::memcpy(mac + p, cipher, dataLen);
        p += dataLen + padC;
    } else {
        p += padC;
    }
    store64le(mac + p, static_cast<unsigned long long>(aadLen));
    store64le(mac + p + 8, static_cast<unsigned long long>(dataLen));
    unsigned char tag[16];
    poly1305(polyKey, mac, macLen, tag);
    delete[] mac;
    if (encrypt) {
        std::memcpy(out + dataLen, tag, 16);
        *outLen = dataLen + 16;
        return true;
    }
    unsigned char diff = 0;
    for (int i = 0; i < 16; ++i)
        diff = static_cast<unsigned char>(diff | (tag[i] ^ input[dataLen + i]));
    if (diff != 0)
        return false;
    *outLen = dataLen;
    return true;
}

bool isChacha(const char* cipher) {
    return cipher && std::strcmp(cipher, "chacha20-ietf-poly1305") == 0;
}

unsigned int rotr32(unsigned int x, int n) {
    return (x >> n) | (x << (32 - n));
}

void sha256Raw(const unsigned char* msg, int len, unsigned char out[32]) {
    static const unsigned int k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
    };
    unsigned int h0 = 0x6a09e667, h1 = 0xbb67ae85, h2 = 0x3c6ef372, h3 = 0xa54ff53a;
    unsigned int h4 = 0x510e527f, h5 = 0x9b05688c, h6 = 0x1f83d9ab, h7 = 0x5be0cd19;
    unsigned long long bits = static_cast<unsigned long long>(len) * 8;
    int padded = ((len + 8) / 64 + 1) * 64;
    unsigned char* buf = new unsigned char[padded];
    std::memset(buf, 0, padded);
    if (len > 0 && msg)
        std::memcpy(buf, msg, len);
    buf[len] = 0x80;
    for (int i = 0; i < 8; ++i)
        buf[padded - 8 + i] = static_cast<unsigned char>(bits >> (56 - 8 * i));
    for (int off = 0; off < padded; off += 64) {
        unsigned int w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<unsigned int>(buf[off + i * 4]) << 24) |
                   (static_cast<unsigned int>(buf[off + i * 4 + 1]) << 16) |
                   (static_cast<unsigned int>(buf[off + i * 4 + 2]) << 8) |
                   static_cast<unsigned int>(buf[off + i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            unsigned int s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
            unsigned int s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        unsigned int a = h0, b = h1, c = h2, d = h3, e = h4, f = h5, g = h6, h = h7;
        for (int i = 0; i < 64; ++i) {
            unsigned int S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
            unsigned int ch = (e & f) ^ (~e & g);
            unsigned int t1 = h + S1 + ch + k[i] + w[i];
            unsigned int S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
            unsigned int maj = (a & b) ^ (a & c) ^ (b & c);
            unsigned int t2 = S0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
        h5 += f;
        h6 += g;
        h7 += h;
    }
    delete[] buf;
    unsigned int hs[8] = {h0, h1, h2, h3, h4, h5, h6, h7};
    for (int i = 0; i < 8; ++i) {
        out[i * 4] = static_cast<unsigned char>(hs[i] >> 24);
        out[i * 4 + 1] = static_cast<unsigned char>(hs[i] >> 16);
        out[i * 4 + 2] = static_cast<unsigned char>(hs[i] >> 8);
        out[i * 4 + 3] = static_cast<unsigned char>(hs[i]);
    }
}

void hmacSha256Raw(const unsigned char* key, int keyLen,
                   const unsigned char* msg, int msgLen,
                   unsigned char out[32]) {
    unsigned char k[64];
    std::memset(k, 0, 64);
    if (keyLen > 64) {
        sha256Raw(key, keyLen, k);
    } else if (keyLen > 0 && key) {
        std::memcpy(k, key, keyLen);
    }
    unsigned char ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) {
        ipad[i] = static_cast<unsigned char>(k[i] ^ 0x36);
        opad[i] = static_cast<unsigned char>(k[i] ^ 0x5c);
    }
    int innerLen = 64 + (msgLen > 0 ? msgLen : 0);
    unsigned char* inner = new unsigned char[innerLen];
    std::memcpy(inner, ipad, 64);
    if (msgLen > 0 && msg)
        std::memcpy(inner + 64, msg, msgLen);
    unsigned char ih[32];
    sha256Raw(inner, innerLen, ih);
    delete[] inner;
    unsigned char outer[96];
    std::memcpy(outer, opad, 64);
    std::memcpy(outer + 64, ih, 32);
    sha256Raw(outer, 96, out);
}

}  // namespace

int aeadTagLen() {
    return 16;
}

int aeadKeyLen(const char* cipher) {
    if (!cipher)
        return 0;
    if (std::strcmp(cipher, "aes-128-gcm") == 0)
        return 16;
    if (std::strcmp(cipher, "aes-256-gcm") == 0 || isChacha(cipher))
        return 32;
    return 0;
}

bool deriveKey(const char* password, int passwordLen, int keyLen, unsigned char* out) {
    if (!out || keyLen <= 0 || keyLen > 32 || passwordLen < 0)
        return false;
    unsigned char prev[16];
    int filled = 0;
    bool first = true;
    while (filled < keyLen) {
        int msgLen = (first ? 0 : 16) + passwordLen;
        unsigned char* msg = new unsigned char[msgLen > 0 ? msgLen : 1];
        int n = 0;
        if (!first) {
            std::memcpy(msg, prev, 16);
            n = 16;
        }
        if (passwordLen > 0)
            std::memcpy(msg + n, password, passwordLen);
        md5(msg, n + passwordLen, prev);
        delete[] msg;
        first = false;
        int take = keyLen - filled;
        if (take > 16)
            take = 16;
        std::memcpy(out + filled, prev, take);
        filled += take;
    }
    return true;
}

bool hkdfSha1(const unsigned char* ikm, int ikmLen,
              const unsigned char* salt, int saltLen,
              const unsigned char* info, int infoLen,
              unsigned char* out, int outLen) {
    if (!out || outLen <= 0 || outLen > 255 * 20)
        return false;
    unsigned char prk[20];
    unsigned char zeros[20];
    std::memset(zeros, 0, 20);
    const unsigned char* saltBytes = salt;
    int saltN = saltLen;
    if (!saltBytes || saltN <= 0) {
        saltBytes = zeros;
        saltN = 20;
    }
    hmacSha1(saltBytes, saltN, ikm, ikmLen, prk);
    unsigned char prev[20];
    int prevLen = 0;
    int filled = 0;
    unsigned char counter = 1;
    while (filled < outLen) {
        int msgLen = prevLen + infoLen + 1;
        unsigned char* msg = new unsigned char[msgLen];
        int n = 0;
        if (prevLen) {
            std::memcpy(msg, prev, prevLen);
            n = prevLen;
        }
        if (infoLen > 0)
            std::memcpy(msg + n, info, infoLen);
        n += infoLen;
        msg[n++] = counter++;
        hmacSha1(prk, 20, msg, n, prev);
        delete[] msg;
        prevLen = 20;
        int take = outLen - filled;
        if (take > 20)
            take = 20;
        std::memcpy(out + filled, prev, take);
        filled += take;
    }
    return true;
}

bool aeadEncrypt(const char* cipher, const unsigned char* key, const unsigned char* nonce,
                 const unsigned char* aad, int aadLen, const unsigned char* plain, int plainLen,
                 unsigned char* out, int* outLen) {
    int keyLen = aeadKeyLen(cipher);
    if (!key || !nonce || !out || !outLen || keyLen == 0 || plainLen < 0 || aadLen < 0)
        return false;
    if (plainLen > 0 && !plain)
        return false;
    if (isChacha(cipher))
        return chachaAead(true, key, nonce, aad, aadLen, plain, plainLen, out, outLen);
    return aesGcm(true, key, keyLen, nonce, aad, aadLen, plain, plainLen, out, outLen);
}

bool aeadDecrypt(const char* cipher, const unsigned char* key, const unsigned char* nonce,
                 const unsigned char* aad, int aadLen, const unsigned char* in, int inLen,
                 unsigned char* out, int* outLen) {
    int keyLen = aeadKeyLen(cipher);
    if (!key || !nonce || !out || !outLen || keyLen == 0 || inLen < 16 || aadLen < 0)
        return false;
    if (isChacha(cipher))
        return chachaAead(false, key, nonce, aad, aadLen, in, inLen, out, outLen);
    return aesGcm(false, key, keyLen, nonce, aad, aadLen, in, inLen, out, outLen);
}

bool sha256(const unsigned char* data, int len, unsigned char out[32]) {
    if (!out || len < 0)
        return false;
    sha256Raw(data, len, out);
    return true;
}

bool hmacSha256(const unsigned char* key, int keyLen,
                const unsigned char* data, int len, unsigned char out[32]) {
    if (!out || keyLen < 0 || len < 0)
        return false;
    hmacSha256Raw(key, keyLen, data, len, out);
    return true;
}

bool hkdfExpandSha256(const unsigned char* prk, int prkLen,
                      const unsigned char* info, int infoLen,
                      unsigned char* out, int outLen) {
    if (!prk || prkLen <= 0 || !out || outLen <= 0 || outLen > 255 * 32 || infoLen < 0)
        return false;
    unsigned char prev[32];
    int prevLen = 0;
    int filled = 0;
    unsigned char counter = 1;
    while (filled < outLen) {
        int msgLen = prevLen + infoLen + 1;
        unsigned char* msg = new unsigned char[msgLen];
        int n = 0;
        if (prevLen) {
            std::memcpy(msg, prev, prevLen);
            n = prevLen;
        }
        if (infoLen > 0 && info)
            std::memcpy(msg + n, info, infoLen);
        n += infoLen;
        msg[n++] = counter++;
        hmacSha256Raw(prk, prkLen, msg, n, prev);
        delete[] msg;
        prevLen = 32;
        int take = outLen - filled;
        if (take > 32)
            take = 32;
        std::memcpy(out + filled, prev, take);
        filled += take;
    }
    return true;
}

bool md5Bytes(const unsigned char* data, int len, unsigned char out[16]) {
    if (!out || len < 0)
        return false;
    md5(data, len, out);
    return true;
}
