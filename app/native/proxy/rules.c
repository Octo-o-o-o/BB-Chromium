#include "rules.h"

#include <stdlib.h>
#include <string.h>

static int lower_char(int c) {
    if (c >= 'A' && c <= 'Z')
        return c - 'A' + 'a';
    return c;
}

static int equals_fold(const char *left, const char *right) {
    while (*left && *right) {
        if (lower_char((unsigned char)*left) != lower_char((unsigned char)*right))
            return 0;
        ++left;
        ++right;
    }
    return *left == 0 && *right == 0;
}

static const char *skip_space(const char *text) {
    while (*text == ' ' || *text == '\t' || *text == '\r')
        ++text;
    return text;
}

static void copy_token(const char *start, const char *end, char *out, int out_len) {
    int n = (int)(end - start);
    if (n >= out_len)
        n = out_len - 1;
    if (n < 0)
        n = 0;
    if (n > 0)
        memcpy(out, start, (size_t)n);
    out[n] = 0;
    while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '\t'))
        out[--n] = 0;
}

static int host_equals(const char *host, const char *suffix, int suffix_only) {
    int host_len;
    int suffix_len;
    if (!host || !host[0] || !suffix || !suffix[0])
        return 0;
    host_len = (int)strlen(host);
    suffix_len = (int)strlen(suffix);
    if (suffix_len > host_len)
        return 0;
    if (!suffix_only)
        return equals_fold(host, suffix);
    if (equals_fold(host + host_len - suffix_len, suffix) == 0)
        return 0;
    return suffix_len == host_len || host[host_len - suffix_len - 1] == '.';
}

static int host_contains(const char *host, const char *keyword) {
    int host_len;
    int key_len;
    int i;
    if (!host || !keyword || !keyword[0])
        return 0;
    host_len = (int)strlen(host);
    key_len = (int)strlen(keyword);
    if (key_len > host_len)
        return 0;
    for (i = 0; i <= host_len - key_len; ++i) {
        int j;
        for (j = 0; j < key_len; ++j) {
            if (lower_char((unsigned char)host[i + j]) != lower_char((unsigned char)keyword[j]))
                break;
        }
        if (j == key_len)
            return 1;
    }
    return 0;
}

static int parse_ipv4(const char *text, unsigned char out[4]) {
    int part = 0;
    int value = 0;
    int digits = 0;
    while (*text) {
        if (*text >= '0' && *text <= '9') {
            value = value * 10 + (*text - '0');
            if (value > 255)
                return 0;
            ++digits;
        } else if (*text == '.' && digits > 0 && part < 3) {
            out[part++] = (unsigned char)value;
            value = 0;
            digits = 0;
        } else {
            return 0;
        }
        ++text;
    }
    if (part != 3 || digits == 0)
        return 0;
    out[part] = (unsigned char)value;
    return 1;
}

static int cidr_match(const unsigned char ip[4], const char *cidr) {
    char copy[64];
    char *slash;
    unsigned char network[4];
    int bits;
    unsigned int mask;
    unsigned int left;
    unsigned int right;
    int i;
    int n = 0;
    while (cidr[n] && n < 63) {
        copy[n] = cidr[n];
        ++n;
    }
    copy[n] = 0;
    slash = strchr(copy, '/');
    if (!slash)
        return 0;
    *slash = 0;
    bits = atoi(slash + 1);
    if (!parse_ipv4(copy, network) || bits < 0 || bits > 32)
        return 0;
    mask = bits == 0 ? 0 : 0xffffffffu << (32 - bits);
    left = 0;
    right = 0;
    for (i = 0; i < 4; ++i) {
        left = (left << 8) | ip[i];
        right = (right << 8) | network[i];
    }
    return (left & mask) == (right & mask);
}

struct GroupMap {
    char name[96];
    int action;
};

static int named_action(const char *policy) {
    if (equals_fold(policy, "DIRECT"))
        return 0;
    if (equals_fold(policy, "REJECT") || equals_fold(policy, "REJECT-DROP"))
        return 2;
    if (equals_fold(policy, "PROXY"))
        return 1;
    return -1;
}

static int action_for(const char *policy, const struct GroupMap *groups, int count) {
    int named = named_action(policy);
    int i;
    if (named >= 0)
        return named;
    for (i = 0; i < count; ++i) {
        if (equals_fold(policy, groups[i].name))
            return groups[i].action;
    }
    return 1;
}

