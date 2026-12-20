#include "blocklist.hpp"
#include "config.hpp"
#include "proxy.hpp"
#include "stats.hpp"
#include "tui.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <shlobj.h>
#include "windows_dns_guard.hpp"
#include "windows_service.hpp"
using TrafficGuard = WinDnsGuard;
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include "iptables.hpp"
using TrafficGuard = IptablesGuard;
#endif

#ifndef URLBLOCK_VERSION
#define URLBLOCK_VERSION "dev"
#endif

// ─── Global shutdown flag (set by signal handler) ───────────────────────────

static std::atomic<bool> g_running{true};
static std::atomic<bool> g_cleanup_done{false};

static void on_signal(int) { g_running = false; }

#ifdef _WIN32
// Console control events (window close, logoff, service/system shutdown) do
// NOT map to SIGINT the way Ctrl+C does, so without this handler those paths
// would skip DNS cleanup entirely and leave adapters pointed at 127.0.0.1.
// We block here until the main thread finishes restoring DNS, since Windows
// force-kills the process shortly after this callback returns.
static BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
    switch (ctrl_type) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
        case CTRL_CLOSE_EVENT:
        case CTRL_LOGOFF_EVENT:
        case CTRL_SHUTDOWN_EVENT:
            g_running = false;
            for (int waited_ms = 0; waited_ms < 4000 && !g_cleanup_done; waited_ms += 50)
                Sleep(50);
            return TRUE;
        default:
            return FALSE;
    }
}
#endif

// ─── UI layout constants ─────────────────────────────────────────────────────

// Rows reserved at the top and bottom; everything else is the query log.
static constexpr int TOP_ROWS    = 5;  // title + status + stats + sep + col-header
static constexpr int BOTTOM_ROWS = 12; // sep + top-table (10 rows) + controls

// ─── Helpers ─────────────────────────────────────────────────────────────────

static std::string trunc(const std::string& s, int max) {
    if (max <= 3) return s.substr(0, max);
    if (static_cast<int>(s.size()) > max)
        return s.substr(0, max - 3) + "...";
    return s;
}

static std::string fmt_count(uint64_t n) {
    // Insert thousands separators
    std::string s = std::to_string(n);
    int i = static_cast<int>(s.size()) - 3;
    while (i > 0) { s.insert(i, ","); i -= 3; }
    return s;
}

static std::string time_str(const std::chrono::system_clock::time_point& tp) {
    const std::time_t t = std::chrono::system_clock::to_time_t(tp);
    char buf[16];
    strftime(buf, sizeof(buf), "%H:%M:%S", localtime(&t));
    return buf;
}

// ─── TUI rendering ───────────────────────────────────────────────────────────

