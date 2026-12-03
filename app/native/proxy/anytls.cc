#include "anytls.h"

#include "crypto.h"

#include <cstring>

namespace {

const char* kDefaultPadding =
    "stop=8\n"
    "0=30-30\n"
    "1=100-400\n"
    "2=400-500,c,500-1000,c,500-1000,c,500-1000,c,500-1000\n"
    "3=9-9,500-1000\n"
    "4=500-1000\n"
    "5=500-1000\n"
    "6=500-1000\n"
    "7=500-1000";

std::string hex16(const unsigned char in[16]) {
    static const char* digits = "0123456789abcdef";
    std::string out(32, '0');
    for (int i = 0; i < 16; ++i) {
        out[i * 2] = digits[in[i] >> 4];
        out[i * 2 + 1] = digits[in[i] & 15];
    }
    return out;
}

std::string schemeLine(const std::string& raw, const char* key) {
    std::string prefix = std::string(key) + "=";
    size_t start = 0;
    while (start <= raw.size()) {
        size_t end = raw.find('\n', start);
        if (end == std::string::npos)
            end = raw.size();
        std::string line = raw.substr(start, end - start);
        if (!line.empty() && line[line.size() - 1] == '\r')
            line.erase(line.size() - 1);
        if (line.compare(0, prefix.size(), prefix) == 0)
            return line.substr(prefix.size());
        if (end == raw.size())
            break;
        start = end + 1;
    }
    return std::string();
}

int parseInt(const std::string& text, bool* ok) {
    if (text.empty()) {
        *ok = false;
        return 0;
    }
    int value = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9') {
            *ok = false;
            return 0;
        }
        value = value * 10 + (text[i] - '0');
        if (value > 65535) {
            *ok = false;
            return 0;
        }
    }
    *ok = true;
    return value;
}

void put16(std::string* out, unsigned int value) {
    out->push_back(static_cast<char>((value >> 8) & 0xff));
    out->push_back(static_cast<char>(value & 0xff));
}

void put32(std::string* out, unsigned int value) {
    out->push_back(static_cast<char>((value >> 24) & 0xff));
    out->push_back(static_cast<char>((value >> 16) & 0xff));
    out->push_back(static_cast<char>((value >> 8) & 0xff));
    out->push_back(static_cast<char>(value & 0xff));
}

}  // namespace

bool paddingParse(const std::string& raw, PaddingScheme* out) {
    if (!out)
        return false;
    bool ok = false;
    int stop = parseInt(schemeLine(raw, "stop"), &ok);
    if (!ok || stop < 1 || stop > 64)
        return false;
    unsigned char digest[16];
    if (!md5Bytes(reinterpret_cast<const unsigned char*>(raw.data()), static_cast<int>(raw.size()), digest))
        return false;
    out->stop = stop;
    out->raw = raw;
    out->md5hex = hex16(digest);
    return true;
}

bool paddingDefault(PaddingScheme* out) {
    return paddingParse(kDefaultPadding, out);
}

bool anytlsFrame(unsigned char cmd, unsigned int streamId, const std::string& data, std::string* out) {
    if (!out || data.size() > 65535)
        return false;
    out->clear();
    out->push_back(static_cast<char>(cmd));
    put32(out, streamId);
    put16(out, static_cast<unsigned int>(data.size()));
    out->append(data);
    return true;
}

bool anytlsAuth(const std::string& password, int paddingLen, std::string* out) {
    if (!out || paddingLen < 0 || paddingLen > 65535)
        return false;
    unsigned char digest[32];
    if (!sha256(reinterpret_cast<const unsigned char*>(password.data()), static_cast<int>(password.size()), digest))
        return false;
    out->assign(reinterpret_cast<const char*>(digest), 32);
    put16(out, static_cast<unsigned int>(paddingLen));
    out->append(static_cast<size_t>(paddingLen), '\0');
    return true;
}

bool anytlsSettings(const PaddingScheme& scheme, std::string* out) {
    std::string body = "v=2\nclient=bb-chromium/2.2.0\npadding-md5=" + scheme.md5hex;
    return anytlsFrame(kAnySettings, 0, body, out);
}

