#include "yaml_subset.h"

#include <cctype>
#include <cstdio>

namespace {

std::string lineMsg(int line, const char* what) {
    char number[16];
    std::sprintf(number, "%d", line);
    return std::string("proxy_err_line|") + number + "|" + what;
}

bool fail(YamlError* error, int line, const char* what) {
    if (error) {
        error->line = line;
        error->message = line > 0 ? lineMsg(line, what) : what;
    }
    return false;
}

std::string rtrim(std::string text) {
    while (!text.empty()) {
        char c = text[text.size() - 1];
        if (c != ' ' && c != '\t')
            break;
        text.erase(text.size() - 1);
    }
    return text;
}

std::string trim(const std::string& text) {
    size_t begin = 0;
    while (begin < text.size() && (text[begin] == ' ' || text[begin] == '\t'))
        ++begin;
    size_t end = text.size();
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t'))
        --end;
    return text.substr(begin, end - begin);
}

std::string stripComment(const std::string& line) {
    bool single = false;
    bool dbl = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (dbl) {
            if (c == '\\') {
                ++i;
                continue;
            }
            if (c == '"')
                dbl = false;
            continue;
        }
        if (single) {
            if (c == '\'' && i + 1 < line.size() && line[i + 1] == '\'') {
                ++i;
                continue;
            }
            if (c == '\'')
                single = false;
            continue;
        }
        if (c == '"') {
            dbl = true;
            continue;
        }
        if (c == '\'') {
            single = true;
            continue;
        }
        if (c == '#' && (i == 0 || std::isspace(static_cast<unsigned char>(line[i - 1]))))
            return line.substr(0, i);
    }
    return line;
}

struct Line {
    int no;
    int indent;
    std::string text;
};

bool splitLines(const std::string& input, std::vector<Line>* out, YamlError* error) {
    std::string text = input;
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }
    size_t start = 0;
    int number = 1;
    bool begun = false;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos)
            end = text.size();
        std::string raw = rtrim(stripComment(text.substr(start, end - start)));
        if (!raw.empty() && raw[raw.size() - 1] == '\r')
            raw.erase(raw.size() - 1);
        int indent = 0;
        while (indent < static_cast<int>(raw.size()) && raw[indent] == ' ')
            ++indent;
        if (indent < static_cast<int>(raw.size()) && raw[indent] == '\t')
            return fail(error, number, "proxy_err_tab_indent");
        std::string body = raw.substr(static_cast<size_t>(indent));
        if (body == "---") {
            if (begun)
                return fail(error, number, "proxy_err_parse");
        } else if (!body.empty()) {
            begun = true;
            Line line;
            line.no = number;
            line.indent = indent;
            line.text = body;
            out->push_back(line);
        }
        if (end == text.size())
            break;
        start = end + 1;
        ++number;
    }
    return true;
}

bool tokenEdge(const std::string& text, size_t index) {
    if (index == 0)
        return true;
    char prev = text[index - 1];
    return std::isspace(static_cast<unsigned char>(prev)) ||
           prev == ',' || prev == '[' || prev == '{' || prev == ':';
}

bool rejectConstructs(const std::string& text, int line, YamlError* error) {
    bool single = false;
    bool dbl = false;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (dbl) {
            if (c == '\\') {
                ++i;
                continue;
            }
            if (c == '"')
                dbl = false;
            continue;
        }
        if (single) {
            if (c == '\'' && i + 1 < text.size() && text[i + 1] == '\'') {
                ++i;
                continue;
            }
            if (c == '\'')
                single = false;
            continue;
        }
        if (c == '"') {
            dbl = true;
            continue;
        }
        if (c == '\'') {
            single = true;
            continue;
        }
        if (!tokenEdge(text, i))
            continue;
        if (c == '&' || c == '*')
            return fail(error, line, "proxy_err_yaml_anchor");
        if (c == '<' && i + 1 < text.size() && text[i + 1] == '<')
            return fail(error, line, "proxy_err_yaml_merge");
    }
    return true;
}

bool isDash(const std::string& text) {
    return text.size() >= 2 && text[0] == '-' && text[1] == ' ';
}

