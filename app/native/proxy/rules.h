#ifndef BB10_PROXY_RULES_H
#define BB10_PROXY_RULES_H

#ifdef __cplusplus
extern "C" {
#endif

/* 0 direct, 1 proxy, 2 reject */
int rule_decide(const char *mode, const char *host, const unsigned char *ip, int ip_len, const char *rules);

#ifdef __cplusplus
}
#endif

#endif
