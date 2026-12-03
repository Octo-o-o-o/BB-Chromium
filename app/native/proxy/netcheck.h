#ifndef BB10_PROXY_NETCHECK_H
#define BB10_PROXY_NETCHECK_H

#include "subscription.h"

#include <string>

struct RuntimeNode {
    std::string type;
    std::string server;
    std::string cipher;
    std::string password;
    std::string sni;
    std::string alpn;
    int port;
    bool insecure;
    RuntimeNode() : port(0), insecure(false) {}
};

struct PublicNode {
    std::string name;
    std::string type;
    std::string server;
    std::string reason;
    int port;
    bool supported;
    bool selected;
    PublicNode() : port(0), supported(false), selected(false) {}
};

bool hostForbidden(const std::string& host);
bool rawAddressForbidden(int family, const unsigned char* addr, int len);
bool parseRuntimeJson(const std::string& json, RuntimeNode* node, std::string* error);
bool runtimePathAllowed(const std::string& path);
void publishNode(const ProxyNode& node, bool selected, PublicNode* out);

#endif