int anytlsReadFrame(const std::string& buf, AnyFrame* out) {
    if (!out || buf.size() < 7)
        return 0;
    unsigned int len = (static_cast<unsigned char>(buf[5]) << 8) | static_cast<unsigned char>(buf[6]);
    if (buf.size() < 7 + len)
        return 0;
    out->cmd = static_cast<unsigned char>(buf[0]);
    out->streamId = (static_cast<unsigned int>(static_cast<unsigned char>(buf[1])) << 24) |
                    (static_cast<unsigned int>(static_cast<unsigned char>(buf[2])) << 16) |
                    (static_cast<unsigned int>(static_cast<unsigned char>(buf[3])) << 8) |
                    static_cast<unsigned int>(static_cast<unsigned char>(buf[4]));
    out->data.assign(buf, 7, len);
    return static_cast<int>(7 + len);
}

void anytlsChunk(const PaddingScheme& scheme, int pkt, const std::string& payload,
                 AnyRangeFn range, void* ctx, std::vector<std::string>* writes) {
    if (!writes)
        return;
    writes->clear();
    if (pkt <= 0 || pkt >= scheme.stop) {
        if (!payload.empty())
            writes->push_back(payload);
        return;
    }
    std::string key = "0";
    if (pkt >= 10)
        key = std::string(1, static_cast<char>('0' + pkt / 10)) + static_cast<char>('0' + pkt % 10);
    else
        key = std::string(1, static_cast<char>('0' + pkt));
    std::string spec = schemeLine(scheme.raw, key.c_str());
    std::string rest = payload;
    if (spec.empty()) {
        if (!rest.empty())
            writes->push_back(rest);
        return;
    }
    size_t at = 0;
    while (at <= spec.size()) {
        size_t comma = spec.find(',', at);
        if (comma == std::string::npos)
            comma = spec.size();
        std::string part = spec.substr(at, comma - at);
        int size = -2;
        if (part == "c") {
            size = -1;
        } else {
            size_t dash = part.find('-');
            if (dash != std::string::npos) {
                bool okLo = false;
                bool okHi = false;
                int lo = parseInt(part.substr(0, dash), &okLo);
                int hi = parseInt(part.substr(dash + 1), &okHi);
                if (okLo && okHi && lo > 0 && hi > 0) {
                    if (lo > hi) {
                        int swap = lo;
                        lo = hi;
                        hi = swap;
                    }
                    size = lo == hi || !range ? lo : range(lo, hi, ctx);
                    if (size < lo)
                        size = lo;
                    if (size > hi)
                        size = hi;
                }
            }
        }
        if (size == -1) {
            if (rest.empty())
                break;
        } else if (size > 0) {
            if (static_cast<int>(rest.size()) > size) {
                writes->push_back(rest.substr(0, static_cast<size_t>(size)));
                rest.erase(0, static_cast<size_t>(size));
            } else if (!rest.empty()) {
                int paddingLen = size - static_cast<int>(rest.size()) - 7;
                if (paddingLen > 0) {
                    std::string waste(static_cast<size_t>(7 + paddingLen), '\0');
                    waste[0] = static_cast<char>(kAnyWaste);
                    waste[5] = static_cast<char>((paddingLen >> 8) & 0xff);
                    waste[6] = static_cast<char>(paddingLen & 0xff);
                    rest.append(waste);
                }
                writes->push_back(rest);
                rest.clear();
            } else {
                std::string waste(static_cast<size_t>(7 + size), '\0');
                waste[0] = static_cast<char>(kAnyWaste);
                waste[5] = static_cast<char>((size >> 8) & 0xff);
                waste[6] = static_cast<char>(size & 0xff);
                writes->push_back(waste);
            }
        }
        if (comma == spec.size())
            break;
        at = comma + 1;
    }
    if (!rest.empty())
        writes->push_back(rest);
}

int anytlsInitialPadding(const PaddingScheme& scheme) {
    std::string spec = schemeLine(scheme.raw, "0");
    size_t dash = spec.find('-');
    if (dash == std::string::npos)
        return 30;
    bool ok = false;
    int value = parseInt(spec.substr(0, dash), &ok);
    if (!ok || value <= 0 || value > 1000)
        return 30;
    return value;
}

int anytlsSettingValue(const std::string& text, const char* key) {
    std::string value = schemeLine(text, key);
    bool ok = false;
    int parsed = parseInt(value, &ok);
    return ok ? parsed : -1;
}
