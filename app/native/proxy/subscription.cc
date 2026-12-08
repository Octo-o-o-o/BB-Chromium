#include "subscription.h"

#include <cctype>
#include <cstdio>

namespace {

std::string trimCopy(const std::string& text) {
    size_t begin = 0;
    while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin])))
        ++begin;
    size_t end = text.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])))
        --end;
    return text.substr(begin, end - begin);
}

bool failNode(YamlError* error, int line) {
    if (error) {
        error->line = line;
        if (line > 0) {
            char number[16];
            std::sprintf(number, "%d", line);
            error->message = std::string("proxy_err_line|") + number + "|proxy_err_parse";
        } else {
            error->message = "proxy_err_parse";
        }
    }
    return false;
}

std::string lower(std::string text) {
    for (size_t i = 0; i < text.size(); ++i)
        text[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(text[i])));
    return text;
}

bool equalsFold(const std::string& left, const std::string& right) {
    return lower(left) == lower(right);
}

const YamlValue* findAny(const YamlValue& map, const char* first, const char* second) {
    const YamlValue* value = map.find(first);
    if (value)
        return value;
    if (second)
        return map.find(second);
    return 0;
}

bool hasProxies(const YamlValue& root) {
    const YamlValue* value = findAny(root, "proxies", "Proxy");
    return value && value->type == YamlValue::kList;
}

bool parsePort(const std::string& text, int* port) {
    if (text.empty() || text.size() > 5)
        return false;
    int value = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9')
            return false;
        value = value * 10 + (text[i] - '0');
    }
    if (value < 1 || value > 65535)
        return false;
    *port = value;
    return true;
}

bool field(const YamlValue& item, const char* key, std::string* out) {
    const YamlValue* value = item.find(key);
    if (!value || value->type != YamlValue::kString)
        return false;
    *out = value->text;
    return true;
}

bool scalar(const YamlValue& item, const char* key, std::string* out) {
    const YamlValue* value = item.find(key);
    if (!value)
        return false;
    if (value->type == YamlValue::kString) {
        *out = value->text;
        return true;
    }
    if (value->type != YamlValue::kList)
        return false;
    out->clear();
    for (size_t i = 0; i < value->list.size(); ++i) {
        if (value->list[i].type != YamlValue::kString)
            continue;
        if (!out->empty())
            *out = value->list[i].text;
        else
            *out = value->list[i].text;
        return true;
    }
    return false;
}

