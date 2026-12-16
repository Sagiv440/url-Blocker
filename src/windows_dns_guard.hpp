#pragma once
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <cstdlib>
#include <memory>
#include <set>
#include <string>
#include <vector>

// RAII guard: points active network adapters' DNS at the local proxy and
// restores them to DHCP on destruction. Adapters come and go (boot, sleep,
// Wi-Fi roaming, docking), so refresh() must be called periodically: an adapter
// that connects after startup would otherwise keep using its DHCP-provided DNS
// and bypass the proxy entirely.
// The proxy must listen on port 53 so Windows DNS queries reach it directly.
class WinDnsGuard {
public:
    WinDnsGuard() = default;
    ~WinDnsGuard() { cleanup(); }

    WinDnsGuard(const WinDnsGuard&) = delete;
    WinDnsGuard& operator=(const WinDnsGuard&) = delete;

    // Succeeds even with no adapter up yet (normal for a service at boot);
    // refresh() picks adapters up as they connect.
    bool setup(uint16_t /*port*/) {
        active_ = true;
        refresh();
        return true;
    }

    // Redirects any connected adapter that has a DNS server other than the
    // proxy. Cheap when nothing changed: netsh only runs if a fix is needed.
    void refresh() {
        if (!active_) return;
        bool changed = false;
        for (const auto& a : get_adapters()) {
            if (a.v4_redirected || a.v4_bypass) v4_touched_.insert(a.name);
            if (a.v6_redirected || a.v6_bypass) v6_touched_.insert(a.name);
            // validate=no: the proxy may not be listening yet during setup().
            if (a.v4_bypass)
                changed |= netsh("interface ipv4 set dnsservers name=\"" + a.name +
                                 "\" source=static address=127.0.0.1 validate=no");
            // Windows prefers IPv6 DNS servers when present (often learned via
            // Router Advertisement), so they must point at the proxy too. It
            // listens dual-stack, so both land on the same socket.
            if (a.v6_bypass)
                changed |= netsh("interface ipv6 set dnsservers name=\"" + a.name +
                                 "\" source=static address=::1 validate=no");
        }
        // Drop answers cached from the previous, unfiltered DNS server.
        if (changed) std::system("ipconfig /flushdns >nul 2>&1");
    }

    void cleanup() {
        if (!active_) return;
        active_ = false;
        for (const auto& name : v4_touched_)
            netsh("interface ipv4 set dnsservers name=\"" + name + "\" source=dhcp");
        for (const auto& name : v6_touched_)
            netsh("interface ipv6 set dnsservers name=\"" + name + "\" source=dhcp");
    }

private:
    struct Adapter {
        std::string name;
        bool v4_redirected = false; // has 127.0.0.1 (possibly from a crashed run)
        bool v4_bypass     = false; // has some other IPv4 DNS server
        bool v6_redirected = false;
        bool v6_bypass     = false;
    };

    bool active_ = false;
    std::set<std::string> v4_touched_;
    std::set<std::string> v6_touched_;

    static bool netsh(const std::string& args) {
        return std::system(("netsh " + args + " >nul 2>&1").c_str()) == 0;
    }

    static void classify_dns(const SOCKADDR* sa, Adapter& out) {
        if (sa->sa_family == AF_INET) {
            const auto& ip = reinterpret_cast<const sockaddr_in*>(sa)->sin_addr;
            if (ip.s_addr == htonl(INADDR_LOOPBACK)) out.v4_redirected = true;
            else out.v4_bypass = true;
        } else if (sa->sa_family == AF_INET6) {
            const auto& ip = reinterpret_cast<const sockaddr_in6*>(sa)->sin6_addr;
            // fec0::/10 entries are placeholders Windows reports when an adapter
            // has no IPv6 DNS server configured.
            if (IN6_IS_ADDR_SITELOCAL(&ip)) return;
            if (IN6_IS_ADDR_LOOPBACK(&ip)) out.v6_redirected = true;
            else out.v6_bypass = true;
        }
    }

    static std::vector<Adapter> get_adapters() {
        std::vector<Adapter> result;
        const ULONG flags = GAA_FLAG_SKIP_UNICAST | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST;
        ULONG bufLen = 15000;
        std::unique_ptr<uint8_t[]> buf;
        IP_ADAPTER_ADDRESSES* addrs = nullptr;
        ULONG rc = ERROR_BUFFER_OVERFLOW;
        // The required size can grow between calls, so retry a few times.
        for (int i = 0; i < 3 && rc == ERROR_BUFFER_OVERFLOW; i++) {
            buf = std::make_unique<uint8_t[]>(bufLen);
            addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.get());
            rc = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, addrs, &bufLen);
        }
        if (rc != NO_ERROR) return result;

        for (auto* a = addrs; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp) continue;
            if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            char name[256]{};
            WideCharToMultiByte(CP_ACP, 0, a->FriendlyName, -1, name, sizeof(name), nullptr, nullptr);
            Adapter info;
            info.name = name;
            for (auto* d = a->FirstDnsServerAddress; d; d = d->Next)
                classify_dns(d->Address.lpSockaddr, info);
            result.push_back(std::move(info));
        }
        return result;
    }
};
#endif // _WIN32
