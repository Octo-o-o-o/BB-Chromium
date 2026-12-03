#ifndef BB10_PROXY_CRYPTO_H
#define BB10_PROXY_CRYPTO_H

bool deriveKey(const char* password, int passwordLen, int keyLen, unsigned char* out);
bool hkdfSha1(const unsigned char* ikm, int ikmLen,
              const unsigned char* salt, int saltLen,
              const unsigned char* info, int infoLen,
              unsigned char* out, int outLen);
bool sha256(const unsigned char* data, int len, unsigned char out[32]);
bool hmacSha256(const unsigned char* key, int keyLen,
                const unsigned char* data, int len, unsigned char out[32]);
bool hkdfExpandSha256(const unsigned char* prk, int prkLen,
                      const unsigned char* info, int infoLen,
                      unsigned char* out, int outLen);
bool md5Bytes(const unsigned char* data, int len, unsigned char out[16]);
bool aeadEncrypt(const char* cipher,
                 const unsigned char* key,
                 const unsigned char* nonce,
                 const unsigned char* aad, int aadLen,
                 const unsigned char* plain, int plainLen,
                 unsigned char* out, int* outLen);
bool aeadDecrypt(const char* cipher,
                 const unsigned char* key,
                 const unsigned char* nonce,
                 const unsigned char* aad, int aadLen,
                 const unsigned char* in, int inLen,
                 unsigned char* out, int* outLen);
int aeadKeyLen(const char* cipher);
int aeadTagLen();

#endif