bool buildNodes(const YamlValue& root, Subscription* out, YamlError* error) {
    const YamlValue* proxies = findAny(root, "proxies", "Proxy");
    if (!proxies || proxies->type != YamlValue::kList) {
        if (error)
            error->message = "proxy_err_no_nodes";
        return false;
    }
    if (proxies->list.size() > 300) {
        if (error)
            error->message = "proxy_err_too_many_nodes";
        return false;
    }
    std::vector<ProxyNode> all;
    for (size_t i = 0; i < proxies->list.size(); ++i) {
        const YamlValue& item = proxies->list[i];
        if (item.type != YamlValue::kMap)
            return failNode(error, item.line);
        ProxyNode node;
        if (!field(item, "name", &node.name) || trimCopy(node.name).empty()) {
            if (error) {
                error->line = item.line;
                if (item.line > 0) {
                    char number[16];
                    std::sprintf(number, "%d", item.line);
                    error->message = std::string("proxy_err_line|") + number + "|proxy_err_missing_name";
                } else {
                    error->message = "proxy_err_missing_name";
                }
            }
            return false;
        }
        node.name = trimCopy(node.name);
        for (size_t j = 0; j < all.size(); ++j) {
            if (all[j].name == node.name) {
                if (error) {
                    error->line = item.line;
                    if (item.line > 0) {
                        char number[16];
                        std::sprintf(number, "%d", item.line);
                        error->message = std::string("proxy_err_line|") + number + "|proxy_err_dup_name";
                    } else {
                        error->message = "proxy_err_dup_name";
                    }
                }
                return false;
            }
        }
        field(item, "type", &node.type);
        field(item, "server", &node.server);
        field(item, "cipher", &node.cipher);
        field(item, "password", &node.password);
        scalar(item, "sni", &node.sni);
        scalar(item, "alpn", &node.alpn);
        std::string skipVerify;
        scalar(item, "skip-cert-verify", &skipVerify);
        node.insecure = equalsFold(trimCopy(skipVerify), "true");
        node.sni = trimCopy(node.sni);
        node.alpn = trimCopy(node.alpn);
        std::string portText;
        field(item, "port", &portText);
        bool portOk = parsePort(portText, &node.port);
        std::string plugin;
        std::string obfs;
        std::string protocol;
        std::string network;
        field(item, "plugin", &plugin);
        field(item, "obfs", &obfs);
        field(item, "protocol", &protocol);
        field(item, "network", &network);
        bool transport = !trimCopy(plugin).empty() || !trimCopy(obfs).empty() ||
                         !trimCopy(protocol).empty() ||
                         (!trimCopy(network).empty() && !equalsFold(network, "tcp"));
        if (node.type.empty() || trimCopy(node.server).empty() || !portOk) {
            node.reason = "proxy_reason_incomplete";
        } else if (equalsFold(node.type, "anytls")) {
            if (transport)
                node.reason = "proxy_reason_plugin_transport";
            else if (node.password.empty())
                node.reason = "proxy_reason_no_pass";
            else if (!node.insecure)
                node.reason = "proxy_reason_cert";
            else {
                node.supported = true;
                node.type = "anytls";
            }
        } else if (!equalsFold(node.type, "ss")) {
            node.reason = "proxy_reason_protocol";
        } else if (transport) {
            node.reason = "proxy_reason_plugin";
        } else if (!equalsFold(node.cipher, "aes-128-gcm") &&
                   !equalsFold(node.cipher, "aes-256-gcm") &&
                   !equalsFold(node.cipher, "chacha20-ietf-poly1305")) {
            node.reason = "proxy_reason_cipher";
        } else if (node.password.empty()) {
            node.reason = "proxy_reason_no_pass";
        } else {
            node.supported = true;
            node.cipher = lower(node.cipher);
            node.type = "ss";
        }
        node.server = trimCopy(node.server);
        all.push_back(node);
    }

    const YamlValue* groups = findAny(root, "proxy-groups", "Proxy Group");
    std::vector<std::string> selected;
    bool hasSelect = false;
    if (groups && groups->type == YamlValue::kList) {
        for (size_t i = 0; i < groups->list.size() && !hasSelect; ++i) {
            const YamlValue& group = groups->list[i];
            if (group.type != YamlValue::kMap)
                continue;
            std::string type;
            field(group, "type", &type);
            if (!equalsFold(type, "select"))
                continue;
            hasSelect = true;
            const YamlValue* names = group.find("proxies");
            if (!names || names->type != YamlValue::kList)
                break;
            for (size_t n = 0; n < names->list.size(); ++n) {
                if (names->list[n].type != YamlValue::kString)
                    continue;
                selected.push_back(names->list[n].text);
            }
        }
    }
    if (!hasSelect) {
        out->nodes = all;
        return true;
    }
    std::vector<ProxyNode> filtered;
    for (size_t i = 0; i < selected.size(); ++i) {
        if (equalsFold(selected[i], "DIRECT") || equalsFold(selected[i], "REJECT"))
            continue;
        for (size_t n = 0; n < all.size(); ++n) {
            if (all[n].name != selected[i])
                continue;
            bool seen = false;
            for (size_t k = 0; k < filtered.size(); ++k) {
                if (filtered[k].name == all[n].name)
                    seen = true;
            }
            if (!seen)
                filtered.push_back(all[n]);
        }
    }
    out->nodes = filtered.empty() ? all : filtered;
    return true;
}

int b64Value(char c) {
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    if (c == '+' || c == '-')
        return 62;
    if (c == '/' || c == '_')
        return 63;
    return -1;
}

bool decodeBase64(const std::string& input, std::string* out) {
    std::string packed;
    for (size_t i = 0; i < input.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(input[i]);
        if (std::isspace(c))
            continue;
        packed.push_back(static_cast<char>(c));
    }
    if (packed.empty() || packed.size() % 4 == 1)
        return false;
    out->clear();
    for (size_t i = 0; i < packed.size(); i += 4) {
        int values[4];
        int count = 0;
        for (int n = 0; n < 4; ++n) {
            if (i + static_cast<size_t>(n) >= packed.size() || packed[i + n] == '=') {
                values[n] = 0;
                continue;
            }
            values[n] = b64Value(packed[i + n]);
            if (values[n] < 0)
                return false;
            ++count;
        }
        if (count < 2)
            return false;
        unsigned triple = (values[0] << 18) | (values[1] << 12) | (values[2] << 6) | values[3];
        out->push_back(static_cast<char>((triple >> 16) & 0xFF));
        if (i + 2 < packed.size() && packed[i + 2] != '=')
            out->push_back(static_cast<char>((triple >> 8) & 0xFF));
        if (i + 3 < packed.size() && packed[i + 3] != '=')
            out->push_back(static_cast<char>(triple & 0xFF));
    }
    return true;
}

bool shareLinks(const std::string& text) {
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos)
            end = text.size();
        std::string line = trimCopy(text.substr(start, end - start));
        if (line.size() >= 5 && lower(line.substr(0, 5)) == "ss://")
            return true;
        if (end == text.size())
            break;
        start = end + 1;
    }
    return false;
}

bool interpretParsed(const YamlValue& root, Subscription* out, YamlError* error) {
    if (!hasProxies(root)) {
        if (error)
            error->message = "proxy_err_no_nodes";
        return false;
    }
    return buildNodes(root, out, error);
}

struct GroupHead {
    std::string name;
    std::string first;
};