static void draw(Tui& tui, const StatsSnapshot& snap,
                 size_t blocklist_sz, const std::string& upstream,
                 uint16_t port, const std::string& blocklist_path) {
    int rows, cols;
    tui.get_size(rows, cols);

    tui.begin_frame();

    // ── Row 1: title bar ──────────────────────────────────────────────────
    {
        tui.move(1, 1);
        tui.emit(ansi::BOLD); tui.emit(ansi::REVERSE); tui.emit(ansi::BG_BLUE);
        const std::string title = " url-block  Network Monitor & DNS Firewall ";
        const int pad = (cols - static_cast<int>(title.size())) / 2;
        if (pad > 0) tui.emit(std::string(pad, ' '));
        tui.emit(title);
        tui.clear_eol();
        tui.emit(ansi::RESET);
    }

    // ── Row 2: status ────────────────────────────────────────────────────
    {
        tui.move(2, 1);
        tui.emit(ansi::DIM);
        tui.emitf(" Upstream: %s  Port: %u  Blocklist: %s (%zu domains)",
                  upstream.c_str(), port,
                  blocklist_path.c_str(), blocklist_sz);
        tui.clear_eol();
        tui.emit(ansi::RESET);
    }

    // ── Row 3: stats ─────────────────────────────────────────────────────
    {
        tui.move(3, 1);
        const double pct = snap.total > 0
            ? 100.0 * snap.blocked / snap.total : 0.0;
        tui.emit(ansi::BOLD); tui.emit(ansi::BYELLOW);
        tui.emitf(" Queries: %-10s", fmt_count(snap.total).c_str());
        tui.emit(ansi::RESET); tui.emit(ansi::BRED); tui.emit(ansi::BOLD);
        tui.emitf("Blocked: %-10s(%.1f%%)", fmt_count(snap.blocked).c_str(), pct);
        tui.emit(ansi::RESET); tui.emit(ansi::BCYAN); tui.emit(ansi::BOLD);
        tui.emitf("  Unique: %zu", snap.top_all.size());
        tui.clear_eol();
        tui.emit(ansi::RESET);
    }

    // ── Row 4: separator + column headers ────────────────────────────────
    {
        tui.hline(4, cols, '-', ansi::DIM);
        tui.move(4, 2);
        tui.emit(ansi::RESET); tui.emit(ansi::CYAN); tui.emit(ansi::BOLD);
        tui.emit(" Recent DNS Activity ");
        tui.emit(ansi::RESET);
    }
    {
        tui.move(5, 1);
        tui.emit(ansi::BOLD);
        tui.emitf(" %-10s %-6s %-*s %s",
                  "Time", "Type",
                  std::min(cols - 28, 48), "Domain",
                  "Action");
        tui.clear_eol();
        tui.emit(ansi::RESET);
    }

    // ── Query log rows ────────────────────────────────────────────────────
    {
        const int log_start = TOP_ROWS + 1;      // first log row (1-based)
        const int log_end   = rows - BOTTOM_ROWS; // last log row (inclusive)
        const int max_dom   = std::min(cols - 28, 48);

        int r = log_start;
        for (const auto& q : snap.recent) {
            if (r > log_end) break;

            tui.move(r, 1);
            if (q.blocked)
                tui.emit(ansi::BRED);
            else
                tui.emit(ansi::BGREEN);

            tui.emitf(" %-10s %-6s %-*s ",
                      time_str(q.time).c_str(),
                      q.qtype.c_str(),
                      max_dom, trunc(q.domain, max_dom).c_str());

            if (q.blocked) {
                tui.emit(ansi::BOLD);
                tui.emit("BLOCKED");
                tui.emit(ansi::RESET); tui.emit(ansi::BRED);
                tui.emitf("  (from %s)", q.client.c_str());
            } else {
                tui.emit(ansi::DIM);
                tui.emit("allow");
            }
            tui.clear_eol();
            tui.emit(ansi::RESET);
            r++;
        }
        // Blank out unused log rows
        for (; r <= log_end; r++) {
            tui.move(r, 1);
            tui.clear_eol();
        }
    }

    // ── Separator + top-table header ─────────────────────────────────────
    {
        const int sep_row = rows - BOTTOM_ROWS + 1;
        tui.hline(sep_row, cols, '-', ansi::DIM);
        tui.move(sep_row, 2);
        tui.emit(ansi::RESET); tui.emit(ansi::BOLD); tui.emit(ansi::YELLOW);
        tui.emit(" Top Queries ");
        tui.emit(ansi::RESET); tui.emit(ansi::DIM);

        // Divider in the middle
        tui.move(sep_row, cols / 2 + 1);
        tui.emit(ansi::RESET); tui.emit(ansi::BOLD); tui.emit(ansi::BRED);
        tui.emit(" Top Blocked ");
        tui.emit(ansi::RESET);
    }

    // ── Top-queries table (left) and top-blocked table (right) ───────────
    {
        const int table_start = rows - BOTTOM_ROWS + 2;
        const int table_end   = rows - 2; // leave room for controls row
        const int half        = cols / 2 - 1;
        const int max_dom     = std::max(10, half - 14);

        for (int i = 0; i < (table_end - table_start + 1); i++) {
            const int r = table_start + i;
            tui.move(r, 1);

            // Left: top all queries
            if (i < static_cast<int>(snap.top_all.size())) {
                tui.emit(ansi::BGREEN);
                tui.emitf(" %2d. %-*s %6llu",
                           i + 1, max_dom,
                           trunc(snap.top_all[i].first, max_dom).c_str(),
                           (unsigned long long)snap.top_all[i].second);
                tui.emit(ansi::RESET);
            } else {
                tui.emit(std::string(half, ' '));
            }

            // Right: top blocked queries
            tui.move(r, half + 2);
            if (i < static_cast<int>(snap.top_blocked.size())) {
                tui.emit(ansi::BRED);
                tui.emitf(" %2d. %-*s %6llu",
                           i + 1, max_dom,
                           trunc(snap.top_blocked[i].first, max_dom).c_str(),
                           (unsigned long long)snap.top_blocked[i].second);
                tui.emit(ansi::RESET);
            }
            tui.clear_eol();
        }
    }

    // ── Bottom separator + controls ───────────────────────────────────────
    {
        tui.hline(rows - 1, cols, '-', ansi::DIM);
        tui.move(rows, 1);
        tui.emit(ansi::RESET); tui.emit(ansi::BOLD);
        tui.emit(" [q] Quit");
        tui.emit(ansi::RESET);
        tui.emit("  [c] Clear stats");
        tui.emit("  [r] Reload blocklist");
        tui.clear_eol();
    }

    tui.end_frame();
}

