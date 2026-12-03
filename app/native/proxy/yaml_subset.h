#ifndef BB10_PROXY_YAML_SUBSET_H
#define BB10_PROXY_YAML_SUBSET_H

#include <string>
#include <utility>
#include <vector>

struct YamlValue {
    enum Type { kString, kList, kMap };
    Type type;
    int line;
    std::string text;
    std::vector<YamlValue> list;
    std::vector<std::pair<std::string, YamlValue> > map;

    YamlValue() : type(kString), line(0) {}

    const YamlValue* find(const std::string& key) const;
    std::string str(const std::string& key) const;
};

struct YamlError {
    int line;
    std::string message;
    YamlError() : line(0) {}
};

bool parseYamlSubset(const std::string& input, YamlValue* out, YamlError* error);

#endif