std::string groupAction(const std::vector<GroupHead>& groups, const std::string& name, int depth) {
    if (equalsFold(name, "DIRECT"))
        return "DIRECT";
    if (equalsFold(name, "REJECT") || equalsFold(name, "REJECT-DROP"))
        return "REJECT";
    if (depth > 8)
        return "PROXY";
    for (size_t i = 0; i < groups.size(); ++i) {
        if (groups[i].name != name)
            continue;
        if (groups[i].first.empty())
            return "PROXY";
        return groupAction(groups, groups[i].first, depth + 1);
    }
    return "PROXY";
}

void appendGroups(const YamlValue& root, std::vector<std::string>* rules) {
    if (!rules)
        return;
    const YamlValue* groups = findAny(root, "proxy-groups", "Proxy Group");
    if (!groups || groups->type != YamlValue::kList)
        return;
    std::vector<GroupHead> heads;
    for (size_t i = 0; i < groups->list.size() && heads.size() < 48; ++i) {
        const YamlValue& group = groups->list[i];
        if (group.type != YamlValue::kMap)
            continue;
        std::string name;
        field(group, "name", &name);
        name = trimCopy(name);
        if (name.empty() || name.find('\n') != std::string::npos || name.find('\r') != std::string::npos)
            continue;
        GroupHead head;
        head.name = name;
        const YamlValue* members = group.find("proxies");
        if (members && members->type == YamlValue::kList) {
            for (size_t n = 0; n < members->list.size(); ++n) {
                if (members->list[n].type != YamlValue::kString)
                    continue;
                head.first = trimCopy(members->list[n].text);
                break;
            }
        }
        heads.push_back(head);
    }
    if (heads.empty())
        return;
    std::vector<std::string> prefixed;
    for (size_t i = 0; i < heads.size(); ++i)
        prefixed.push_back("GROUP " + heads[i].name + " " + groupAction(heads, heads[i].name, 0));
    prefixed.insert(prefixed.end(), rules->begin(), rules->end());
    rules->swap(prefixed);
}

}  // namespace

static std::string trimRule(const std::string& text) {
    size_t begin = 0;
    while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin])))
        ++begin;
    size_t end = text.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])))
        --end;
    return text.substr(begin, end - begin);
}

void collectRules(const std::string& body, std::vector<std::string>* rules) {
    size_t start = 0;
    bool inRules = false;
    int rulesIndent = -1;
    while (start <= body.size()) {
        size_t end = body.find('\n', start);
        if (end == std::string::npos)
            end = body.size();
        std::string line = body.substr(start, end - start);
        if (!line.empty() && line[line.size() - 1] == '\r')
            line.erase(line.size() - 1);
        int indent = 0;
        while (indent < static_cast<int>(line.size()) && line[static_cast<size_t>(indent)] == ' ')
            ++indent;
        std::string text = trimRule(line.substr(static_cast<size_t>(indent)));
        if (!inRules) {
            if (text == "rules:" || text == "Rule:") {
                inRules = true;
                rulesIndent = indent;
            }
        } else if (text.empty()) {
        } else if (indent <= rulesIndent) {
            break;
        } else if (text.size() > 2 && text[0] == '-' && text[1] == ' ') {
            std::string item = trimRule(text.substr(2));
            if (item.size() >= 2 && ((item[0] == '"' && item[item.size() - 1] == '"') ||
                                     (item[0] == '\'' && item[item.size() - 1] == '\'')))
                item = item.substr(1, item.size() - 2);
            if (item.find("<<") == std::string::npos && item.find(" *") == std::string::npos &&
                item.find("*") != 0 && !item.empty())
                rules->push_back(item);
        }
        if (end == body.size())
            break;
        start = end + 1;
    }
}

bool interpretSubscription(const std::string& body, Subscription* out, YamlError* error) {
    if (!out)
        return false;
    out->nodes.clear();
    out->rules.clear();
    if (error) {
        error->line = 0;
        error->message.clear();
    }
    YamlValue root;
    YamlError primary;
    if (parseYamlSubset(body, &root, &primary) && hasProxies(root)) {
        if (!interpretParsed(root, out, error))
            return false;
        collectRules(body, &out->rules);
        appendGroups(root, &out->rules);
        return true;
    }
    if (primary.message.empty() && !hasProxies(root)) {
        if (error)
            error->message = "proxy_err_no_nodes";
        return false;
    }
    std::string decoded;
    if (!decodeBase64(body, &decoded)) {
        if (error)
            *error = primary;
        return false;
    }
    if (shareLinks(decoded)) {
        if (error)
            error->message = "proxy_err_share_list";
        return false;
    }
    YamlValue second;
    YamlError secondError;
    if (!parseYamlSubset(decoded, &second, &secondError) || !hasProxies(second)) {
        if (error)
            *error = primary.message.empty() ? secondError : primary;
        return false;
    }
    if (!interpretParsed(second, out, error))
        return false;
    collectRules(decoded, &out->rules);
    appendGroups(second, &out->rules);
    return true;
}