// ─── Entry point ─────────────────────────────────────────────────────────────

static void print_usage(const char* prog) {
#ifdef _WIN32
    const char* default_port = "53";
    const char* details =
        "Must be run as Administrator.\n"
        "\n"
        "How it works:\n"
        "  1. Points the DNS servers of all connected network adapters at the\n"
        "     local proxy (127.0.0.1 and ::1), and keeps checking for adapters\n"
        "     that connect later. Keep PORT at 53: Windows always sends DNS there.\n"
        "  2. The proxy checks each query against the blocklist.\n"
        "     Blocked domains get an NXDOMAIN response; others are forwarded\n"
        "     to the upstream DNS server.\n"
        "  3. Adapters are set back to automatic (DHCP) DNS on exit.\n"
        "\n"
        "Windows service commands:\n"
        "  --install    Install and start the service (uses -b, -c and -u if given)\n"
        "  --uninstall  Stop and remove the service, restoring DNS\n"
        "  --monitor    Pause the service and show the live screen until you quit\n"
        "  --edit       Open the blocklist in Notepad as Administrator\n"
        "  --edit-settings  Open the settings file (-c) in the same way\n";
#else
    const char* default_port = "15353";
    const char* details =
        "Must be run as root (sudo ./url-block).\n"
        "\n"
        "How it works:\n"
        "  1. Installs iptables NAT rules to redirect all local DNS traffic\n"
        "     (UDP/TCP port 53) to the local proxy on PORT.\n"
        "  2. The proxy checks each query against the blocklist.\n"
        "     Blocked domains get an NXDOMAIN response; others are forwarded\n"
        "     to the upstream DNS server.\n"
        "  3. iptables rules are automatically removed on exit.\n";
#endif
    fprintf(stdout,
        "Usage: %s [options]\n"
        "\n"
        "Options:\n"
        "  -b FILE    Blocklist file           (default: blocklist.txt)\n"
        "  -u ADDR    Upstream DNS server      (default: 8.8.8.8:53)\n"
        "  -c FILE    Settings file; reads \"upstream = ADDR\" (-u takes priority)\n"
        "  -p PORT    Local proxy port         (default: %s)\n"
        "  -d         Daemon/service mode: no TUI (use when run unattended,\n"
        "             e.g. under systemd or a Windows service — otherwise the\n"
        "             live redraw fills stdout/journal logs pointlessly)\n"
        "  -h         Show this help\n"
        "  --version  Show the version\n"
        "\n"
        "%s",
        prog, default_port, details);
}

struct Options {
    std::string blocklist_path = "blocklist.txt";
    std::string upstream       = "8.8.8.8:53";
    std::string config_path;   // empty: no settings file, or -u overrides it
    bool daemon_mode = false;
#ifdef _WIN32
    uint16_t port = 53;    // netsh points DNS to 127.0.0.1:53 — must use port 53
#else
    uint16_t port = 15353; // iptables redirects port 53 → 15353
#endif
};

