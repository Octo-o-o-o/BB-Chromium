#include "anytls.h"
#include "crypto.h"
#include "rules.h"
#include "tls13.h"
#include "netcheck.h"
#include "shadowsocks.h"
#include "socks5.h"
#include "subscription.h"

#include <cstring>
#include <iostream>
#include <string>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

namespace {

int g_failed = 0;

void expect(bool ok, const char* name) {
    if (ok)
        return;
    std::cerr << "FAIL " << name << "\n";
    ++g_failed;
}

std::string b64(const std::string& input) {
    static const char* alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int value = 0;
    int bits = -6;
    for (size_t i = 0; i < input.size(); ++i) {
        value = (value << 8) + static_cast<unsigned char>(input[i]);
        bits += 8;
        while (bits >= 0) {
            out.push_back(alphabet[(value >> bits) & 63]);
            bits -= 6;
        }
    }
    if (bits > -6)
        out.push_back(alphabet[((value << 8) >> (bits + 8)) & 63]);
    while (out.size() % 4)
        out.push_back('=');
    return out;
}

const char* kBlock =
    "proxies:\n"
    "  - name: alpha\n"
    "    type: ss\n"
    "    server: example.com\n"
    "    port: 443\n"
    "    cipher: aes-256-gcm\n"
    "    password: abc#def\n"
    "  - name: numeric\n"
    "    type: SS\n"
    "    server: 10.0.0.1\n"
    "    port: \"8443\"\n"
    "    cipher: AES-128-GCM\n"
    "    password: 123456\n"
    "  - name: other\n"
    "    type: vmess\n"
    "    server: v.example\n"
    "    port: 100\n"
    "  - name: plugged\n"
    "    type: ss\n"
    "    server: p.example\n"
    "    port: 1\n"
    "    cipher: chacha20-ietf-poly1305\n"
    "    password: secret\n"
    "    plugin: obfs\n"
    "proxy-groups:\n"
    "  - name: Proxy\n"
    "    type: select\n"
    "    proxies:\n"
    "      - plugged\n"
    "      - DIRECT\n"
    "      - alpha\n"
    "      - numeric\n"
    "      - other\n"
    "rules:\n"
    "  - <<: *anchor\n";

void testBlock() {
    Subscription sub;
    YamlError error;
    expect(interpretSubscription(kBlock, &sub, &error), "block parses");
    expect(error.message.find("UNIQUEPASSWORD") == std::string::npos, "no secret in ok path");
    expect(sub.nodes.size() == 4, "select order drops DIRECT");
    if (sub.nodes.size() == 4) {
        expect(sub.nodes[0].name == "plugged" && !sub.nodes[0].supported, "plugin first");
        expect(sub.nodes[0].reason == "proxy_reason_plugin", "plugin reason");
        expect(sub.nodes[1].name == "alpha" && sub.nodes[1].supported, "alpha supported");
        expect(sub.nodes[1].password == "abc#def", "hash password kept");
        expect(sub.nodes[1].cipher == "aes-256-gcm", "cipher canonical");
        expect(sub.nodes[2].name == "numeric" && sub.nodes[2].password == "123456", "numeric password");
        expect(sub.nodes[2].port == 8443 && sub.nodes[2].cipher == "aes-128-gcm", "quoted port");
        expect(sub.nodes[3].name == "other" && sub.nodes[3].reason == "proxy_reason_protocol", "vmess reason");
    }
}

void testFallbackGroup() {
    const char* text =
        "proxies:\n"
        "  - {name: only, type: ss, server: h, port: 443, cipher: aes-256-gcm, password: secret}\n"
        "proxy-groups:\n"
        "  - {name: Auto, type: select, proxies: [DIRECT, REJECT, Missing]}\n";
    Subscription sub;
    YamlError error;
    expect(interpretSubscription(text, &sub, &error), "fallback parses");
    expect(sub.nodes.size() == 1 && sub.nodes[0].name == "only" && sub.nodes[0].supported, "fallback to all");
}

void testAnchorDoesNotLeak() {
    const char* text =
        "proxies:\n"
        "  - name: &bad UNIQUEPASSWORD\n"
        "    type: ss\n"
        "    server: h\n"
        "    port: 1\n"
        "    cipher: aes-256-gcm\n"
        "    password: UNIQUEPASSWORD\n";
    Subscription sub;
    YamlError error;
    expect(!interpretSubscription(text, &sub, &error), "anchor rejected");
    expect(error.message.find("proxy_err_yaml_anchor") != std::string::npos, "anchor category");
    expect(error.message.find("UNIQUEPASSWORD") == std::string::npos, "anchor hides source");
}

void testBase64() {
    const char* yaml =
        "proxies:\n"
        "  - name: b64\n"
        "    type: ss\n"
        "    server: h\n"
        "    port: 443\n"
        "    cipher: chacha20-ietf-poly1305\n"
        "    password: secret\n";
    std::string encoded = b64(yaml);
    for (size_t i = 0; i < encoded.size(); ++i) {
        if (encoded[i] == '+')
            encoded[i] = '-';
        else if (encoded[i] == '/')
            encoded[i] = '_';
    }
    encoded.insert(8, "\n");
    Subscription sub;
    YamlError error;
    expect(interpretSubscription(encoded, &sub, &error), "base64 parses");
    expect(sub.nodes.size() == 1 && sub.nodes[0].supported && sub.nodes[0].password == "secret", "base64 node");
}

void testShareList() {
    std::string encoded = b64("ss://example\n");
    Subscription sub;
    YamlError error;
    expect(!interpretSubscription(encoded, &sub, &error), "share list rejected");
    expect(error.message.find("ss://") == std::string::npos, "share list hides link");
    expect(error.message.find("proxy_err_share_list") != std::string::npos, "share list category");
}

void testCommentAndStarPassword() {
    const char* text =
        "# comment\n"
        "proxies:\n"
        "  - name: commented # not the name\n"
        "    type: ss\n"
        "    server: h\n"
        "    port: 443\n"
        "    cipher: aes-256-gcm\n"
        "    password: abc*def\n";
    Subscription sub;
    YamlError error;
    expect(interpretSubscription(text, &sub, &error), "comment parses");
    expect(sub.nodes.size() == 1, "one commented node");
    if (sub.nodes.size() == 1) {
        expect(sub.nodes[0].name == "commented", "inline comment removed");
        expect(sub.nodes[0].password == "abc*def", "star stays in password");
    }
}

int hexNibble(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

std::string unhex(const char* text) {
    std::string out;
    for (int i = 0; text[i] && text[i + 1]; i += 2) {
        int hi = hexNibble(text[i]);
        int lo = hexNibble(text[i + 1]);
        if (hi < 0 || lo < 0)
            continue;
        out.push_back(static_cast<char>((hi << 4) | lo));
    }
    return out;
}

bool sameBytes(const unsigned char* data, int len, const char* hex) {
    std::string expect = unhex(hex);
    if (static_cast<int>(expect.size()) != len)
        return false;
    for (int i = 0; i < len; ++i) {
        if (data[i] != static_cast<unsigned char>(expect[i]))
            return false;
    }
    return true;
}

void testCrypto() {
    unsigned char key[32];
    expect(deriveKey("password", 8, 16, key), "derive 128");
    expect(sameBytes(key, 16, "5f4dcc3b5aa765d61d8327deb882cf99"), "md5 password");
    expect(deriveKey("password", 8, 32, key), "derive 256");
    expect(sameBytes(key, 32, "5f4dcc3b5aa765d61d8327deb882cf992b95990a9151374abd8ff8c5a7a0fe08"), "evp 256");

    std::string ikm = unhex("0b0b0b0b0b0b0b0b0b0b0b");
    std::string salt = unhex("000102030405060708090a0b0c");
    std::string info = unhex("f0f1f2f3f4f5f6f7f8f9");
    unsigned char okm[42];
    expect(hkdfSha1(reinterpret_cast<const unsigned char*>(ikm.data()), static_cast<int>(ikm.size()),
                    reinterpret_cast<const unsigned char*>(salt.data()), static_cast<int>(salt.size()),
                    reinterpret_cast<const unsigned char*>(info.data()), static_cast<int>(info.size()),
                    okm, 42), "hkdf");
    expect(sameBytes(okm, 20, "9b6c18c432a7bf8f0e71c8eb88f4b30baa2ba243") == false, "okm is not the prk");
    expect(sameBytes(okm, 42, "085a01ea1b10f36933068b56efa5ad81a4f14b822f5b091568a9cdd4f155fda2c22e422478d305f3f896"),
           "hkdf a.4");
    unsigned char dig[32];
    expect(sha256(reinterpret_cast<const unsigned char*>("abc"), 3, dig), "sha256 runs");
    expect(sameBytes(dig, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "sha256 abc");
    std::string scalar = unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    unsigned char pub[32];
    expect(scalar.size() == 32 && x25519Base(pub, reinterpret_cast<const unsigned char*>(scalar.data())), "x25519 runs");
    expect(sameBytes(pub, 32, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a"), "x25519 base");

    unsigned char zkey[16];
    unsigned char znonce[12];
    std::memset(zkey, 0, 16);
    std::memset(znonce, 0, 12);
    unsigned char gout[32];
    int glen = 0;
    expect(aeadEncrypt("aes-128-gcm", zkey, znonce, 0, 0, 0, 0, gout, &glen), "gcm encrypt empty");
    expect(glen == 16 && sameBytes(gout, 16, "58e2fccefa7e3061367f1d57a4e7455a"), "gcm nist empty tag");

    std::string ckey = unhex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
    std::string cnonce = unhex("070000004041424344454647");
    std::string aad = unhex("50515253c0c1c2c3c4c5c6c7");
    const char* plain =
        "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
    unsigned char cout[160];
    int clen = 0;
    expect(aeadEncrypt("chacha20-ietf-poly1305",
                       reinterpret_cast<const unsigned char*>(ckey.data()),
                       reinterpret_cast<const unsigned char*>(cnonce.data()),
                       reinterpret_cast<const unsigned char*>(aad.data()), static_cast<int>(aad.size()),
                       reinterpret_cast<const unsigned char*>(plain), static_cast<int>(std::strlen(plain)),
                       cout, &clen), "chacha encrypt");
    expect(sameBytes(cout, clen,
                     "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6"
                     "3dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b36"
                     "92ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc"
                     "3ff4def08e4b7a9de576d26586cec64b61161ae10b594f09e26a7e902ecbd0600691"),
           "chacha rfc vector");
}

void testWire() {
    std::string addr;
    expect(ssEncodeAddress(3, "example.com", 443, &addr), "encode address");
    expect(addr.size() == 15 &&
               static_cast<unsigned char>(addr[0]) == 3 &&
               static_cast<unsigned char>(addr[1]) == 11 &&
               addr.substr(2, 11) == "example.com" &&
               static_cast<unsigned char>(addr[13]) == 1 &&
               static_cast<unsigned char>(addr[14]) == 0xbb,
           "example.com:443 bytes");

    unsigned char master[32];
    expect(deriveKey("password", 8, 32, master), "ss master");
    unsigned char salt[32];
    for (int i = 0; i < 32; ++i)
        salt[i] = static_cast<unsigned char>(i + 1);
    SsStream send;
    expect(ssDeriveSubkey("aes-256-gcm", master, 32, salt, &send), "subkey");
    std::string sealed;
    expect(ssSeal(&send, reinterpret_cast<const unsigned char*>(addr.data()), static_cast<int>(addr.size()), &sealed),
           "seal address");
    std::string ping("ping");
    expect(ssSeal(&send, reinterpret_cast<const unsigned char*>(ping.data()), 4, &sealed), "seal ping");
    SsStream recv;
    expect(ssDeriveSubkey("aes-256-gcm", master, 32, salt, &recv), "recv subkey");
    std::string plain;
    int used = ssOpen(&recv, reinterpret_cast<const unsigned char*>(sealed.data()), static_cast<int>(sealed.size()), &plain);
    expect(used == static_cast<int>(sealed.size()) && plain == addr + "ping", "ss roundtrip split");
    sealed[sealed.size() / 2] = static_cast<char>(sealed[sealed.size() / 2] ^ 0x01);
    SsStream bad;
    ssDeriveSubkey("aes-256-gcm", master, 32, salt, &bad);
    std::string junk;
    expect(ssOpen(&bad, reinterpret_cast<const unsigned char*>(sealed.data()), static_cast<int>(sealed.size()), &junk) < 0,
           "tamper fails");

    SocksReader socks;
    const unsigned char greet[] = {5, 1, 0, 5, 1, 0, 3, 11,
                                   'e', 'x', 'a', 'm', 'p', 'l', 'e', '.', 'c', 'o', 'm', 1, 0xbb};
    expect(socksPush(&socks, greet, static_cast<int>(sizeof(greet))) && socks.phase == 2, "socks combined");
    expect(socks.reply == std::string("\x05\x00", 2), "method reply");
    expect(socks.host == "example.com" && socks.port == 443, "socks target");
    std::string okReply;
    socksSuccessReply(&okReply);
    expect(okReply.size() == 10 && static_cast<unsigned char>(okReply[0]) == 5 &&
               static_cast<unsigned char>(okReply[1]) == 0 && static_cast<unsigned char>(okReply[3]) == 1,
           "socks success shape");

    expect(hostForbidden("127.0.0.1") && hostForbidden("::1") && hostForbidden("localhost.") &&
               hostForbidden("::ffff:127.0.0.1") && !hostForbidden("example.com"),
           "forbidden hosts");
    const char* runtime =
        "{\"listen\":\"127.0.0.1\",\"port\":17890,\"node\":{\"server\":\"example.com\",\"port\":443,"
        "\"cipher\":\"aes-256-gcm\",\"password\":\"UNIQUEPASSWORD\"}}";
    RuntimeNode node;
    std::string error;
    expect(parseRuntimeJson(runtime, &node, &error) && node.password == "UNIQUEPASSWORD" && node.port == 443,
           "runtime json");
    expect(!parseRuntimeJson("{\"listen\":\"0.0.0.0\",\"port\":17890,\"node\":{\"server\":\"h\",\"port\":1,\"cipher\":\"aes-256-gcm\",\"password\":\"x\"}}",
                             &node, &error),
           "reject public listen");
    expect(runtimePathAllowed("/accounts/1000/appdata/x/bbchromium/proxy-runtime.json"), "abs path");
    expect(!runtimePathAllowed("proxy-runtime.json") && !runtimePathAllowed("/tmp/../proxy-runtime.json"),
           "reject relative");
    ProxyNode secret;
    secret.name = "n";
    secret.type = "ss";
    secret.server = "h";
    secret.password = "UNIQUEPASSWORD";
    secret.port = 1;
    secret.supported = true;
    PublicNode pub;
    publishNode(secret, true, &pub);
    expect(pub.selected && pub.name == "n" && pub.server == "h" && pub.reason.empty(), "public fields");
    std::string dumped = pub.name + pub.type + pub.server + pub.reason;
    expect(dumped.find("UNIQUEPASSWORD") == std::string::npos, "public dump has no password");
}

void testAnytls() {
    PaddingScheme scheme;
    expect(paddingDefault(&scheme), "default padding");
    expect(scheme.md5hex == "75cff2ad89aadf5e257059ee571ebe11", "padding md5");
    expect(anytlsInitialPadding(scheme) == 30, "padding0");
    std::string auth;
    expect(anytlsAuth("password", 30, &auth) && auth.size() == 64, "auth size");
    expect(static_cast<unsigned char>(auth[32]) == 0 && static_cast<unsigned char>(auth[33]) == 30, "auth length");
    PaddingScheme fixed;
    expect(paddingParse("stop=2\n1=20-20", &fixed), "fixed scheme");
    std::vector<std::string> writes;
    anytlsChunk(fixed, 1, std::string(1, 'A'), 0, 0, &writes);
    expect(writes.size() == 1 && writes[0].size() == 20 && writes[0][0] == 'A', "chunk pads");
    expect(static_cast<unsigned char>(writes[0][1]) == kAnyWaste, "chunk waste");
    const char* text =
        "proxies:\n"
        "  - {name: hk, type: anytls, server: example.com, port: 443, password: secret, sni: cdn.example, "
        "skip-cert-verify: true, alpn: [h2]}\n"
        "  - {name: locked, type: anytls, server: example.com, port: 443, password: secret}\n"
        "  - {name: ws, type: anytls, server: example.com, port: 443, password: secret, skip-cert-verify: true, network: ws}\n"
        "proxy-groups:\n"
        "  - name: Proxies\n"
        "    type: select\n"
        "    proxies:\n"
        "      - hk\n"
        "      - locked\n"
        "      - ws\n"
        "  - name: Direct\n"
        "    type: select\n"
        "    proxies:\n"
        "      - DIRECT\n"
        "      - Proxies\n"
        "rules:\n"
        "  - DOMAIN-SUFFIX,ping0.cc,Direct\n"
        "  - MATCH,Proxies\n";
    Subscription sub;
    YamlError error;
    expect(interpretSubscription(text, &sub, &error), "anytls yaml");
    expect(sub.nodes.size() == 3 && !sub.nodes[2].supported && sub.nodes[0].supported && sub.nodes[0].type == "anytls", "anytls selectable");
    expect(sub.nodes[0].sni == "cdn.example" && sub.nodes[0].alpn == "h2" && sub.nodes[0].insecure, "anytls fields");
    expect(!sub.nodes[1].supported && sub.nodes[1].reason == "proxy_reason_cert", "verify required");
    expect(sub.rules.size() >= 4 && sub.rules[0].find("GROUP ") == 0, "group preface");
    std::string joined;
    for (size_t i = 0; i < sub.rules.size(); ++i) {
        joined.append(sub.rules[i]);
        joined.push_back('\n');
    }
    expect(joined.find("secret") == std::string::npos, "rules hide password");
    unsigned char ip[4] = {1, 1, 1, 1};
    expect(rule_decide("rule", "www.ping0.cc", ip, 4, joined.c_str()) == 0, "direct group");
    expect(rule_decide("rule", "example.com", ip, 4, joined.c_str()) == 1, "final proxies");
    expect(rule_decide("direct", "example.com", ip, 4, joined.c_str()) == 0, "mode direct still wins");
    const char* runtime =
        "{\"listen\":\"127.0.0.1\",\"port\":17890,\"node\":{\"type\":\"anytls\",\"server\":\"example.com\","
        "\"port\":443,\"password\":\"secret\",\"sni\":\"cdn.example\",\"alpn\":\"h2\",\"skipVerify\":true}}";
    RuntimeNode node;
    std::string runtimeError;
    expect(parseRuntimeJson(runtime, &node, &runtimeError) && node.type == "anytls" && node.insecure &&
               node.sni == "cdn.example" && node.alpn == "h2",
           "anytls runtime");
    expect(!parseRuntimeJson(
               "{\"listen\":\"127.0.0.1\",\"port\":17890,\"node\":{\"type\":\"anytls\",\"server\":\"example.com\","
               "\"port\":443,\"password\":\"secret\",\"skipVerify\":false}}",
               &node, &runtimeError),
           "reject verified anytls");
}

void testRules() {
    const char *body =
        "proxies:\n"
        "  - {name: a, type: ss, server: h, port: 1, cipher: aes-256-gcm, password: secret}\n"
        "  - {name: b, type: ss, server: h, port: 2, cipher: aes-256-gcm, password: secret}\n"
        "rules:\n"
        "  - DOMAIN-SUFFIX,google.com,Proxy\n"
        "  - IP-CIDR,10.0.0.0/8,DIRECT\n"
        "  - MATCH,DIRECT\n";
    Subscription sub;
    YamlError error;
    expect(interpretSubscription(body, &sub, &error), "rules parse");
    expect(sub.nodes.size() == 2, "two nodes stay selectable");
    expect(sub.rules.size() == 3 && sub.rules[0] == "DOMAIN-SUFFIX,google.com,Proxy", "rule text kept");
    unsigned char ten[4] = {10, 1, 2, 3};
    unsigned char eight[4] = {8, 8, 8, 8};
    const char *rules = "DOMAIN-SUFFIX,google.com,PROXY\nIP-CIDR,10.0.0.0/8,DIRECT,no-resolve\nMATCH,DIRECT\n";
    expect(rule_decide("global", "example.com", eight, 4, rules) == 1, "global proxies");
    expect(rule_decide("direct", "www.google.com", eight, 4, rules) == 0, "direct mode");
    expect(rule_decide("rule", "www.google.com", eight, 4, rules) == 1, "suffix matches");
    expect(rule_decide("rule", "example.com", ten, 4, rules) == 0, "cidr direct");
    expect(rule_decide("rule", "example.com", eight, 4, rules) == 0, "match direct");
    expect(rule_decide("rule", "cdn.google.com.evil", eight, 4, rules) == 0, "suffix needs a dot");
}

void testNoNodes() {
    Subscription sub;
    YamlError error;
    expect(!interpretSubscription("mixed-port: 7890\n", &sub, &error), "no proxies");
    expect(error.message == "proxy_err_no_nodes", "no proxies message");
}

void testDuplicate() {
    const char* text =
        "proxies:\n"
        "  - {name: same, type: ss, server: h, port: 1, cipher: aes-256-gcm, password: one}\n"
        "  - {name: same, type: ss, server: h, port: 2, cipher: aes-256-gcm, password: two}\n";
    Subscription sub;
    YamlError error;
    expect(!interpretSubscription(text, &sub, &error), "duplicate rejected");
    expect(error.message.find("proxy_err_dup_name") != std::string::npos, "duplicate category");
    expect(error.message.find("one") == std::string::npos && error.message.find("two") == std::string::npos,
           "duplicate hides passwords");
}

int tlsProbe(const char* spec) {
#ifndef _WIN32
    (void)spec;
    std::cerr << "FAIL tls probe is windows-only\n";
    return 1;
#else
    const char* colon = std::strrchr(spec, ':');
    if (!colon)
        return 1;
    std::string host(spec, colon - spec);
    int port = std::atoi(colon + 1);
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
        return 1;
    SOCKET fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<unsigned short>(port));
    inet_pton(AF_INET, host.c_str(), &addr.sin_addr);
    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        std::cerr << "FAIL tls connect\n";
        return 1;
    }
    unsigned char secret[96];
    for (int i = 0; i < 96; ++i)
        secret[i] = static_cast<unsigned char>(i * 17 + 3);
    TlsClient tls;
    if (!tls.start("localhost", "", secret)) {
        std::cerr << "FAIL tls start\n";
        return 1;
    }
    std::string pending = "ping";
    bool sent = false;
    for (int spin = 0; spin < 40; ++spin) {
        if (!tls.outgoing.empty()) {
            int n = send(fd, tls.outgoing.data(), static_cast<int>(tls.outgoing.size()), 0);
            if (n <= 0) {
                std::cerr << "FAIL tls send\n";
                return 1;
            }
            tls.outgoing.erase(0, n);
            continue;
        }
        if (tls.ready && !sent) {
            if (!tls.writeApp(reinterpret_cast<const unsigned char*>(pending.data()), static_cast<int>(pending.size()))) {
                std::cerr << "FAIL tls app write\n";
                return 1;
            }
            sent = true;
            continue;
        }
        if (tls.appIn.size() >= pending.size())
            break;
        if (tls.dead) {
            std::cerr << "FAIL tls dead\n";
            return 1;
        }
        char buf[8192];
        int n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            std::cerr << "FAIL tls recv\n";
            return 1;
        }
        if (!tls.intake(reinterpret_cast<unsigned char*>(buf), n)) {
            std::cerr << "FAIL tls intake\n";
            return 1;
        }
    }
    closesocket(fd);
    if (tls.appIn.size() < pending.size() || tls.appIn.compare(0, pending.size(), pending) != 0) {
        std::cerr << "FAIL tls echo\n";
        return 1;
    }
    std::cout << "tls-ok\n";
    return 0;
#endif
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::strncmp(argv[1], "--tls=", 6) == 0)
        return tlsProbe(argv[1] + 6);
    testBlock();
    testFallbackGroup();
    testAnchorDoesNotLeak();
    testBase64();
    testShareList();
    testCommentAndStarPassword();
    testCrypto();
    testWire();
    testAnytls();
    testRules();
    testNoNodes();
    testDuplicate();
    if (g_failed) {
        std::cerr << g_failed << " failed\n";
        return 1;
    }
    std::cout << "ok\n";
    return 0;
}
