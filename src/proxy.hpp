#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "blocklist.hpp"
#include "stats.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
#else
#include <netinet/in.h>
using socket_t = int;
#endif

class DnsProxy {
public:
    DnsProxy(uint16_t port, std::string upstream,
             std::shared_ptr<Blocklist> bl, std::shared_ptr<Stats> st)
        : port_(port), upstream_(std::move(upstream)),
          blocklist_(std::move(bl)), stats_(std::move(st)) {}

    // Binds the listening socket(s). Call before redirecting DNS traffic, so a
    // failure never leaves the system pointed at a proxy that isn't there.
    bool open();

    // Blocking: runs the UDP proxy loop until stop() is called. Needs open().
    void run();
    void stop() { running_ = false; }

    // Changes the DNS server that lookups are forwarded to; safe while running.
    void set_upstream(const std::string& upstream) {
        std::lock_guard lock(upstream_mutex_);
        upstream_ = upstream;
    }

private:
    uint16_t port_;
    std::mutex  upstream_mutex_;
    std::string upstream_;
    std::shared_ptr<Blocklist> blocklist_;
    std::shared_ptr<Stats>     stats_;
    std::atomic<bool> running_{true};
    std::vector<socket_t> socks_;

    bool listen_on(const struct in6_addr& address);

    void handle(socket_t sock, const uint8_t* buf, size_t len,
                struct sockaddr_in6& client_addr);

    bool forward(const uint8_t* query, size_t qlen,
                 uint8_t* resp, size_t& rlen,
                 const std::string& host, uint16_t up_port);
};
