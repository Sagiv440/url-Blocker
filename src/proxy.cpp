#include "proxy.hpp"
#include "dns.hpp"

#include <cstring>

#ifdef __linux__
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#elif _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>

#endif

#ifdef _WIN32
static inline bool sock_invalid(socket_t s) { return s == INVALID_SOCKET; }
#else
static inline bool sock_invalid(socket_t s) { return s < 0; }
#endif

static void close_socket(socket_t s)
{
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

bool DnsProxy::open()
{
#ifdef _WIN32
    // Dual-stack: one socket for both 127.0.0.1 and ::1.
    return listen_on(in6addr_any);
#else
    // iptables redirects queries to 127.0.0.1 or ::1. Bind those exact addresses:
    // replies from a wildcard socket can leave from another local address, which
    // the NAT doesn't recognise, so the program that asked never gets an answer.
    // (It also keeps other machines from using us as their DNS server.)
    struct in6_addr v4_loopback{}; // ::ffff:127.0.0.1
    v4_loopback.s6_addr[10] = 0xFF;
    v4_loopback.s6_addr[11] = 0xFF;
    v4_loopback.s6_addr[12] = 127;
    v4_loopback.s6_addr[15] = 1;
    if (!listen_on(v4_loopback))
        return false;
    listen_on(in6addr_loopback); // optional: IPv6 may be turned off
    return true;
#endif
}

// IPv4 addresses are given in IPv4-mapped form (::ffff:a.b.c.d).
bool DnsProxy::listen_on(const struct in6_addr &address)
{
    const socket_t sock = socket(AF_INET6, SOCK_DGRAM, 0);
    if (sock_invalid(sock))
        return false;

#ifdef __linux__
    // Mark our sockets so our own forwarded DNS queries are NOT intercepted
    // again by the iptables REDIRECT rule (mark=42 → ACCEPT).
    const int mark = 42;
    setsockopt(sock, SOL_SOCKET, SO_MARK, &mark, sizeof(mark));
#endif

    const int on = 1;
    const int v6only_off = 0;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&on), sizeof(on));
    setsockopt(sock, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char *>(&v6only_off), sizeof(v6only_off));

    struct sockaddr_in6 addr{};
    addr.sin6_family = AF_INET6;
    addr.sin6_addr = address;
    addr.sin6_port = htons(port_);

    if (bind(sock, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0)
    {
        close_socket(sock);
        return false;
    }

    socks_.push_back(sock);
    return true;
}

