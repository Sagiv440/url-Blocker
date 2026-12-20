#pragma once
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>
#include <cstdio>
#include <memory>
#include <string>
#include <type_traits>

// Registers and controls url-block as a native Windows service.
namespace winsvc {

constexpr const char* NAME         = "url-block";
constexpr const char* DISPLAY_NAME = "url-block DNS Firewall";

struct ScCloser { void operator()(SC_HANDLE h) const { CloseServiceHandle(h); } };
using ScHandle = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, ScCloser>;

inline ScHandle open_service(DWORD access) {
    ScHandle scm(OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!scm) return nullptr;
    return ScHandle(OpenServiceA(scm.get(), NAME, access));
}

inline DWORD state(SC_HANDLE svc) {
    SERVICE_STATUS st{};
    return QueryServiceStatus(svc, &st) ? st.dwCurrentState : 0;
}

inline bool wait_for(SC_HANDLE svc, DWORD wanted, int timeout_ms) {
    for (int waited = 0; waited < timeout_ms; waited += 100) {
        if (state(svc) == wanted) return true;
        Sleep(100);
    }
    return state(svc) == wanted;
}

inline bool stop(SC_HANDLE svc) {
    if (state(svc) == SERVICE_STOPPED) return true;
    SERVICE_STATUS st{};
    ControlService(svc, SERVICE_CONTROL_STOP, &st);
    return wait_for(svc, SERVICE_STOPPED, 30000);
}

inline int fail(const char* what) {
    fprintf(stderr, "Error: %s (Windows error %lu).\n", what, GetLastError());
    return 1;
}

// Creates the service, or updates an existing one (including a service
// registered through NSSM by earlier versions), then starts it.
inline int install(const std::string& command_line) {
    ScHandle scm(OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE));
    if (!scm) return fail("could not open the service manager; run as Administrator");

    ScHandle svc(CreateServiceA(scm.get(), NAME, DISPLAY_NAME, SERVICE_ALL_ACCESS,
                                SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                                command_line.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr));
    if (!svc) {
        if (GetLastError() != ERROR_SERVICE_EXISTS) return fail("could not create the service");
        svc.reset(OpenServiceA(scm.get(), NAME, SERVICE_ALL_ACCESS));
        if (!svc) return fail("could not open the existing service");
        if (!stop(svc.get())) return fail("the existing service did not stop");
        if (!ChangeServiceConfigA(svc.get(), SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START,
                                  SERVICE_ERROR_NORMAL, command_line.c_str(),
                                  nullptr, nullptr, nullptr, nullptr, nullptr, DISPLAY_NAME))
            return fail("could not update the service");
    }

    char text[] = "Blocks domains from a blocklist by filtering DNS lookups.";
    SERVICE_DESCRIPTIONA desc{text};
    ChangeServiceConfig2A(svc.get(), SERVICE_CONFIG_DESCRIPTION, &desc);

    // Restart after a crash: DNS would otherwise keep pointing at a dead proxy.
    SC_ACTION actions[3] = {{SC_ACTION_RESTART, 5000}, {SC_ACTION_RESTART, 5000}, {SC_ACTION_RESTART, 30000}};
    SERVICE_FAILURE_ACTIONSA failure{};
    failure.dwResetPeriod = 24 * 60 * 60;
    failure.cActions      = 3;
    failure.lpsaActions   = actions;
    ChangeServiceConfig2A(svc.get(), SERVICE_CONFIG_FAILURE_ACTIONS, &failure);
    SERVICE_FAILURE_ACTIONS_FLAG on_error{TRUE}; // also retry when startup fails
    ChangeServiceConfig2A(svc.get(), SERVICE_CONFIG_FAILURE_ACTIONS_FLAG, &on_error);

    if (!StartServiceA(svc.get(), 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
        return fail("the service was installed but could not be started");
    if (!wait_for(svc.get(), SERVICE_RUNNING, 30000)) {
        fprintf(stderr, "Error: the service was installed but did not start. See url-block.log.\n");
        return 1;
    }
    printf("url-block is installed and running.\n");
    return 0;
}

inline int uninstall() {
    ScHandle svc = open_service(SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
    if (!svc) {
        if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) return 0;
        return fail("could not open the service; run as Administrator");
    }
    const bool stopped = stop(svc.get()); // stopping restores the DNS settings
    if (!DeleteService(svc.get())) return fail("could not remove the service");
    if (!stopped) return fail("the service did not stop in time");
    printf("url-block service removed.\n");
    return 0;
}

// Starts a program elevated (shows the Windows permission prompt).
inline int launch_elevated(const std::string& file, const std::string& params) {
    const auto rc = reinterpret_cast<INT_PTR>(
        ShellExecuteA(nullptr, "runas", file.c_str(), params.c_str(), nullptr, SW_SHOWNORMAL));
    if (rc > 32) return 0;
    fprintf(stderr, "Error: Administrator permission is required.\n");
    return 1;
}

inline std::string exe_path() {
    char buf[MAX_PATH]{};
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    return buf;
}

inline std::string absolute_path(const std::string& path) {
    char buf[MAX_PATH]{};
    const DWORD n = GetFullPathNameA(path.c_str(), MAX_PATH, buf, nullptr);
    return (n > 0 && n < MAX_PATH) ? std::string(buf) : path;
}

inline std::string parent_dir(const std::string& path) {
    const auto slash = path.find_last_of("\\/");
    return slash == std::string::npos ? "." : path.substr(0, slash);
}

} // namespace winsvc
#endif // _WIN32