bool findColon(const std::string& text, size_t* pos) {
    bool single = false;
    bool dbl = false;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (dbl) {
            if (c == '\\') {
                ++i;
                continue;
            }
            if (c == '"')
                dbl = false;
            continue;
        }
        if (single) {
            if (c == '\'' && i + 1 < text.size() && text[i + 1] == '\'') {
                ++i;
                continue;
            }
            if (c == '\'')
                single = false;
            continue;
        }
        if (c == '"') {
            dbl = true;
            continue;
        }
        if (c == '\'') {
            single = true;
            continue;
        }
        if (c != ':')
            continue;
        if (i + 2 < text.size() && text[i + 1] == '/' && text[i + 2] == '/')
            continue;
        *pos = i;
        return true;
    }
    return false;
}

std::string unquote(const std::string& raw) {
    std::string text = trim(raw);
    if (text.size() >= 2 && text[0] == '"' && text[text.size() - 1] == '"') {
        std::string out;
        for (size_t i = 1; i + 1 < text.size(); ++i) {
            if (text[i] == '\\' && i + 1 + 1 <= text.size()) {
                char n = text[++i];
                if (n == 'n')
                    out.push_back('\n');
                else if (n == 't')
                    out.push_back('\t');
                else
                    out.push_back(n);
            } else {
                out.push_back(text[i]);
            }
        }
        return out;
    }
    if (text.size() >= 2 && text[0] == '\'' && text[text.size() - 1] == '\'') {
        std::string out;
        for (size_t i = 1; i + 1 < text.size(); ++i) {
            if (text[i] == '\'' && i + 1 + 1 <= text.size() && text[i + 1] == '\'') {
                out.push_back('\'');
                ++i;
            } else {
                out.push_back(text[i]);
            }
        }
        return out;
    }
    return text;
}

int flowDepth(const std::string& text) {
    int depth = 0;
    bool single = false;
    bool dbl = false;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (dbl) {
            if (c == '\\') {
                ++i;
                continue;
            }
            if (c == '"')
                dbl = false;
            continue;
        }
        if (single) {
            if (c == '\'' && i + 1 < text.size() && text[i + 1] == '\'') {
                ++i;
                continue;
            }
            if (c == '\'')
                single = false;
            continue;
        }
        if (c == '"') {
            dbl = true;
            continue;
        }
        if (c == '\'') {
            single = true;
            continue;
        }
        if (c == '{' || c == '[')
            ++depth;
        else if (c == '}' || c == ']')
            --depth;
    }
    return depth;
}

struct Doc {
    const std::vector<Line>* lines;
    int index;
    YamlError* error;
};

bool parseFlow(const std::string& text, int line, YamlValue* out, YamlError* error);

bool parseNode(Doc* doc, int minIndent, YamlValue* out);

bool parseKeyed(Doc* doc, int keyIndent, const std::string& rest, int line, YamlValue* out) {
    std::string value = trim(rest);
    if (value.empty()) {
        if (doc->index < static_cast<int>(doc->lines->size()) &&
            (*doc->lines)[doc->index].indent > keyIndent) {
            return parseNode(doc, keyIndent + 1, out);
        }
        *out = YamlValue();
        out->line = line;
        out->text.clear();
        return true;
    }
    if (value[0] == '|' || value[0] == '>')
        return fail(doc->error, line, "proxy_err_yaml_literal");
    if (value[0] == '{' || value[0] == '[') {
        std::string span = value;
        while (flowDepth(span) > 0 && doc->index < static_cast<int>(doc->lines->size())) {
            const Line& next = (*doc->lines)[doc->index];
            if (!rejectConstructs(next.text, next.no, doc->error))
                return false;
            span += " ";
            span += next.text;
            ++doc->index;
        }
        if (flowDepth(span) != 0)
            return fail(doc->error, line, "proxy_err_parse");
        return parseFlow(span, line, out, doc->error);
    }
    *out = YamlValue();
    out->line = line;
    out->text = unquote(value);
    return true;
}

bool parseMap(Doc* doc, int indent, YamlValue* out) {
    out->type = YamlValue::kMap;
    out->line = (*doc->lines)[doc->index].no;
    while (doc->index < static_cast<int>(doc->lines->size())) {
        const Line& line = (*doc->lines)[doc->index];
        if (line.indent < indent)
            break;
        if (line.indent > indent || isDash(line.text))
            return fail(doc->error, line.no, "proxy_err_parse");
        if (!rejectConstructs(line.text, line.no, doc->error))
            return false;
        size_t colon = 0;
        if (!findColon(line.text, &colon))
            return fail(doc->error, line.no, "proxy_err_parse");
        std::string key = unquote(line.text.substr(0, colon));
        std::string rest = line.text.substr(colon + 1);
        int number = line.no;
        ++doc->index;
        YamlValue child;
        if (!parseKeyed(doc, indent, rest, number, &child))
            return false;
        out->map.push_back(std::make_pair(key, child));
    }
    return true;
}

