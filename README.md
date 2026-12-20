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

---

## Install

Download the file for your system from the [Releases page](https://github.com/Sagiv440/url-Blocker/releases). Blocking starts right after installing and on every boot.

### Windows 10 / 11

Run `url-block-setup.exe`. The installer isn't signed, so Windows may show "Windows protected your PC": choose **More info**, then **Run anyway**.

The Start menu then has:

- **Edit blocklist**: opens the list in Notepad. Changes apply a few seconds after you save.
- **Edit settings**: lets you [change the DNS server](#change-the-dns-server).
- **Live monitor**: shows lookups as they happen. Press `q` to close it.

To remove url-block, use **Settings → Apps**. This sets DNS back to automatic. Your blocklist and settings stay in `C:\ProgramData\url-block`.

### Linux: Ubuntu, Debian, Mint

```bash
sudo apt install ./url-block_*_amd64.deb
```

To remove it: `sudo apt remove url-block`.

### Linux: Fedora, Arch, openSUSE and others

`url-block-linux-x64.tar.gz` works on most distributions that use systemd. It needs `iptables`; the installer tells you if it's missing.

```bash
tar xf url-block-linux-x64.tar.gz
cd url-block-linux-x64
sudo ./install.sh
```

To update, do the same with the newer download; your blocklist and settings are kept. To remove it: `sudo ./install.sh --uninstall`.

This does not cover systems without systemd (Alpine, Void), NixOS, or systems with a read-only `/usr` (Fedora Silverblue, SteamOS).

### Linux notes

Both Linux downloads are for 64-bit Intel/AMD. For other processors, such as a Raspberry Pi, [build from source](#build).

If you set up url-block by hand with an older version, remove that service before installing:

```bash
sudo systemctl disable --now url-block
sudo rm /etc/systemd/system/url-block.service
```

### After installing

Restart your browser, since it can keep old connections open. Then try a site from the blocklist.

| | Windows | Linux |
|---|---|---|
| Blocklist | `C:\ProgramData\url-block\blocklist.txt` | `/etc/url-block/blocklist.txt` |
| Settings | `C:\ProgramData\url-block\url-block.conf` | `/etc/url-block/url-block.conf` |

Changes to either file apply a few seconds after you save. No restart is needed.

### Change the DNS server

Sites you haven't blocked are looked up by a DNS server on the internet. The default is Google's, and you can use any other. Some also block malware or adult sites for you:

| Address | Service |
|---|---|
| `8.8.8.8` | Google (default) |
| `1.1.1.1` | Cloudflare |
| `1.1.1.3` | Cloudflare, also blocks malware and adult sites |
| `9.9.9.9` | Quad9, also blocks malware |

1. Open the settings file:
   - **Windows:** Start menu → **Edit settings**, and click **Yes** when asked for permission.
   - **Linux:** `sudo nano /etc/url-block/url-block.conf`
2. Change the address on the `upstream` line, for example:
   ```
   upstream = 1.1.1.3
   ```
3. Save the file.

Use an IPv4 address like the ones above. If it isn't valid, url-block ignores it, keeps using the previous server, and writes a message to its log (`C:\ProgramData\url-block\url-block.log`, or `journalctl -u url-block` on Linux). It can't tell if a valid address belongs to a working DNS server, so if sites stop loading after a change, check the address first.

---

# Building and running from source

The sections below cover Linux. For Windows, see [Running on Windows](#running-on-windows).

## Requirements

- Linux with systemd, if you want to run it as a service
- `g++` with C++17 support
- `cmake`
- `iptables`

Install dependencies:

```bash
sudo apt install build-essential cmake iptables        # Ubuntu, Debian, Mint
sudo dnf install gcc-c++ cmake iptables-nft            # Fedora
sudo pacman -S --needed base-devel cmake iptables      # Arch
sudo zypper install gcc-c++ cmake iptables             # openSUSE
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
| `-c FILE` | | Settings file; reads `upstream = ADDR` and picks up changes. Ignored if `-u` is given |
| `-p PORT` | `15353` (Windows: `53`) | Local proxy port |
| `-d` | off | Run without the TUI, for background services |
| `-h` | | Show help |
| `--version` | | Show the version |

**Keyboard shortcuts in the TUI:**

| Key | Action |
|-----|--------|
| `q` | Quit |
| `c` | Clear stats |
| `r` | Reload the blocklist now (changes are also picked up automatically) |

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

```bash
sudo cmake --install build --prefix /usr
sudo systemctl daemon-reload
sudo systemctl enable --now url-block
sudo systemctl status url-block     # should say: active (running)
```

This installs the program, the systemd service, and the files in `/etc/url-block`. Running it again overwrites your blocklist with the default one, so back it up first.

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
sudo "$(command -v url-block)" -b /etc/url-block/blocklist.txt -c /etc/url-block/url-block.conf   # run with TUI
# Press q to exit, then restart the service:
sudo systemctl start url-block
```

Always pass the full blocklist path with `-b`. Without it, url-block looks for `blocklist.txt` in the current folder, and blocks nothing if the file isn't there.

---

## Updating the blocklist

Edit `/etc/url-block/blocklist.txt`. Changes apply within a few seconds, with no restart.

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

url-block can register itself as a Windows service. In an elevated (Administrator) PowerShell:

```powershell
mkdir "C:\Program Files\url-block"
copy build\Release\url-block.exe "C:\Program Files\url-block\"
copy blocklist.txt "C:\Program Files\url-block\"
& "C:\Program Files\url-block\url-block.exe" --install
```

| Command | Action |
|---------|--------|
| `--install` | Install or update the service and start it. Add `-b`, `-c` or `-u` to set its options |
| `--uninstall` | Stop and remove the service, and restore DNS |
| `--monitor` | Pause the service and show the live TUI until you press `q` |
| `--edit` | Open the blocklist in Notepad as Administrator |
| `--edit-settings` | Open the settings file given with `-c` in the same way |

Without `-b`, these use `blocklist.txt` next to the program. If url-block was set up with NSSM before, `--install` converts that service. Pass your old options again, because NSSM's are not carried over.

Check that it is running and blocking:

```powershell
Get-Service url-block               # Status: Running
Get-DnsClientServerAddress          # connected adapters should show 127.0.0.1
Resolve-DnsName doubleclick.net     # should fail: "DNS name does not exist"
```

Messages from the service are in `url-block.log`, next to the blocklist. To update the program, run `Stop-Service url-block`, copy the new `.exe`, then `Start-Service url-block`.

### Build the installer

With [Inno Setup 6.3 or newer](https://jrsoftware.org/isinfo.php) installed:

```powershell
iscc packaging\windows\url-block.iss
```

### Troubleshooting

**A site still loads:** restart the browser, since it can keep old connections open. Then run the checks above, and make sure "secure DNS" is off in the browser.

**Connected, but no sites load:** the network may need you to sign in on a login page, or may block your upstream DNS server. Run `Stop-Service url-block` and try again. If sites load, sign in and start the service again, or [choose another DNS server](#change-the-dns-server).

---

## Making a release

Push a version tag. GitHub Actions builds and tests the Windows installer, the `.deb` and the `.tar.gz`, then attaches them to a draft release for you to review and publish:

```bash
git tag v1.2.0
git push origin v1.2.0
```