void DnsProxy::run()
{
    // (upstream parsing happens per-packet in handle() to keep run() minimal)

    uint8_t buf[4096];

    while (running_)
    {
        fd_set fds;
        FD_ZERO(&fds);
        socket_t max_sock = 0;
        for (const socket_t sock : socks_)
        {
            FD_SET(sock, &fds);
            if (sock > max_sock)
                max_sock = sock;
        }
        timeval tv{0, 100'000}; // 100 ms poll interval

        // The first argument is ignored on Windows
        if (select(static_cast<int>(max_sock) + 1, &fds, nullptr, nullptr, &tv) <= 0)
            continue;

        for (const socket_t sock : socks_)
        {
            if (!FD_ISSET(sock, &fds))
                continue;

            struct sockaddr_in6 client{};
            socklen_t cl_len = sizeof(client);
            const auto n = recvfrom(sock, (char *)buf, sizeof(buf), 0, reinterpret_cast<sockaddr *>(&client), &cl_len);
            if (n <= 0)
                continue;

            handle(sock, buf, static_cast<size_t>(n), client);
            // Note: handle() is called synchronously. For a single workstation
            // the query rate is low enough that this is fine. Each forward() call
            // has a 3-second timeout so worst case latency is bounded.
        }
    }

    for (const socket_t sock : socks_)
        close_socket(sock);
    socks_.clear();
}

// IPv4 traffic on a dual-stack socket arrives as an IPv4-mapped IPv6 address
// (::ffff:a.b.c.d). Detect it and print the plain IPv4 form for readability.
static std::string format_client_ip(const struct sockaddr_in6 &client)
{
    static const uint8_t v4_mapped_prefix[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
    char buf[INET6_ADDRSTRLEN] = "?";
    if (memcmp(client.sin6_addr.s6_addr, v4_mapped_prefix, sizeof(v4_mapped_prefix)) == 0)
    {
        struct in_addr v4addr{};
        memcpy(&v4addr, client.sin6_addr.s6_addr + 12, 4);
        inet_ntop(AF_INET, &v4addr, buf, sizeof(buf));
    }
    else
    {
        inet_ntop(AF_INET6, &client.sin6_addr, buf, sizeof(buf));
    }
    return buf;
}

void DnsProxy::handle(socket_t sock, const uint8_t *data, size_t len,
                      struct sockaddr_in6 &client)
{
    const std::string client_ip = format_client_ip(client);

    // Parse upstream once (already done in run(), but reuse here via members)
    std::string up_host = upstream_;
    uint16_t up_port = 53;
    const auto colon = upstream_.rfind(':');
    if (colon != std::string::npos)
    {
        up_host = upstream_.substr(0, colon);
        try
        {
            up_port = static_cast<uint16_t>(std::stoi(upstream_.substr(colon + 1)));
        }
        catch (...)
        {
        }
    }

    const auto query = dns_parse_query(data, len);
    if (!query)
    {
        // Forward even unparseable packets (e.g. DNS over TCP-style length-prefixed)
        uint8_t resp[4096];
        size_t rlen = sizeof(resp);
        if (forward(data, len, resp, rlen, up_host, up_port))
            sendto(sock, (char *)resp, rlen, 0, reinterpret_cast<sockaddr *>(&client), sizeof(client));
        return;
    }

    const bool blocked = blocklist_->is_blocked(query->domain);
    stats_->record(query->domain, dns_qtype_str(query->qtype), blocked, client_ip);

    if (blocked)
    {
        const auto nxd = dns_make_nxdomain(data, len);
        sendto(sock, (char *)nxd.data(), nxd.size(), 0,
               reinterpret_cast<sockaddr *>(&client), sizeof(client));
    }
    else
    {
        uint8_t resp[4096];
        size_t rlen = sizeof(resp);
        if (forward(data, len, resp, rlen, up_host, up_port))
            sendto(sock, (char *)resp, rlen, 0, reinterpret_cast<sockaddr *>(&client), sizeof(client));
    }
}

bool DnsProxy::forward(const uint8_t *query, size_t qlen,
                       uint8_t *resp, size_t &rlen,
                       const std::string &host, uint16_t up_port)
{
    // Resolve upstream address
    struct sockaddr_in up{};
    up.sin_family = AF_INET;
    up.sin_port = htons(up_port);

    if (inet_pton(AF_INET, host.c_str(), &up.sin_addr) != 1)
    {
        struct addrinfo hints{}, *ai;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        if (getaddrinfo(host.c_str(), nullptr, &hints, &ai) != 0)
            return false;
        up.sin_addr = reinterpret_cast<sockaddr_in *>(ai->ai_addr)->sin_addr;
        freeaddrinfo(ai);
    }

    const socket_t fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock_invalid(fd))
        return false;
#ifdef __linux__
    // Mark so iptables ACCEPT rule lets this through without redirect
    const int mark = 42;
    setsockopt(fd, SOL_SOCKET, SO_MARK, &mark, sizeof(mark));
#endif

// 3-second receive timeout
#ifdef __linux__
    timeval tv{3, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#elif _WIN32
    DWORD tv = 3000; // milliseconds;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (char *)&tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (char *)&tv, sizeof(tv));
#endif

    bool ok = false;
    if (sendto(fd, (char *)query, qlen, 0, reinterpret_cast<sockaddr *>(&up), sizeof(up)) > 0)
    {
#ifdef __linux__
        ssize_t n;
#else
        int n;
#endif
        n = recv(fd, (char *)resp, rlen, 0);
        if (n > 0)
        {
            rlen = static_cast<size_t>(n);
            ok = true;
        }
    }

#ifdef __linux__
    close(fd);
#else
    closesocket(fd);
#endif
    return ok;
}