bool parseSeq(Doc* doc, int dashIndent, YamlValue* out) {
    out->type = YamlValue::kList;
    out->line = (*doc->lines)[doc->index].no;
    while (doc->index < static_cast<int>(doc->lines->size())) {
        const Line& line = (*doc->lines)[doc->index];
        if (line.indent != dashIndent || !isDash(line.text))
            break;
        if (!rejectConstructs(line.text, line.no, doc->error))
            return false;
        int keyIndent = dashIndent + 1;
        while (keyIndent - dashIndent < static_cast<int>(line.text.size()) &&
               line.text[static_cast<size_t>(keyIndent - dashIndent)] == ' ') {
            ++keyIndent;
        }
        std::string rest = trim(line.text.substr(1));
        int number = line.no;
        ++doc->index;
        YamlValue item;
        item.line = number;
        size_t colon = 0;
        if (rest.empty()) {
            if (doc->index < static_cast<int>(doc->lines->size()) &&
                (*doc->lines)[doc->index].indent > dashIndent) {
                if (!parseNode(doc, dashIndent + 1, &item))
                    return false;
            }
        } else if (rest[0] == '{' || rest[0] == '[') {
            if (!parseKeyed(doc, keyIndent, rest, number, &item))
                return false;
        } else if (rest[0] == '|' || rest[0] == '>') {
            return fail(doc->error, number, "proxy_err_yaml_literal");
        } else if (findColon(rest, &colon)) {
            item.type = YamlValue::kMap;
            bool first = true;
            while (true) {
                std::string key;
                std::string value;
                int keyLine = number;
                if (first) {
                    key = unquote(rest.substr(0, colon));
                    value = rest.substr(colon + 1);
                    first = false;
                } else {
                    if (doc->index >= static_cast<int>(doc->lines->size()))
                        break;
                    const Line& next = (*doc->lines)[doc->index];
                    if (next.indent != keyIndent || isDash(next.text))
                        break;
                    if (!rejectConstructs(next.text, next.no, doc->error))
                        return false;
                    size_t keyColon = 0;
                    if (!findColon(next.text, &keyColon))
                        return fail(doc->error, next.no, "proxy_err_parse");
                    key = unquote(next.text.substr(0, keyColon));
                    value = next.text.substr(keyColon + 1);
                    keyLine = next.no;
                    ++doc->index;
                }
                YamlValue child;
                if (!parseKeyed(doc, keyIndent, value, keyLine, &child))
                    return false;
                item.map.push_back(std::make_pair(key, child));
            }
        } else {
            item.text = unquote(rest);
        }
        out->list.push_back(item);
    }
    return true;
}

bool parseNode(Doc* doc, int minIndent, YamlValue* out) {
    if (doc->index >= static_cast<int>(doc->lines->size()))
        return fail(doc->error, 0, "proxy_err_parse");
    const Line& line = (*doc->lines)[doc->index];
    if (line.indent < minIndent)
        return fail(doc->error, line.no, "proxy_err_parse");
    if (isDash(line.text))
        return parseSeq(doc, line.indent, out);
    return parseMap(doc, line.indent, out);
}

bool skipValue(Doc* doc, int indent, const std::string& rest) {
    std::string value = trim(rest);
    if (!value.empty()) {
        if ((value[0] == '{' || value[0] == '[') && flowDepth(value) > 0) {
            std::string span = value;
            while (flowDepth(span) > 0 && doc->index < static_cast<int>(doc->lines->size())) {
                span += " ";
                span += (*doc->lines)[doc->index].text;
                ++doc->index;
            }
        }
        return true;
    }
    while (doc->index < static_cast<int>(doc->lines->size()) &&
           (*doc->lines)[doc->index].indent > indent) {
        ++doc->index;
    }
    return true;
}

bool keptKey(const std::string& key) {
    return key == "proxies" || key == "proxy-groups" || key == "Proxy" || key == "Proxy Group";
}