static void remember_group(const char *line, const char *stop, struct GroupMap *groups, int *count) {
    const char *cursor;
    const char *last;
    char action[32];
    int named;
    int length;
    if (*count >= 48)
        return;
    if ((int)(stop - line) < 6)
        return;
    if (!(line[0] == 'G' || line[0] == 'g') || !(line[1] == 'R' || line[1] == 'r') ||
        !(line[2] == 'O' || line[2] == 'o') || !(line[3] == 'U' || line[3] == 'u') ||
        !(line[4] == 'P' || line[4] == 'p') || line[5] != ' ')
        return;
    cursor = skip_space(line + 6);
    last = stop;
    while (last > cursor && last[-1] != ' ' && last[-1] != '\t')
        --last;
    if (last <= cursor || last >= stop)
        return;
    copy_token(skip_space(last), stop, action, (int)sizeof(action));
    named = named_action(action);
    if (named < 0)
        return;
    length = (int)(last - cursor);
    while (length > 0 && (cursor[length - 1] == ' ' || cursor[length - 1] == '\t'))
        --length;
    if (length <= 0 || length >= (int)sizeof(groups[*count].name))
        return;
    memcpy(groups[*count].name, cursor, (size_t)length);
    groups[*count].name[length] = 0;
    groups[*count].action = named;
    *count += 1;
}

int rule_decide(const char *mode, const char *host, const unsigned char *ip, int ip_len, const char *rules) {
    const char *cursor;
    struct GroupMap groups[48];
    int group_count = 0;
    if (mode && equals_fold(mode, "direct"))
        return 0;
    if (!mode || equals_fold(mode, "global") || !rules || !rules[0])
        return mode && equals_fold(mode, "rule") ? 0 : 1;
    cursor = rules;
    while (*cursor) {
        const char *end = strchr(cursor, '\n');
        const char *line = skip_space(cursor);
        const char *stop;
        if (!end)
            end = cursor + strlen(cursor);
        stop = end;
        while (stop > line && (stop[-1] == '\r' || stop[-1] == ' ' || stop[-1] == '\t'))
            --stop;
        if (line < stop && line[0] != '#')
            remember_group(line, stop, groups, &group_count);
        if (*end == 0)
            break;
        cursor = end + 1;
    }
    cursor = rules;
    while (*cursor) {
        const char *end = strchr(cursor, '\n');
        const char *line = skip_space(cursor);
        char type[32];
        char value[256];
        char policy[128];
        const char *comma1;
        const char *comma2;
        const char *stop;
        int matched = 0;
        if (!end)
            end = cursor + strlen(cursor);
        stop = end;
        while (stop > line && (stop[-1] == '\r' || stop[-1] == ' ' || stop[-1] == '\t'))
            --stop;
        if (line < stop && line[0] != '#') {
            if ((stop - line) >= 5 && lower_char((unsigned char)line[0]) == 'm' &&
                lower_char((unsigned char)line[1]) == 'o' && lower_char((unsigned char)line[2]) == 'd' &&
                lower_char((unsigned char)line[3]) == 'e' && (line[4] == ' ' || line[4] == '\t')) {
                /* The hook reads MODE itself. */
            } else {
            comma1 = memchr(line, ',', (size_t)(stop - line));
            if (comma1) {
                copy_token(line, comma1, type, (int)sizeof(type));
                if (equals_fold(type, "MATCH")) {
                    const char *extra = memchr(comma1 + 1, ',', (size_t)(stop - (comma1 + 1)));
                    copy_token(skip_space(comma1 + 1), extra ? extra : stop, policy, (int)sizeof(policy));
                    return action_for(policy, groups, group_count);
                }
                comma2 = memchr(comma1 + 1, ',', (size_t)(stop - (comma1 + 1)));
                if (comma2) {
                    const char *extra;
                    copy_token(skip_space(comma1 + 1), comma2, value, (int)sizeof(value));
                    extra = memchr(comma2 + 1, ',', (size_t)(stop - (comma2 + 1)));
                    copy_token(skip_space(comma2 + 1), extra ? extra : stop, policy, (int)sizeof(policy));
                    if (equals_fold(type, "DOMAIN"))
                        matched = host_equals(host, value, 0);
                    else if (equals_fold(type, "DOMAIN-SUFFIX"))
                        matched = host_equals(host, value, 1);
                    else if (equals_fold(type, "DOMAIN-KEYWORD"))
                        matched = host_contains(host, value);
                    else if (equals_fold(type, "IP-CIDR") && ip && ip_len == 4)
                        matched = cidr_match(ip, value);
                    if (matched)
                        return action_for(policy, groups, group_count);
                }
            }
            }
        }
        if (*end == 0)
            break;
        cursor = end + 1;
    }
    return 0;
}
