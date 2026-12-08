#include "netcheck.h"

#include <cctype>
#include <cstring>

namespace {

std::string lower(std::string text) {
    for (size_t i = 0; i < text.size(); ++i)
        text[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(text[i])));
    return text;
}

std::string trim(const std::string& text) {
    size_t begin = 0;
    while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin])))
        ++begin;
    size_t end = text.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])))
        --end;
    return text.substr(begin, end - begin);
}

bool parseIpv4(const std::string& host, unsigned char out[4]) {
    int parts[4];
    int count = 0;
    int value = 0;
    bool digit = false;
    for (size_t i = 0; i <= host.size(); ++i) {
        char c = i == host.size() ? '.' : host[i];
        if (c >= '0' && c <= '9') {
            digit = true;
            value = value * 10 + (c - '0');
            if (value > 255)
                return false;
        } else if (c == '.' && digit) {
            if (count >= 4)
                return false;
            parts[count++] = value;
            value = 0;
            digit = false;
        } else {
            return false;
        }
    }
    if (count != 4)
        return false;
    for (int i = 0; i < 4; ++i)
        out[i] = static_cast<unsigned char>(parts[i]);
    return true;
}

int hexVal(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

bool parseIpv6(const std::string& host, unsigned char out[16]) {
    std::string text = host;
    if (text.size() >= 2 && text[0] == '[' && text[text.size() - 1] == ']')
        text = text.substr(1, text.size() - 2);
    std::memset(out, 0, 16);
    int compress = -1;
    int pos = 0;
    size_t i = 0;
    if (text.size() >= 2 && text[0] == ':' && text[1] == ':') {
        compress = 0;
        i = 2;
    }
    while (i < text.size() && pos < 16) {
        if (text[i] == ':') {
            if (compress >= 0)
                return false;
            compress = pos;
            ++i;
            continue;
        }
        int value = 0;
        int digits = 0;
        while (i < text.size() && hexVal(text[i]) >= 0 && digits < 4) {
            value = (value << 4) | hexVal(text[i]);
            ++i;
            ++digits;
        }
        if (digits == 0)
            return false;
        if (i < text.size() && text[i] == '.') {
            std::string tail = text.substr(i - digits);
            unsigned char v4[4];
            if (!parseIpv4(tail, v4) || pos > 12)
                return false;
            std::memcpy(out + pos, v4, 4);
            pos += 4;
            i = text.size();
            break;
        }
        out[pos++] = static_cast<unsigned char>(value >> 8);
        out[pos++] = static_cast<unsigned char>(value);
        if (i < text.size() && text[i] == ':')
            ++i;
    }
    if (i != text.size())
        return false;
    if (compress >= 0) {
        int rest = pos - compress;
        int gap = 16 - pos;
        if (gap <= 0 && !(compress == 0 && pos == 0))
            return false;
        if (gap < 0)
            return false;
        unsigned char tmp[16];
        std::memset(tmp, 0, 16);
        std::memcpy(tmp, out, compress);
        if (rest > 0)
            std::memcpy(tmp + compress + gap, out + compress, rest);
        std::memcpy(out, tmp, 16);
    } else if (pos != 16) {
        return false;
    }
    return true;
}

bool v4Forbidden(const unsigned char a[4]) {
    if (a[0] == 127)
        return true;
    if (a[0] == 0 && a[1] == 0 && a[2] == 0 && a[3] == 0)
        return true;
    return false;
}

bool v6Forbidden(const unsigned char a[16]) {
    bool loop = true;
    for (int i = 0; i < 15; ++i) {
        if (a[i] != 0)
            loop = false;
    }
    if (loop && a[15] == 1)
        return true;
    bool zero = true;
    for (int i = 0; i < 16; ++i) {
        if (a[i] != 0)
            zero = false;
    }
    if (zero)
        return true;
    bool mapped = true;
    for (int i = 0; i < 10; ++i) {
        if (a[i] != 0)
            mapped = false;
    }
    if (mapped && a[10] == 0xff && a[11] == 0xff)
        return v4Forbidden(a + 12);
    return false;
}

void skipSpace(const std::string& text, size_t* i) {
    while (*i < text.size() && std::isspace(static_cast<unsigned char>(text[*i])))
        ++*i;
}

bool parseString(const std::string& text, size_t* i, std::string* out) {
    skipSpace(text, i);
    if (*i >= text.size() || text[*i] != '"')
        return false;
    ++*i;
    out->clear();
    while (*i < text.size()) {
        char c = text[*i];
        ++*i;
        if (c == '"')
            return true;
        if (c == '\\') {
            if (*i >= text.size())
                return false;
            char n = text[*i];
            ++*i;
            if (n == 'n')
                out->push_back('\n');
            else if (n == 't')
                out->push_back('\t');
            else if (n == 'u')
                return false;
            else
                out->push_back(n);
        } else {
            out->push_back(c);
        }
    }
    return false;
}

bool findString(const std::string& json, const char* key, std::string* out) {
    std::string needle = std::string("\"") + key + "\"";
    size_t at = json.find(needle);
    if (at == std::string::npos)
        return false;
    at += needle.size();
    skipSpace(json, &at);
    if (at >= json.size() || json[at] != ':')
        return false;
    ++at;
    return parseString(json, &at, out);
}

bool findNumber(const std::string& json, const char* key, int* out) {
    std::string needle = std::string("\"") + key + "\"";
    size_t at = 0;
    size_t found = std::string::npos;
    while ((found = json.find(needle, at)) != std::string::npos) {
        size_t pos = found + needle.size();
        skipSpace(json, &pos);
        if (pos < json.size() && json[pos] == ':') {
            ++pos;
            skipSpace(json, &pos);
            int value = 0;
            bool digit = false;
            while (pos < json.size() && json[pos] >= '0' && json[pos] <= '9') {
                digit = true;
                value = value * 10 + (json[pos] - '0');
                ++pos;
            }
            if (!digit || value < 1 || value > 65535)
                return false;
            *out = value;
            return true;
        }
        at = found + needle.size();
    }
    return false;
}

}  // namespace