bool parseTop(Doc* doc, YamlValue* out) {
    out->type = YamlValue::kMap;
    out->line = doc->lines->empty() ? 0 : (*doc->lines)[0].no;
    if (doc->lines->empty())
        return true;
    int indent = (*doc->lines)[0].indent;
    while (doc->index < static_cast<int>(doc->lines->size())) {
        const Line& line = (*doc->lines)[doc->index];
        if (line.indent < indent)
            break;
        if (line.indent > indent || isDash(line.text))
            return fail(doc->error, line.no, "proxy_err_parse");
        size_t colon = 0;
        if (!findColon(line.text, &colon))
            return fail(doc->error, line.no, "proxy_err_parse");
        std::string key = unquote(line.text.substr(0, colon));
        std::string rest = line.text.substr(colon + 1);
        int number = line.no;
        bool keep = keptKey(key);
        if (keep && !rejectConstructs(line.text, line.no, doc->error))
            return false;
        ++doc->index;
        if (!keep) {
            if (!skipValue(doc, indent, rest))
                return false;
            continue;
        }
        YamlValue child;
        if (!parseKeyed(doc, indent, rest, number, &child))
            return false;
        out->map.push_back(std::make_pair(key, child));
    }
    return true;
}

struct Flow {
    const std::string& text;
    size_t index;
    int line;
    YamlError* error;
    explicit Flow(const std::string& in, int at, YamlError* err)
        : text(in), index(0), line(at), error(err) {}
};

void skipFlowSpace(Flow* flow) {
    while (flow->index < flow->text.size() &&
           std::isspace(static_cast<unsigned char>(flow->text[flow->index]))) {
        ++flow->index;
    }
}

bool parseFlowValue(Flow* flow, YamlValue* out);

bool parseQuoted(Flow* flow, YamlValue* out) {
    char quote = flow->text[flow->index++];
    std::string value;
    while (flow->index < flow->text.size()) {
        char c = flow->text[flow->index++];
        if (quote == '"') {
            if (c == '\\') {
                if (flow->index >= flow->text.size())
                    return fail(flow->error, flow->line, "proxy_err_parse");
                char n = flow->text[flow->index++];
                if (n == 'n')
                    value.push_back('\n');
                else if (n == 't')
                    value.push_back('\t');
                else
                    value.push_back(n);
                continue;
            }
            if (c == '"') {
                *out = YamlValue();
                out->line = flow->line;
                out->text = value;
                return true;
            }
        } else if (c == '\'') {
            if (flow->index < flow->text.size() && flow->text[flow->index] == '\'') {
                value.push_back('\'');
                ++flow->index;
                continue;
            }
            *out = YamlValue();
            out->line = flow->line;
            out->text = value;
            return true;
        }
        value.push_back(c);
    }
    return fail(flow->error, flow->line, "proxy_err_parse");
}

bool parsePlain(Flow* flow, const std::string& stop, YamlValue* out) {
    size_t begin = flow->index;
    while (flow->index < flow->text.size() && stop.find(flow->text[flow->index]) == std::string::npos)
        ++flow->index;
    *out = YamlValue();
    out->line = flow->line;
    out->text = trim(flow->text.substr(begin, flow->index - begin));
    return true;
}

bool parseFlowValue(Flow* flow, YamlValue* out) {
    skipFlowSpace(flow);
    if (flow->index >= flow->text.size())
        return fail(flow->error, flow->line, "proxy_err_parse");
    char c = flow->text[flow->index];
    if (c == '"' || c == '\'')
        return parseQuoted(flow, out);
    if (c == '{' || c == '[') {
        size_t begin = flow->index;
        int depth = 0;
        bool single = false;
        bool dbl = false;
        for (; flow->index < flow->text.size(); ++flow->index) {
            char n = flow->text[flow->index];
            if (dbl) {
                if (n == '\\') {
                    ++flow->index;
                    continue;
                }
                if (n == '"')
                    dbl = false;
                continue;
            }
            if (single) {
                if (n == '\'' && flow->index + 1 < flow->text.size() && flow->text[flow->index + 1] == '\'') {
                    ++flow->index;
                    continue;
                }
                if (n == '\'')
                    single = false;
                continue;
            }
            if (n == '"') {
                dbl = true;
                continue;
            }
            if (n == '\'') {
                single = true;
                continue;
            }
            if (n == '{' || n == '[')
                ++depth;
            else if (n == '}' || n == ']') {
                --depth;
                if (depth == 0) {
                    ++flow->index;
                    return parseFlow(flow->text.substr(begin, flow->index - begin), flow->line, out, flow->error);
                }
            }
        }
        return fail(flow->error, flow->line, "proxy_err_parse");
    }
    return parsePlain(flow, ",}]", out);
}

