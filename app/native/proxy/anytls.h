#ifndef BB10_PROXY_ANYTLS_H
#define BB10_PROXY_ANYTLS_H

#include <string>
#include <vector>

enum AnyTlsCmd {
    kAnyWaste = 0,
    kAnySyn = 1,
    kAnyPsh = 2,
    kAnyFin = 3,
    kAnySettings = 4,
    kAnyAlert = 5,
    kAnyUpdatePadding = 6,
    kAnySynAck = 7,
    kAnyHeartRequest = 8,
    kAnyHeartResponse = 9,
    kAnyServerSettings = 10
};

struct PaddingScheme {
    int stop;
    std::string raw;
    std::string md5hex;
    PaddingScheme() : stop(0) {}
};

struct AnyFrame {
    unsigned char cmd;
    unsigned int streamId;
    std::string data;
    AnyFrame() : cmd(0), streamId(0) {}
};

typedef int (*AnyRangeFn)(int lo, int hiInclusive, void* ctx);

bool paddingDefault(PaddingScheme* out);
bool paddingParse(const std::string& raw, PaddingScheme* out);
bool anytlsAuth(const std::string& password, int paddingLen, std::string* out);
bool anytlsFrame(unsigned char cmd, unsigned int streamId, const std::string& data, std::string* out);
bool anytlsSettings(const PaddingScheme& scheme, std::string* out);
int anytlsReadFrame(const std::string& buf, AnyFrame* out);
void anytlsChunk(const PaddingScheme& scheme, int pkt, const std::string& payload,
                 AnyRangeFn range, void* ctx, std::vector<std::string>* writes);
int anytlsSettingValue(const std::string& text, const char* key);
int anytlsInitialPadding(const PaddingScheme& scheme);

#endif