bool rawAddressForbidden(int family, const unsigned char* addr, int len) {
    if (!addr)
        return true;
    if (family == 4 && len == 4)
        return v4Forbidden(addr);
    if (family == 6 && len == 16)
        return v6Forbidden(addr);
    return true;
}

bool hostForbidden(const std::string& host) {
    std::string text = lower(trim(host));
    if (text.empty())
        return true;
    if (!text.empty() && text[text.size() - 1] == '.')
        text.erase(text.size() - 1);
    if (text == "localhost")
        return true;
    unsigned char v4[4];
    if (parseIpv4(text, v4))
        return v4Forbidden(v4);
    unsigned char v6[16];
    if (parseIpv6(text, v6))
        return v6Forbidden(v6);
    return false;
}

bool parseRuntimeJson(const std::string& json, RuntimeNode* node, std::string* error) {
    if (!node)
        return false;
    *node = RuntimeNode();
    size_t nodeAt = json.find("\"node\"");
    if (nodeAt == std::string::npos) {
        if (error)
            *error = "proxy_err_bad_server";
        return false;
    }
    std::string head = json.substr(0, nodeAt);
    std::string body = json.substr(nodeAt);
    std::string listen;
    if (!findString(head, "listen", &listen) || listen != "127.0.0.1") {
        if (error)
            *error = "proxy_err_bad_listen";
        return false;
    }
    int listenPort = 0;
    if (!findNumber(head, "port", &listenPort) || listenPort != 17890) {
        if (error)
            *error = "proxy_err_bad_port";
        return false;
    }
    if (!findString(body, "server", &node->server) || node->server.empty() || hostForbidden(node->server)) {
        if (error)
            *error = "proxy_err_bad_server";
        return false;
    }
    if (!findString(body, "type", &node->type) || node->type.empty())
        node->type = "ss";
    node->type = lower(node->type);
    if (!findString(body, "password", &node->password) || node->password.empty()) {
        if (error)
            *error = "proxy_err_no_pass";
        return false;
    }
    int nodePort = 0;
    if (!findNumber(body, "port", &nodePort)) {
        if (error)
            *error = "proxy_err_bad_server";
        return false;
    }
    node->port = nodePort;
    if (node->type == "anytls") {
        if (body.find("\"skipVerify\":true") == std::string::npos) {
            if (error)
                *error = "proxy_err_cert";
            return false;
        }
        node->insecure = true;
        findString(body, "sni", &node->sni);
        findString(body, "alpn", &node->alpn);
        if (node->sni.size() > 253 || node->alpn.size() > 32) {
            if (error)
                *error = "proxy_err_bad_server";
            return false;
        }
        return true;
    }
    if (node->type != "ss") {
        if (error)
            *error = "proxy_reason_protocol";
        return false;
    }
    if (!findString(body, "cipher", &node->cipher)) {
        if (error)
            *error = "proxy_reason_cipher";
        return false;
    }
    node->cipher = lower(node->cipher);
    if (node->cipher != "aes-128-gcm" && node->cipher != "aes-256-gcm" &&
        node->cipher != "chacha20-ietf-poly1305") {
        if (error)
            *error = "proxy_reason_cipher";
        return false;
    }
    return true;
}

bool runtimePathAllowed(const std::string& path) {
    if (path.empty() || path.find("..") != std::string::npos)
        return false;
    bool absolute = path.size() >= 3 && path[1] == ':' && (path[2] == '\\' || path[2] == '/');
    if (!absolute && !(path.size() > 0 && (path[0] == '/' || path[0] == '\\')))
        return false;
    std::string name = "proxy-runtime.json";
    if (path.size() < name.size())
        return false;
    return path.compare(path.size() - name.size(), name.size(), name) == 0;
}

void publishNode(const ProxyNode& node, bool selected, PublicNode* out) {
    out->name = node.name;
    out->type = node.type;
    out->server = node.server;
    out->reason = node.reason;
    out->port = node.port;
    out->supported = node.supported;
    out->selected = selected;
}