bool parseFlowMap(Flow* flow, YamlValue* out) {
    ++flow->index;
    out->type = YamlValue::kMap;
    out->line = flow->line;
    skipFlowSpace(flow);
    if (flow->index < flow->text.size() && flow->text[flow->index] == '}') {
        ++flow->index;
        return true;
    }
    while (flow->index < flow->text.size()) {
        skipFlowSpace(flow);
        YamlValue key;
        if (flow->index < flow->text.size() &&
            (flow->text[flow->index] == '"' || flow->text[flow->index] == '\'')) {
            if (!parseQuoted(flow, &key))
                return false;
        } else {
            if (!parsePlain(flow, ":", &key))
                return false;
        }
        skipFlowSpace(flow);
        if (flow->index >= flow->text.size() || flow->text[flow->index] != ':')
            return fail(flow->error, flow->line, "proxy_err_parse");
        ++flow->index;
        YamlValue value;
        if (!parseFlowValue(flow, &value))
            return false;
        out->map.push_back(std::make_pair(key.text, value));
        skipFlowSpace(flow);
        if (flow->index < flow->text.size() && flow->text[flow->index] == ',') {
            ++flow->index;
            continue;
        }
        if (flow->index < flow->text.size() && flow->text[flow->index] == '}') {
            ++flow->index;
            return true;
        }
        return fail(flow->error, flow->line, "proxy_err_parse");
    }
    return fail(flow->error, flow->line, "proxy_err_parse");
}

bool parseFlowList(Flow* flow, YamlValue* out) {
    ++flow->index;
    out->type = YamlValue::kList;
    out->line = flow->line;
    skipFlowSpace(flow);
    if (flow->index < flow->text.size() && flow->text[flow->index] == ']') {
        ++flow->index;
        return true;
    }
    while (flow->index < flow->text.size()) {
        YamlValue value;
        if (!parseFlowValue(flow, &value))
            return false;
        out->list.push_back(value);
        skipFlowSpace(flow);
        if (flow->index < flow->text.size() && flow->text[flow->index] == ',') {
            ++flow->index;
            continue;
        }
        if (flow->index < flow->text.size() && flow->text[flow->index] == ']') {
            ++flow->index;
            return true;
        }
        return fail(flow->error, flow->line, "proxy_err_parse");
    }
    return fail(flow->error, flow->line, "proxy_err_parse");
}

bool parseFlow(const std::string& text, int line, YamlValue* out, YamlError* error) {
    if (!rejectConstructs(text, line, error))
        return false;
    Flow flow(text, line, error);
    skipFlowSpace(&flow);
    if (flow.index >= text.size())
        return fail(error, line, "proxy_err_parse");
    bool ok = false;
    if (text[flow.index] == '{')
        ok = parseFlowMap(&flow, out);
    else if (text[flow.index] == '[')
        ok = parseFlowList(&flow, out);
    else
        return fail(error, line, "proxy_err_parse");
    if (!ok)
        return false;
    skipFlowSpace(&flow);
    if (flow.index != text.size())
        return fail(error, line, "proxy_err_parse");
    return true;
}

}  // namespace

const YamlValue* YamlValue::find(const std::string& key) const {
    for (size_t i = 0; i < map.size(); ++i) {
        if (map[i].first == key)
            return &map[i].second;
    }
    return 0;
}

std::string YamlValue::str(const std::string& key) const {
    const YamlValue* value = find(key);
    if (!value || value->type != kString)
        return std::string();
    return value->text;
}

bool parseYamlSubset(const std::string& input, YamlValue* out, YamlError* error) {
    if (!out)
        return false;
    *out = YamlValue();
    if (error) {
        error->line = 0;
        error->message.clear();
    }
    std::vector<Line> lines;
    if (!splitLines(input, &lines, error))
        return false;
    Doc doc;
    doc.lines = &lines;
    doc.index = 0;
    doc.error = error;
    return parseTop(&doc, out);
}
