# url-Blocker

A lightweight DNS firewall for Linux and Windows. Intercepts DNS queries and blocks domains from a blocklist, returning NXDOMAIN for blocked sites. Includes a live terminal UI showing blocked/allowed queries in real time.

## How it works

```
Browser → DNS query (port 53)
       → redirected to the local proxy
         (Linux: iptables → port 15353, Windows: adapter DNS → 127.0.0.1 / ::1)
       → Blocklist check
         ├─ blocked → NXDOMAIN (site fails to load)
         └─ allowed → forwarded to upstream DNS → response returned
```

Blocking works at the DNS layer — any app that uses standard DNS resolution is affected (browsers, apps, etc.). Both IPv4 and IPv6 DNS are covered.

**What can bypass it:**

- Apps that connect to hardcoded IP addresses
- Browsers using "secure DNS" (DNS over HTTPS) — turn it off in the browser's privacy settings
- Many VPNs, which use their own DNS servers

This section and the next few cover Linux. For Windows, see [Running on Windows](#running-on-windows).

---

## Requirements

- Linux (tested on Ubuntu / Linux Mint)
- `g++` with C++17 support
- `cmake`
- `iptables`

Install dependencies:

```bash
sudo apt install build-essential cmake iptables
```

---

## Build

```bash
# 1. Clone or download the project
cd url-Blocker

# 2. Configure
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release

# 3. Build
cmake --build build -- -j$(nproc)
```

The binary is created at `build/url-block`.

---

## Run interactively (with TUI)

```bash
sudo ./build/url-block
```

Optional flags:

```bash
sudo ./build/url-block -b blocklist.txt -u 8.8.8.8:53 -p 15353
```

| Flag | Default | Description |
|------|---------|-------------|
| `-b FILE` | `blocklist.txt` | Path to blocklist file |
| `-u ADDR` | `8.8.8.8:53` | Upstream DNS server |
| `-p PORT` | `15353` (Windows: `53`) | Local proxy port |
| `-d` | off | Run without the TUI, for background services |
| `-h` | | Show help |

**Keyboard shortcuts in the TUI:**

| Key | Action |
|-----|--------|
| `q` | Quit |
| `c` | Clear stats |
| `r` | Reload blocklist (without restarting) |

---

## Blocklist format

Plain text, one domain per line. Lines starting with `#` are comments. Blocking a parent domain automatically blocks all subdomains.

```
# Block all of Facebook
facebook.com

# Block Google ads
doubleclick.net
googleadservices.com

# Your own additions
example-tracker.com
```

A default `blocklist.txt` is included with ad networks, trackers, social media pixels, and Microsoft telemetry pre-populated.

---

## Run as a background service (start on boot)

This installs url-block as a systemd service so it runs automatically on every boot.

### Step 1 — Copy files to /opt/url-block

```bash
sudo mkdir -p /opt/url-block
sudo cp build/url-block /opt/url-block/
sudo cp blocklist.txt /opt/url-block/
```

### Step 2 — Install the service

`url-block.service` expects the files in `/opt/url-block`. If you put them somewhere else, or want a different upstream DNS server, edit its `ExecStart` lines first.

```bash
sudo cp url-block.service /etc/systemd/system/
sudo systemctl daemon-reload
```

### Step 3 — Enable and start

```bash
sudo systemctl enable url-block   # start on boot
sudo systemctl start url-block    # start now
```

### Step 4 — Verify it's running

```bash
sudo systemctl status url-block
```

You should see `Active: active (running)`.

---

## Managing the service

```bash
sudo systemctl stop url-block      # stop
sudo systemctl restart url-block   # restart
sudo systemctl disable url-block   # don't start on boot
sudo journalctl -u url-block -f    # view live logs
```

## View the live TUI while the service is running

The TUI is only available when running interactively. To use it:

```bash
sudo systemctl stop url-block       # stop the background service
sudo /opt/url-block/url-block -b /opt/url-block/blocklist.txt   # run with TUI
# Press q to exit, then restart the service:
sudo systemctl start url-block
```

Always pass the full blocklist path with `-b`. Without it, url-block looks for `blocklist.txt` in the current folder, and blocks nothing if the file isn't there.

---

## Updating the blocklist

Edit `/opt/url-block/blocklist.txt` and either:
- Restart the service: `sudo systemctl restart url-block`
- Or if running interactively, press `r` to reload without restarting

---

## Running on Windows

The same source builds on Windows too, using `netsh` for DNS redirection instead of `iptables`.

url-block points the DNS servers of every connected network adapter at itself. It re-checks the adapters every 3 seconds, so networks that connect later (after boot, sleep, or switching Wi-Fi) are redirected too.

> **Note:** when url-block stops, it sets the adapters it redirected back to automatic (DHCP) DNS. If you had set custom DNS servers by hand, you need to enter them again. To keep using a particular DNS server while url-block runs, pass it with `-u`.

### Requirements

- Visual Studio Build Tools (or Visual Studio) with the "Desktop development with C++" workload
- `cmake`

### Build

Double-click **`build.bat`**. It configures and builds the project automatically, and if a leftover `build/` folder from a different Visual Studio version causes CMake to fail, it wipes it and retries once on its own.

Prefer the command line? Same thing, manually:

```powershell
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

If that fails with "could not find any instance of Visual Studio", the `build/` folder was configured against a Visual Studio version that's no longer installed — delete the `build` folder and re-run the two commands above.

The binary is created at `build\Release\url-block.exe`.

### Run interactively (with TUI)

Right-click `url-block.exe` → **Run as administrator**, or from an elevated PowerShell:

```powershell
.\build\Release\url-block.exe
```

Same flags as Linux, except the default port is `53` — Windows points DNS straight at the proxy via `netsh` rather than redirecting with `iptables`. Quit with `q` to restore DNS. Closing the window also tries to restore it, but Windows may end the program before it finishes, so prefer `q`.

### Run as a background service

Windows services must speak a specific control protocol that a plain console app doesn't implement, so this uses [NSSM](https://nssm.cc/) to wrap `url-block.exe` as a real service. All commands below need an elevated (Administrator) PowerShell.

#### Step 1 — Install NSSM

```powershell
winget install --id NSSM.NSSM -e --source winget
```

If you use Chocolatey instead: `choco install nssm -y`. Either way, close and reopen your PowerShell window afterward so it picks up the updated `PATH` and `nssm` is recognized as a command.

#### Step 2 — Copy files to a permanent location

```powershell
mkdir "C:\Program Files\url-block\logs"
copy build\Release\url-block.exe "C:\Program Files\url-block\"
copy blocklist.txt "C:\Program Files\url-block\"
```

(`mkdir` with a nested path creates both `url-block` and `url-block\logs` in one go — NSSM doesn't create the log directory for you, so it must exist before you start the service.)

#### Step 3 — Register the service

```powershell
nssm install url-block "C:\Program Files\url-block\url-block.exe"
nssm set url-block AppDirectory "C:\Program Files\url-block"
nssm set url-block AppParameters "-d"
nssm set url-block DisplayName "url-block DNS Firewall"
nssm set url-block AppStdout "C:\Program Files\url-block\logs\stdout.log"
nssm set url-block AppStderr "C:\Program Files\url-block\logs\stderr.log"
nssm set url-block AppStopMethodConsole 5000
```

The `-d` flag is required — it skips the TUI, which would otherwise fill the log files with raw ANSI redraw output since a service has no visible desktop to draw on (services run in a separate, non-interactive session).

To use a different upstream DNS server, add it here, for example `"-d -u 1.1.1.1"`.

#### Step 4 — Start it

```powershell
Start-Service url-block
```

#### Step 5 — Verify it's running

```powershell
Get-Service url-block
```

You should see `Status: Running`. That only shows the program is running, so also check that it is blocking:

```powershell
Get-DnsClientServerAddress          # connected adapters should show 127.0.0.1
Resolve-DnsName doubleclick.net     # should fail: "DNS name does not exist"
```

### Managing the service

```powershell
Stop-Service url-block                            # stop
Start-Service url-block                           # start
Set-Service url-block -StartupType Automatic       # start on boot
Set-Service url-block -StartupType Manual          # don't start on boot
nssm edit url-block                                # GUI editor for settings
```

### Viewing activity while the service is running

Like the Linux TUI, the live view only renders when run interactively. To check on it:

```powershell
Stop-Service url-block
& "C:\Program Files\url-block\url-block.exe" -b "C:\Program Files\url-block\blocklist.txt"   # run elevated, with TUI
# Press q to exit, then:
Start-Service url-block
```

As on Linux, pass the full blocklist path with `-b`, or nothing is blocked when you run it from another folder.

### Updating the blocklist

Edit `C:\Program Files\url-block\blocklist.txt`, then either restart the service or, if running interactively, press `r` to reload without restarting.

### Updating the program

The service runs from the copy in `C:\Program Files\url-block\`, so a rebuild alone won't update it. Stop the service before copying, because Windows locks the file while it is running:

```powershell
Stop-Service url-block
copy build\Release\url-block.exe "C:\Program Files\url-block\"
Start-Service url-block
```

### Troubleshooting

**A site still loads:** restart the browser, since it can keep old connections open. Then run the two checks from Step 5, and make sure "secure DNS" is off in the browser.

**Connected, but no sites load:** the network may need you to sign in on a login page, or may block your upstream DNS server. Run `Stop-Service url-block` and try again. If sites load, sign in and start the service again, or choose another server with `-u`.
