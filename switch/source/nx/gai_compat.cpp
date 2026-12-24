// devkitPro's getaddrinfo (libnx resolver.c) passes AI_NUMERICHOST lookups to the
// sfdnsres service instead of rejecting names locally, so a hostname still resolves
// and reports success. FFmpeg's TLS layer uses getaddrinfo(host, NULL, AI_NUMERICHOST)
// only to detect IP literals; when that call wrongly succeeds for a hostname it sets
// numerichost=1 and skips mbedtls_ssl_set_hostname(), so the TLS ClientHello carries
// no SNI. Cloudflare-fronted hosts (PlavioHD, PenguPlay and their stream CDNs) then
// answer with a fatal TLS alert and mpv fails with "loading failed (code -13)".
// Wrap getaddrinfo (-Wl,--wrap=getaddrinfo) so AI_NUMERICHOST behaves as POSIX says.
#include <netdb.h>
#include <sys/socket.h>

#include <arpa/inet.h>

extern "C" int __real_getaddrinfo(const char* node,
                                  const char* service,
                                  const struct addrinfo* hints,
                                  struct addrinfo** res);

extern "C" int __wrap_getaddrinfo(const char* node,
                                  const char* service,
                                  const struct addrinfo* hints,
                                  struct addrinfo** res) {
    if (node && hints && (hints->ai_flags & AI_NUMERICHOST)) {
        const int family = hints->ai_family;
#ifdef AF_INET6
        if (family == AF_INET6) return __real_getaddrinfo(node, service, hints, res);
#endif
        if (family == AF_INET || family == AF_UNSPEC) {
            unsigned char addr[16];
            bool numeric = inet_pton(AF_INET, node, addr) == 1;
#ifdef AF_INET6
            if (!numeric) numeric = inet_pton(AF_INET6, node, addr) == 1;
#endif
            if (!numeric) return EAI_NONAME;
        }
    }
    return __real_getaddrinfo(node, service, hints, res);
}