// Runs the firewall until g_running is cleared. on_ready is called once DNS is
// redirected and queries are being answered.
static int run(const Options& opts, const std::function<void()>& on_ready = {}) {
    const std::string& blocklist_path = opts.blocklist_path;
    std::string        upstream       = opts.upstream;
    const uint16_t     port           = opts.port;

#ifdef _WIN32
    // Initialize Winsock
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "Error: WSAStartup failed.\n");
        return 1;
    }

    // Admin check
    if (!IsUserAnAdmin()) {
        fprintf(stderr, "Error: url-block requires Administrator privileges.\n"
                        "       Right-click the executable and select 'Run as Administrator'.\n");
        WSACleanup();
        return 1;
    }

    // Single-instance lock via named mutex
    HANDLE hMutex = CreateMutexA(nullptr, TRUE, "Global\\url-block-instance");
    if (!hMutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        fprintf(stderr, "url-block is already running.\n");
        WSACleanup();
        return 1;
    }

#else
    // Root check
    if (geteuid() != 0) {
        fprintf(stderr, "Error: url-block requires root privileges.\n"
                        "       Run with: sudo %s\n", "./url-block");
        return 1;
    }

    // Single-instance lock — prevents two instances fighting over port and iptables rules
    const int lock_fd = open("/var/run/url-block.lock", O_CREAT | O_RDWR, 0644);
    if (lock_fd < 0) {
        fprintf(stderr, "Error: could not open lock file: %s\n", strerror(errno));
        return 1;
    }
    if (flock(lock_fd, LOCK_EX | LOCK_NB) < 0) {
        fprintf(stderr, "url-block is already running.\n");
        close(lock_fd);
        return 1;
    }
    // lock_fd stays open until process exits — lock released automatically
