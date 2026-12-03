#ifndef BB10_PROXY_SUBSCRIPTION_H
#define BB10_PROXY_SUBSCRIPTION_H

#include "yaml_subset.h"

#include <string>
#include <vector>

struct ProxyNode {
    std::string name;
    std::string type;
    std::string server;
    std::string cipher;
    std::string password;
    std::string sni;
    std::string alpn;
    std::string reason;
    int port;
    bool supported;
    bool insecure;

    ProxyNode() : port(0), supported(false), insecure(false) {}
};

struct Subscription {
    std::vector<ProxyNode> nodes;
    std::vector<std::string> rules;
};

bool interpretSubscription(const std::string& body, Subscription* out, YamlError* error);

#endif
