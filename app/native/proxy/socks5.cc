#include "socks5.h"

namespace {

void fail(SocksReader* reader, unsigned char rep) {
    reader->phase = 3;
    reader->rep = rep;
    socksFailReply(&reader->reply, rep);
}

}  // namespace

void socksSuccessReply(std::string* out) {
    out->append("\x05\x00\x00\x01\x00\x00\x00\x00\x00\x00", 10);
}

void socksFailReply(std::string* out, unsigned char rep) {
    out->append("\x05", 1);
    out->push_back(static_cast<char>(rep));
    out->append("\x00\x01\x00\x00\x00\x00\x00\x00", 8);
}

bool socksPush(SocksReader* reader, const unsigned char* data, int len) {
    if (!reader || len < 0 || (len > 0 && !data))
        return false;
    if (len > 0)
        reader->pending.append(reinterpret_cast<const char*>(data), len);
    if (reader->phase == 0) {
        if (reader->pending.size() < 2)
            return true;
        const unsigned char* p = reinterpret_cast<const unsigned char*>(reader->pending.data());
        if (p[0] != 5) {
            reader->reply.append("\x05\xff", 2);
            fail(reader, 1);
            return false;
        }
        int nmethods = p[1];
        if (static_cast<int>(reader->pending.size()) < 2 + nmethods)
            return true;
        bool haveNone = false;
        for (int i = 0; i < nmethods; ++i) {
            if (p[2 + i] == 0)
                haveNone = true;
        }
        reader->pending.erase(0, 2 + nmethods);
        if (!haveNone) {
            reader->reply.append("\x05\xff", 2);
            reader->phase = 3;
            reader->rep = 1;
            return false;
        }
        reader->reply.append("\x05\x00", 2);
        reader->phase = 1;
    }
    if (reader->phase == 1) {
        if (reader->pending.size() < 4)
            return true;
        const unsigned char* p = reinterpret_cast<const unsigned char*>(reader->pending.data());
        if (p[0] != 5) {
            fail(reader, 1);
            return false;
        }
        if (p[1] != 1) {
            fail(reader, 7);
            return false;
        }
        int atyp = p[3];
        int need = 4;
        int hostLen = 0;
        if (atyp == 1) {
            hostLen = 4;
            need += 4 + 2;
        } else if (atyp == 4) {
            hostLen = 16;
            need += 16 + 2;
        } else if (atyp == 3) {
            if (reader->pending.size() < 5)
                return true;
            hostLen = p[4];
            need += 1 + hostLen + 2;
        } else {
            fail(reader, 8);
            return false;
        }
        if (static_cast<int>(reader->pending.size()) < need)
            return true;
        int hostAt = atyp == 3 ? 5 : 4;
        reader->atyp = atyp;
        reader->host.assign(reader->pending, hostAt, hostLen);
        int portAt = hostAt + hostLen;
        const unsigned char* portp = reinterpret_cast<const unsigned char*>(reader->pending.data()) + portAt;
        reader->port = (portp[0] << 8) | portp[1];
        reader->pending.erase(0, need);
        reader->phase = 2;
        reader->rep = 0;
    }
    return true;
}