#endif

    // Load blocklist
    auto blocklist = std::make_shared<Blocklist>();
    const size_t bl_sz = blocklist->load(blocklist_path);
    if (bl_sz == 0) {
        fprintf(stderr, "Warning: blocklist '%s' is empty or not found.\n",
                blocklist_path.c_str());
    }

    // Settings file: returns true if it names a different, valid DNS server
    FileWatcher config_watcher(opts.config_path);
    const auto load_upstream = [&](bool show_errors) {
        const std::string value = config_value(opts.config_path, "upstream");
        if (value.empty() || value == upstream) return false;
        if (!valid_upstream(value)) {
            if (show_errors)
                fprintf(stderr, "Ignored invalid DNS server '%s' in the settings file. Using %s.\n",
                        value.c_str(), upstream.c_str());
            return false;
        }
        upstream = value;
        return true;
    };
    if (!opts.config_path.empty()) load_upstream(true);

    // Shared stats
    auto stats = std::make_shared<Stats>();

    // Bind before redirecting, or a port conflict would cut off all DNS
    DnsProxy proxy(port, upstream, blocklist, stats);
    if (!proxy.open()) {
        fprintf(stderr, "Error: could not listen on port %u. "
                        "Another DNS program may be using it.\n", port);
#ifdef _WIN32
        WSACleanup();
#endif
        return 1;
    }

    // Install traffic redirect rules (RAII – removed on destruction)
    TrafficGuard ipt;
    if (!ipt.setup(port)) {
#ifdef _WIN32
        fprintf(stderr,
            "Error: failed to redirect DNS traffic.\n"
            "       Make sure you are running as Administrator.\n");
        WSACleanup();
#else
        fprintf(stderr,
            "Error: failed to install iptables rules.\n"
            "       Make sure iptables is installed: apt install iptables\n");
#endif
        return 1;
    }

    // Signal handlers – flip g_running so the main loop exits cleanly
    signal(SIGINT,  on_signal);
    signal(SIGTERM, on_signal);

    // Launch DNS proxy on a background thread
    std::thread proxy_thread([&proxy] { proxy.run(); });
    if (on_ready) on_ready();

    // Periodic upkeep: apply blocklist and settings edits, and on Windows redirect adapters
    // that connected or reset since the last check.
    auto last_upkeep = std::chrono::steady_clock::now();
    const auto upkeep = [&] {
        if (std::chrono::steady_clock::now() - last_upkeep < std::chrono::seconds(3)) return;
        if (blocklist->reload_if_changed(blocklist_path) && opts.daemon_mode)
            fprintf(stderr, "Blocklist changed. %zu domains loaded.\n", blocklist->size());
        // Messages would garble the live screen, which shows the server anyway
        if (config_watcher.changed() && load_upstream(opts.daemon_mode)) {
            proxy.set_upstream(upstream);
            if (opts.daemon_mode) fprintf(stderr, "DNS server changed to %s.\n", upstream.c_str());
        }
#ifdef _WIN32
        ipt.refresh();
#endif
        last_upkeep = std::chrono::steady_clock::now();
    };

    if (opts.daemon_mode) {
        // No TUI: an unattended service/systemd redraw loop would just spam
        // stdout/journal with ANSI frames nobody reads. Idle until signaled.
        fprintf(stderr, "url-block running in daemon mode (no TUI). %zu domains loaded.\n", bl_sz);
        while (g_running) {
            upkeep();
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
    } else {
        // ── TUI loop ──────────────────────────────────────────────────────
        Tui tui;
        tui.init();

        using Clock = std::chrono::steady_clock;
        auto last_draw = Clock::now() - std::chrono::seconds(1);

        while (g_running) {
            // Handle keyboard input (non-blocking)
            const int ch = tui.getch();
            switch (ch) {
                case 'q': case 'Q': case 3: // Ctrl-C
                    g_running = false;
                    break;
                case 'c': case 'C':
                    stats->clear();
                    break;
                case 'r': case 'R': {
                    const size_t n = blocklist->load(blocklist_path);
                    (void)n; // reload success visible through blocklist size update
                    break;
                }
                default: break;
            }

            upkeep();

            // Redraw at ~5 Hz
            const auto now = Clock::now();
            if (now - last_draw >= std::chrono::milliseconds(200)) {
                const auto snap = stats->snapshot(10);
                draw(tui, snap, blocklist->size(), upstream, port, blocklist_path);
                last_draw = now;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }

        tui.fini();
    }

    // Graceful shutdown
    proxy.stop();
    proxy_thread.join();
    ipt.cleanup();

#ifdef _WIN32
    WSACleanup();
    ReleaseMutex(hMutex);
    CloseHandle(hMutex);
    fprintf(stderr, "\nurl-block stopped. DNS settings restored.\n");
#else
    fprintf(stderr, "\nurl-block stopped. iptables rules removed.\n");
#endif
    return 0;
}

// ─── Windows service and helper commands ─────────────────────────────────────

#ifdef _WIN32
static Options               g_service_opts;
static SERVICE_STATUS_HANDLE g_service_handle = nullptr;

static void report_service(DWORD state, DWORD exit_code = 0) {
    SERVICE_STATUS st{};
    st.dwServiceType  = SERVICE_WIN32_OWN_PROCESS;
    st.dwCurrentState = state;
    // Preshutdown (not shutdown) leaves enough time to restore DNS.
    if (state == SERVICE_RUNNING)
        st.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_PRESHUTDOWN;
    if (state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING)
        st.dwWaitHint = 30000;
    if (exit_code != 0) {
        st.dwWin32ExitCode           = ERROR_SERVICE_SPECIFIC_ERROR;
        st.dwServiceSpecificExitCode = exit_code;
    }
    SetServiceStatus(g_service_handle, &st);
}

static DWORD WINAPI service_control(DWORD control, DWORD, void*, void*) {
    switch (control) {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_PRESHUTDOWN:
            report_service(SERVICE_STOP_PENDING);
            g_running = false;
            return NO_ERROR;
        case SERVICE_CONTROL_INTERROGATE:
            return NO_ERROR;
        default:
            return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

static void WINAPI service_main(DWORD, char**) {
    g_service_handle = RegisterServiceCtrlHandlerExA(winsvc::NAME, service_control, nullptr);
    if (!g_service_handle) return;
    report_service(SERVICE_START_PENDING);

    // A service has no console, so messages go to a log beside the blocklist.
    const std::string log = winsvc::parent_dir(g_service_opts.blocklist_path) + "\\url-block.log";
    if (freopen(log.c_str(), "w", stderr)) setvbuf(stderr, nullptr, _IONBF, 0);

    const int rc = run(g_service_opts, [] { report_service(SERVICE_RUNNING); });
    report_service(SERVICE_STOPPED, static_cast<DWORD>(rc));
}

static int run_service(const Options& opts) {
    g_service_opts = opts;
    g_service_opts.daemon_mode = true;
    char name[] = "url-block";
    SERVICE_TABLE_ENTRYA table[] = {{name, service_main}, {nullptr, nullptr}};
    if (StartServiceCtrlDispatcherA(table)) return 0;
    fprintf(stderr, "--service is only for the Windows service manager. Use --install.\n");
    return 1;
}

static int run_console(const Options& opts) {
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
    const int rc = run(opts);
    g_cleanup_done = true;
    return rc;
}

// The service and the live screen can't run together, so pause the service.
static int run_monitor(const Options& opts) {
    winsvc::ScHandle svc = winsvc::open_service(SERVICE_START | SERVICE_STOP | SERVICE_QUERY_STATUS);
    const bool was_running = svc && winsvc::state(svc.get()) == SERVICE_RUNNING;
    if (was_running && !winsvc::stop(svc.get()))
        return winsvc::fail("the service did not stop");

    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
    const int rc = run(opts);
    if (was_running && !StartServiceA(svc.get(), 0, nullptr))
        winsvc::fail("could not start the service again");
    g_cleanup_done = true; // last: closing the window ends the process after this
    return rc;
}
#endif

int main(int argc, char* argv[]) {
    Options opts;
    std::string config_path, upstream_arg, command;
    bool blocklist_given = false;

    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        if ((arg == "-b") && i + 1 < argc) { opts.blocklist_path = argv[++i]; blocklist_given = true; }
        else if ((arg == "-u") && i + 1 < argc) { upstream_arg = argv[++i]; }
        else if ((arg == "-c") && i + 1 < argc) { config_path = argv[++i]; }
        else if ((arg == "-p") && i + 1 < argc) {
            try { opts.port = static_cast<uint16_t>(std::stoi(argv[++i])); }
            catch (...) { fprintf(stderr, "Invalid port\n"); return 1; }
        }
        else if (arg == "-d" || arg == "--daemon") { opts.daemon_mode = true; }
        else if (arg == "-h" || arg == "--help") { print_usage(argv[0]); return 0; }
        else if (arg == "--version") { printf("url-block %s\n", URLBLOCK_VERSION); return 0; }
#ifdef _WIN32
        else if (arg == "--install" || arg == "--uninstall" || arg == "--service" ||
                 arg == "--monitor" || arg == "--edit" ||
                 arg == "--edit-settings") { command = arg; }
#endif
        else { fprintf(stderr, "Unknown option: %s\n", arg.c_str()); return 1; }
    }

    if (!upstream_arg.empty()) {
        if (!valid_upstream(upstream_arg)) {
            fprintf(stderr, "Invalid DNS server: %s (expected an address like 8.8.8.8 or 8.8.8.8:53)\n",
                    upstream_arg.c_str());
            return 1;
        }
        opts.upstream = upstream_arg;
    } else {
        opts.config_path = config_path;
    }

#ifdef _WIN32
    if (!command.empty() && !blocklist_given)
        opts.blocklist_path = winsvc::parent_dir(winsvc::exe_path()) + "\\blocklist.txt";

    if (command == "--service")   return run_service(opts);
    if (command == "--uninstall") return winsvc::uninstall();
    if (command == "--edit")
        return winsvc::launch_elevated("notepad.exe", "\"" + winsvc::absolute_path(opts.blocklist_path) + "\"");
    if (command == "--edit-settings") {
        if (config_path.empty()) {
            fprintf(stderr, "--edit-settings needs the settings file: -c FILE\n");
            return 1;
        }
        return winsvc::launch_elevated("notepad.exe", "\"" + winsvc::absolute_path(config_path) + "\"");
    }
    if (command == "--install") {
        std::string cmd = "\"" + winsvc::exe_path() + "\" --service -b \"" +
                          winsvc::absolute_path(opts.blocklist_path) + "\"";
        if (!config_path.empty())  cmd += " -c \"" + winsvc::absolute_path(config_path) + "\"";
        if (!upstream_arg.empty()) cmd += " -u \"" + upstream_arg + "\"";
        return winsvc::install(cmd);
    }
    if (command == "--monitor") {
        if (!IsUserAnAdmin()) {
            std::string params;
            for (int i = 1; i < argc; i++) params += "\"" + std::string(argv[i]) + "\" ";
            return winsvc::launch_elevated(winsvc::exe_path(), params);
        }
        return run_monitor(opts);
    }
    return run_console(opts);
#else
    (void)blocklist_given;
    return run(opts);
#endif
}
