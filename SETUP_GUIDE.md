# Ghostlight Setup Guide

This guide explains how to install and upload the Ghostlight software to a compatible ESP32 touchscreen board using **Arduino IDE**. If you prefer **PlatformIO**, see [Building with PlatformIO](#building-with-platformio) instead of steps 1 to 7. If you don't want to change the code, [install it from your browser](#installing-from-your-browser) and skip to step 8.

> **Coming from Deskbuddy?** That was this project's name until December 2026. Install the new firmware over WiFi as usual: your settings and WiFi are kept. After that:
>
> - The web address becomes **http://ghostlight.local**
> - The PC script is now `tools/ghostlight_usage.py`, so change its name and `--host ghostlight.local` wherever you start it (a scheduled task, or Claude Code's status line). It moves its own files from `~/.deskbuddy` to `~/.ghostlight`, and still reads `DESKBUDDY_PASSWORD` if `GHOSTLIGHT_PASSWORD` isn't set

## Installing from your browser

The quickest way: the **[browser installer](https://jgaynon.github.io/Ghostlight/)** puts the latest release on your board over USB, with nothing to install. It needs Chrome or Edge on a computer.

1. Pick the display chip. Most boards have an **ST7789**; if the screen stays blank or the colours look wrong afterwards, install again with **ILI9341**
2. Connect the board by USB, press **Install** and choose its port (often *USB-SERIAL CH340*)
3. The first time, tick **Erase device**. When reinstalling, leave it unticked to keep your settings
4. Continue with [step 8](#8-first-boot-and-wifi-setup) to connect it to WiFi

The same files are on the [releases page](https://github.com/jgaynon/Ghostlight/releases): `-full.bin` is the whole flash image for USB tools such as esptool (write it at address 0; it also clears the settings and WiFi), and `-update.bin` is for [updates over WiFi](#10-firmware-updates-over-wifi-ota). Both are the [lowmem build](#building-with-more-free-memory).

## What You Need

Before you begin, make sure you have:

- A compatible ESP32 touchscreen board
- A USB cable with data support (only needed for the first upload)
- Arduino IDE installed
- Access to a 2.4 GHz WiFi network
- A phone or laptop to enter the WiFi details on first boot
- The Ghostlight source code

## 1. Install ESP32 Board Support

Ghostlight is built for ESP32, so you first need to install the ESP32 board package in Arduino IDE.

1. Open **Arduino IDE**
2. Go to **Tools > Board > Boards Manager**
3. Search for `ESP32`
4. Install **ESP32 by Espressif Systems**

After installation, select the board that best matches your hardware under:

**Tools > Board**

If you are unsure which profile to use, start with the closest ESP32 option and adjust if needed.

## 2. Install Required Libraries

Open:

**Sketch > Include Library > Manage Libraries**

Install these libraries:

- `TFT_eSPI`
- `ArduinoJson`
- `XPT2046_Touchscreen`
- `WiFiManager` (by tzapu), which runs the WiFi setup portal
- `PubSubClient` (by Nick O'Leary), for the 3D printer widget

The following are normally included automatically with the ESP32 board package:

- `WiFi`
- `HTTPClient`
- `WiFiClientSecure`
- `WebServer`
- `Preferences`
- `SPI`
- `ArduinoOTA`
- `ESPmDNS`
- `Update`

## 3. Configure TFT_eSPI

This is the most important step for getting the display to work correctly.

Ghostlight uses the **TFT_eSPI** library, and you will most likely need to replace or edit the `User_Setup` file inside the TFT_eSPI library folder so it matches your display.

If the TFT_eSPI setup is wrong, you may see problems like:

- A black or white screen
- Wrong colors
- Incorrect rotation
- No visible output
- Touch and display not matching properly

### What to do

Find the TFT_eSPI library folder on your computer and locate:

`User_Setup.h`

Then either:

- Replace it with a working setup for your display
- Or edit the driver and pin settings manually

If you are using a specific ESP32 touchscreen board variant, it is a good idea to keep a backup of your working `User_Setup.h`.

## 4. Open the Ghostlight Code

In Arduino IDE, choose **File > Open** and open [ghostlight.ino](ghostlight.ino) in the Ghostlight folder. The folder name must stay `ghostlight`, the same as the `.ino` file.

The code itself is in [src/](src/), one file per part of the app:

| File | What it does |
|---|---|
| `main.cpp` | `setup()` and `loop()` |
| `app_config.h` | Pins, layout, timings and shared types |
| `state.h` / `state.cpp` | Data shared between the parts below |
| `settings.cpp` | Themes, time zones, the widget list, loading saved settings |
| `fetcher.cpp` | Background task that does all the downloading, so the screen never freezes |
| `weather.cpp` | Weather, sunrise and sunset (Open-Meteo) and the Kp index (NOAA) |
| `printer.cpp`, `printer_http.cpp` | 3D printers: Bambu Lab, and Klipper and OctoPrint (section 12) |
| `proxmox.cpp`, `glances.cpp` | Servers: Proxmox VE and Glances |
| `pihole.cpp` | Ad blockers: Pi-hole and AdGuard Home |
| `homelab.cpp`, `torrents.cpp` | Disk health, and downloads from SABnzbd, qBittorrent and Transmission |
| `custom.cpp` | The custom widgets |
| `widgets.cpp`, `widgets_lab.cpp`, `moon.cpp` | The widgets and the screen layout |
| `pages.cpp`, `display.cpp` | The four pages, pop-ups, touch handling and drawing helpers |
| `web_settings.cpp` | The settings web page |
| `web_api.cpp` | Firmware upload, device password and the `/api/...` endpoints |
| `connectivity.cpp` | WiFi setup portal, reconnects, network updates and rollback |

Arduino IDE compiles everything in `src/` automatically.

## 5. WiFi Credentials (nothing to edit)

You no longer put your WiFi name and password in the code. Ghostlight asks for them on first boot (see step 8), and they are stored on the device.

## 6. Select the Correct Board, Partition Scheme and Port

In Arduino IDE:

- Select the correct **ESP32 board** (for the "Cheap Yellow Display" boards, **ESP32 Dev Module** works)
- Under **Tools > Partition Scheme**, choose **Minimal SPIFFS (1.9MB APP with OTA)**. Firmware updates over WiFi need a scheme with "OTA" in its name, and this one leaves room for the app to grow.
- Select the correct **COM port**

You can find the port under:

**Tools > Port**

If no port appears:

- Reconnect the board
- Try another USB cable
- Make sure the cable supports data, not only charging

## 7. Upload the Code

Once everything is configured:

1. Connect the ESP32 board by USB
2. Click **Upload**
3. Wait for the sketch to compile and flash

On some ESP32 boards, you may need to hold the **BOOT** button during upload if flashing does not start automatically.

## Building with PlatformIO

The folder is also a PlatformIO project ([platformio.ini](platformio.ini)). It installs the board support and all libraries by itself, and reads the display settings from `User_Setup.h` in the project folder, so step 3 isn't needed.

1. Install [PlatformIO](https://platformio.org/install), either the VS Code extension or `pip install platformio`
2. Open the Ghostlight folder and build: `pio run`. The first build downloads the ESP32 tools, which takes a few minutes
3. Flash the first time over USB: `pio run -t upload`
4. After that, upload `.pio/build/cyd/firmware.bin` over WiFi (section 10)

Run `pio` from PowerShell, Command Prompt or VS Code. Git Bash isn't supported by the ESP32 tool installer.

### Building with more free memory

Every secure connection (the printer, the weather, electricity prices) normally reserves 32 KB for sending and receiving, whether or not it needs it. The **lowmem** build compiles the ESP32 framework so that each connection only takes memory for the data it has in hand, and gives it back once that's been read. In testing with the printer connected, about 100 KB stayed free, against about 80 KB with fixed buffers of 16 KB to receive and 4 KB to send, and secure fetches dipped about half as far. Everything else is the same, and it installs the same way. It's worth using if you have the printer connected, or if `/api/trace` (section 9) shows the lowest free memory close to zero.

On Windows, run this in PowerShell from the Ghostlight folder:

```powershell
powershell -ExecutionPolicy Bypass -File tools\build_lowmem.ps1
```

On macOS or Linux (not tested):

```bash
PLATFORMIO_CORE_DIR=~/.ghostlight/lowmem/.platformio pio run -e lowmem
```

The firmware is `.pio/build/lowmem/firmware.bin`. Upload it over WiFi (section 10).

- The first build downloads its own copy of the ESP32 tools and compiles the framework, which can take 10 minutes or more. Later builds are about as quick as normal ones
- PlatformIO only keeps the output of one of the two builds, so switching between them deletes the other `firmware.bin` and recompiles Ghostlight (a minute or two, not the framework)
- The tools take several GB in a `dbx` folder at the top of the drive Ghostlight is on (`.ghostlight/lowmem` in your home folder with the macOS and Linux command). They're separate because compiling the framework replaces the installed one, which would affect your other ESP32 projects. Don't run `pio run -e lowmem` without the script or the setting above
- To keep the tools somewhere else on Windows, add `-ToolsDir C:\abc` to the command, with a short path. With a long one the build stops with *The command line is too long*
- If a build fails in a way you can't explain, delete that folder and `sdkconfig.defaults` in the Ghostlight folder, then build again
- After changing `custom_sdkconfig` in `platformio.ini`, delete `sdkconfig.lowmem` in the Ghostlight folder (the Windows script does this for you). It's written the first time the framework is compiled, and wins over `custom_sdkconfig` from then on
- Arduino IDE can't do this; it always uses the standard framework

### Running the tests

The code that reads each service's replies (`src/parsers.cpp`) has tests in `test/` that run on your computer, with sample replies from the printers, custom widgets, the Kp feed, Octopus and SABnzbd. They don't need the board:

```
pio test -e native
```

They need a C++ compiler for your computer: on Linux and macOS the usual `gcc`/`clang` is enough; on Windows, install a MinGW-w64 build of GCC (for example WinLibs) and put its `bin` folder on your `PATH`. GitHub runs them on every change to the code and before every release (`.github/workflows/tests.yml`).

When a service changes what it sends, add a trimmed copy of the new reply to `test/test_parsers/test_parsers.cpp` before changing the parser.

### Making a release

Pushing a version tag to GitHub builds the release and updates the browser installer (`.github/workflows/release.yml`):

```
git tag v1.2.0
git push fork v1.2.0
```

GitHub Actions builds the lowmem firmware for both display chips with `tools/build_release.sh`, attaches the four `.bin` files to a GitHub release for the tag, and pushes the installer page (`site/index.html`) and the firmware to the `gh-pages` branch. After the first release, turn on GitHub Pages once: **Settings > Pages**, *Deploy from a branch*, `gh-pages`, `/ (root)`.

To try it without releasing, run the **Release** workflow by hand from the Actions tab: the files are kept as a download on the run's page. The first run takes about 15 minutes while it compiles the framework; later ones reuse it.

## 8. First Boot and WiFi Setup

On the first boot, Ghostlight has no WiFi saved, so it opens its own setup network. The screen shows these steps:

1. On your phone or laptop, join the WiFi network **Ghostlight-Setup**
2. A setup page should open by itself. If it does not, open **http://192.168.4.1** in a browser
3. Pick your WiFi network, enter its password and press **Save**

Ghostlight then connects, syncs the time, fetches the weather and starts its web interface. If nobody uses the setup network for 3 minutes, it closes and Ghostlight starts without WiFi.

Later boots connect to the saved network straight away. If that network is unavailable (for example, the router is still starting after a power cut), Ghostlight starts anyway and keeps retrying every minute.

### Changing WiFi network later

- **From the device:** open the **Status** page. When WiFi is not connected, the IP card says *Tap here for WiFi setup*. Tap it to open the setup network again.
- **From the browser:** in the web interface, open **Network and updates** and press **Forget WiFi and restart**. Ghostlight restarts into setup mode.

While the setup network is open, the rest of Ghostlight is paused until you save a network or it times out.

You can also open the Serial Monitor to check boot messages:

**Tools > Serial Monitor**

The local IP address is printed there once WiFi connects.

## 9. Open the Web Interface

Once the ESP32 is connected to your network, open **http://ghostlight.local** in your browser. If that name does not work on your network, use the IP address shown on the Status page.

From the browser interface, you can adjust things like:

- Accent colors and theme
- Text colors
- Units for temperature and wind, date format, and 12-hour or 24-hour clock
- Time zone
- Timer presets
- Weather location
- Notes
- Nickname
- Alert behavior
- The widget screens (below)
- The connections to your printer and servers, and the custom widgets (section 12)

When a device password is set (section 10), saving the settings asks for it: username **admin** and the device password.

### Widget screens

Ghostlight has up to four widget screens. Each has three rows, and each row holds either two widgets or one full-width widget (the clock and the wide printer widget). On a new install, screen 1 is the clock with four widgets and screen 2 is the weather.

On Ghostlight, tap **Home** in the nav bar, or tap the title bar, to go to the next screen. The dots above the nav bar show which screen you're on. Screens with no widgets are skipped. When the screen you're on has no clock widget, a small clock shows in the title bar instead. Under **General**, **Switch screens automatically** cycles through them, pausing for 30 seconds after you touch the screen.

The widgets: clock, week number, timer (tap it to start one), rain, outdoor temperature, Kp index, UV index, wind, next sunrise or sunset, AI usage (small or full width, section 11), moon phase, 3D printer (small or full width), server load, VMs/containers and storage (small or full width), ad blocker, disk health, downloads and four custom widgets (section 12), and PC stats (section 11).

### History graphs

Tap a weather, Kp, server load, PC stats, ad blocker, downloads or custom widget to switch it to a graph; tap again to switch back. Ghostlight remembers which widgets show graphs.

- **Outdoor, wind, rain and UV:** the last 24 hours and the next 12. The dotted line is now; the forecast part is dimmed
- **Kp index:** the last 48 hours, in 3-hour steps. The dotted line is Kp 5, where a geomagnetic storm starts
- **Server load:** CPU and RAM over the last hour
- **PC stats:** CPU and GPU load over the last hour
- **Ad blocker:** the share of queries blocked in each hour of the last 24 hours
- **Downloads:** the download speed in MB/s over the last hour, averaged over each 30 seconds
- **Custom widgets:** the number over the last hour, one point every 30 seconds

Ghostlight collects the server, PC, download and custom history itself, so after a restart those graphs fill in from the right. Time when the server or PC couldn't be reached shows as a gap.

### Endpoints for scripts

- `GET /api/info`: which firmware is running (`build` is the start of the firmware file's SHA-256), whether an update is still on probation, free memory, the latest weather and Kp values, the printer, server, ad blocker, download, PC, custom widget and Agile status, each screen's widgets (`*` marks one showing its graph), and `diagnostics`: the background task's and the screen loop's unused stack at their deepest, and the largest printer message so far
- `GET /api/widget?type=moon`: draws one widget as a BMP image, as it would look right now. The keys are `clock`, `week`, `timer`, `rain`, `outdoor`, `kp`, `uv`, `wind`, `sun`, `ai`, `moon`, `printer`, `printerwide`, `pvenode`, `pveguests`, `pvestorage`, `pvestoragewide`, `pc`, `pihole` (the ad blocker), `disks`, `downloads` and `custom1` to `custom4`. Add `&graph=1` to see a widget's graph, and `&demo=1` to the printer widgets to see how they look during a print. `type=energy&part=0` draws the Energy page's top card, `part=1` and `part=2` the two halves of its chart, and `part=3` the carbon strip (add `&demo=1` for sample prices)
- `POST /api/custom`: sends a number or a short text to a custom widget (section 12)
- `GET /api/trace`: a plain text table for troubleshooting memory or connection problems. It lists the start-up steps, every web request with the memory that was free at the time, and every failed request, failed memory allocation and card that couldn't be drawn. Failures also go to the serial log. Only host names are recorded, never full addresses, as those can contain API keys
- `GET /api/screen`: a screenshot of the whole screen as a BMP image. The display can't be read back, so Ghostlight draws the page again off-screen, which takes a second or two and makes the screen redraw once afterwards. Add `?screen=2` for a widget screen, `?page=notes` (or `home`, `status`, `energy`) for a page, or `?overlay=timer` / `?overlay=alert` to see the timer menu or a sample pop-up

## 10. Firmware Updates Over WiFi (OTA)

After the first USB upload, you can install new versions without a cable. Updates are **off** until you set a device password.

### Set a device password

1. In the web interface, open **Network and updates**
2. Under **Device password**, enter a password of at least 8 characters twice and press **Save password**

The same password protects **Forget WiFi**. To change or remove it later, you need the current one.

### Option A: upload from the browser

1. Download the `-update.bin` file for your display from the [releases page](https://github.com/jgaynon/Ghostlight/releases). Or, to install your own build, choose **Sketch > Export Compiled Binary** in Arduino IDE: the `.bin` file is saved in a `build` folder next to the sketch
2. In the web interface, press **Upload firmware (.bin)** (or open `http://ghostlight.local/update`)
3. Log in with username **admin** and your device password
4. Choose the `.bin` file and press **Upload and install**

Ghostlight shows the progress on screen and restarts when it is done. Your settings and WiFi are kept.

### Option B: upload straight from Arduino IDE

1. Make sure your computer and Ghostlight are on the same network
2. Under **Tools > Port**, pick the network port named **ghostlight** (it can take a minute to appear)
3. Click **Upload** and enter your device password when asked

### Option C: install automatically when a new build appears

The usage script from section 11 can also install firmware for you. Add `--firmware` with the path of a `.bin` file:

```
python tools/ghostlight_usage.py push --host ghostlight.local --watch 60 --firmware firmware/ghostlight.bin
```

With PlatformIO, the file to use is `.pio/build/cyd/firmware.bin`.

Whenever that file changes, the script uploads it to Ghostlight and waits for it to restart. It needs the device password in the `GHOSTLIGHT_PASSWORD` environment variable. The first file it sees is assumed to be installed already. Each attempt is recorded in `~/.ghostlight/firmware_status.json`, and `http://ghostlight.local/api/info` shows which build is running.

### If an update goes wrong

A new firmware has to rejoin WiFi and stay up for 30 seconds before Ghostlight keeps it. If it crashes or restarts before then, Ghostlight goes back to the previous firmware by itself. Until it is confirmed, `/api/info` shows `"ota_state":"pending"`. A firmware that hangs without restarting isn't caught, so unplug it once to trigger the rollback.

## 11. AI Usage Widget

The **AI usage** Home widget shows how much of your Claude, ChatGPT, OpenCode Go and Antigravity plan limits you have used. Each service has a bar for the 5-hour window and a thinner bar for the weekly window (for Antigravity, see below). The bar turns yellow at 70% and red at 90%.

The small widget shows two services. **AI usage (full width)** shows up to four, two in each half, and counts down to when each service's 5-hour window resets (for example `4h52m`). A service that hasn't been used yet in its window has no reset time to show.

Ghostlight can't look these numbers up by itself, so a small script on your PC sends them: [tools/ghostlight_usage.py](tools/ghostlight_usage.py). It only needs Python 3.

**None of these sources are official APIs.** They're what other usage monitors use, and they may change or stop working without notice.

- **Claude:** the script asks Anthropic's usage endpoint, which gives the same numbers as **Settings > Usage** in the Claude apps and covers all your Claude use, desktop apps included. It borrows the login that the Claude Code terminal app saves in `~/.claude/.credentials.json`, read-only. That login expires after about an hour unless Claude Code renews it, and the script deliberately doesn't renew it itself: renewing from outside logs Claude Code out. **So the Claude numbers only update while that login is fresh**, which means running `claude` in a terminal now and then. The script checks at most every 3 minutes, because the endpoint blocks frequent checks
- **ChatGPT:** the script asks the Codex app's built-in local server for your plan's Codex limits, using Codex's own login (the script never sees it). This shows Codex limits only: ChatGPT chat limits aren't available anywhere. If the Codex app isn't installed, it falls back to Codex logs in `~/.codex/sessions`
- **OpenCode Go:** the script asks opencode.ai for your Go plan's usage, with the login OpenCode saved when you signed in (`opencode auth login`), read-only. It shows the 5-hour and weekly limits; the monthly one isn't shown. OpenCode Zen is pay-as-you-go, with no limits to show
- **Antigravity:** the script asks Google for the model quotas that Antigravity shows, with the Google login the Antigravity CLI saved, read-only. The main bar is the Gemini models and the thin bar the other models (Claude and GPT); both reset every 5 hours. Antigravity has no weekly figure to show. **That login lasts an hour and is only renewed while Antigravity runs**, so when it's closed the widget keeps the last reading until those 5 hours are up, then shows 0%. It also finds the login that apps like T3 Code keep for their Antigravity sessions

Nothing is sent to Ghostlight except the percentages.

The script sends only the services it finds on your PC, in the order Claude, ChatGPT, OpenCode, Antigravity. With just one, the widget gives it the whole card. `--ai` chooses for yourself, as a list from `claude,chatgpt,opencode,antigravity` (for example `--ai claude,antigravity` to fill the small widget with those two), and `--ai none` sends no AI usage at all, if you only want the PC stats below.

### Setup

1. In the Ghostlight web interface, pick **AI usage** (or **AI usage (full width)** for more than two services) for one of the Home slots under **Widget Customization**
2. For Claude, install the [Claude Code terminal app](https://code.claude.com) and run `claude` once to log in
3. Check what would be sent:

   ```
   python tools/ghostlight_usage.py push --dry-run
   ```

4. Start sending, once a minute:

   ```
   python tools/ghostlight_usage.py push --host ghostlight.local --watch 60
   ```

   If you set a device password, add `--password YOURPASSWORD`, or set the `GHOSTLIGHT_PASSWORD` environment variable instead so it doesn't end up in your shell history

To start it automatically on Windows, create a Task Scheduler task that runs at log on with `pythonw` and the same arguments. On Linux, use a systemd user service, and on a Mac a launch agent.

`pythonw` has no console, so Python throws away everything the script prints. Add `--log-file` so there is a record to look at when something stops working:

```
pythonw tools/ghostlight_usage.py push --host ghostlight.local --watch 60 --log-file C:\Users\YOU\.ghostlight\push.log
```

Without that option the script writes to `~/.ghostlight/push.log` by itself whenever it finds no console. The file keeps the newest 512 KB plus one older copy, so it can't fill your disk. It shows each push, every service that couldn't be read and each firmware update attempt.

Two more things worth setting on the task:

- **A repeating trigger** (every 5 minutes, with "If the task is already running: do not start a new instance"). The script is meant to run forever, so a repeat that finds nothing running means it crashed, and this brings it back without waiting for the next log on.
- **"Stop the task if it is no longer idle" off** in the task's Conditions tab, so the scheduler never ends it when the PC wakes up.

### What the widget shows

- `--` for a service means there is no data. The script says why in its output (or its log file), usually an expired login: for Claude run `claude` to renew it, for Antigravity open it
- If one service can't be read, the others keep updating and that one keeps its last reading, so a single broken source no longer freezes the whole widget
- The last good reading of each service is kept in `~/.ghostlight/<service>_last.json`, so restarting the script (at log on, for instance) doesn't blank the widget while it asks the services again
- Optional: if you use Claude Code in a terminal, it can also feed the widget through its status line. Add `"statusLine": {"type": "command", "command": "python C:/path/to/tools/ghostlight_usage.py statusline"}` to `~/.claude/settings.json`. The script uses whichever reading is newer
- When a window's reset time passes, it drops to 0% until you use that service again
- **AI usage (old)** with dimmed values means nothing has arrived for 15 minutes: check that the push script is running
- You can also send your own numbers: `POST /api/usage` with `{"rows":[{"label":"Name","percent":50,"percent2":20,"resets_in":7200}]}` (`resets_in` is the seconds until the main window resets, and is optional). `GET /api/usage` shows what Ghostlight has

### PC stats widget

While it runs with `--watch`, the same script also sends your PC's CPU and GPU load and temperature and its RAM use, every 3 seconds (change it with `--pc-interval`, or turn it off with `--pc-interval 0`). Add **PC stats** to a screen to see them.

- It works on Windows, Linux and macOS, with the differences below
- **Windows:** temperatures come from [LibreHardwareMonitor](https://github.com/LibreHardwareMonitor/LibreHardwareMonitor): run it, and turn on **Options > Remote Web Server** (port 8085)
  - Without it, the widget still shows CPU load and RAM (from Windows), and GPU load and temperature if you have an NVIDIA graphics card
- **Linux:** load, RAM and temperatures come from the system itself, and the GPU's from `nvidia-smi` or the AMD driver
- **macOS:** CPU load and RAM only
- **Offline** means nothing has arrived for 90 seconds: the PC is off or asleep, or the script isn't running
- You can send your own numbers too: `POST /api/pc` with `{"name":"PC","cpu":14,"cpu_temp":62,"gpu":10,"gpu_temp":50,"ram":37}`

### Now playing (Music page)

While the script runs with `--watch` on Windows, it also sends what this PC is playing, Spotify first (any app that shows in the Windows volume flyout's media controls works, such as browsers and Media Player). A **Music** button appears in the nav bar while something is playing. The page shows the album art, title, artist and album, a progress bar (when the app reports the length), and previous / play-pause / next buttons, which Ghostlight hands back to the script within a few seconds.

- It reads the Windows media session through Windows PowerShell, so nothing needs installing, but it only sees playback on this PC: Spotify playing on your phone won't show
- Spotify sometimes drops out of the Windows media controls while it keeps playing (after running for a long time or after a sleep). The script then reads the track from Spotify's window title and sends the buttons straight to Spotify's window, so it still works, but without album art, album or progress. Restarting Spotify brings them back
- Song titles are shown in plain letters (accents are dropped; other scripts show as ?), as the display font has no others
- Turn it off with `--no-media`. The device side is `POST /api/media` (JSON) and `POST /api/media/art` (80x80 RGB565)

## 12. Printer, Home Server and Custom Widgets

Ghostlight talks to these devices directly over your network, so it doesn't need your PC. Set them up in the web interface under **Integrations**, then add their widgets to a screen. Where there is a choice of service, pick yours first: the widgets are the same for all of them.

| Widgets | Works with |
|---|---|
| 3D printer | Bambu Lab, Klipper, OctoPrint |
| Server load, VMs/containers, storage | Proxmox VE, Glances |
| Ad blocker | Pi-hole v6, AdGuard Home |
| Disk health | Scrutiny |
| Downloads | SABnzbd, qBittorrent, Transmission |
| Custom 1 to 4 | Anything that answers with JSON or can send a web request |

Passwords, keys and access codes are stored on Ghostlight and never shown on the page again: to change one, type the new value; to keep it, leave the field empty. Switching to another service forgets the old one's.

### Bambu Lab 3D printer (A1, P1, X1)

1. On the printer's screen, find its **IP address**, **serial number** and **LAN access code** in the settings
2. Under **Integrations > 3D printer**, choose **Bambu Lab**, enter them and save
3. Add **3D printer** or **3D printer (full width)** to a screen

The widget shows the progress, time left, layer and temperatures while printing, and Idle, Done or Failed otherwise. When a print finishes or fails, Ghostlight shows a pop-up (and flashes the screen if **Flash screen when timer ends** is on).

If the status says **Access code refused** or **Can't connect**, check the access code, then turn on **LAN Only mode** and **Developer mode** in the printer's network settings: newer printer firmware only lets other apps connect with those on. **Printer offline** means the printer is off or the IP address is wrong. Give the printer a fixed IP address in your router so it doesn't change.

### Klipper (Mainsail, Fluidd)

Under **Integrations > 3D printer**, choose **Klipper** and enter the address you use for Mainsail or Fluidd, for example `192.168.1.50`. If that doesn't work, use Moonraker's own address, with port 7125: `192.168.1.50:7125`. The API key is only needed if Moonraker asks for one, which **API key refused** tells you.

The time left is the slicer's estimate minus the time spent printing. The layer only shows if your slicer sends it to Klipper (`SET_PRINT_STATS_INFO`).

### OctoPrint

1. In OctoPrint, go to **Settings > Application Keys**, enter `Ghostlight` and generate a key
2. Under **Integrations > 3D printer**, choose **OctoPrint** and enter OctoPrint's address and the key

**Printer offline** means OctoPrint is running but isn't connected to the printer. OctoPrint doesn't know about layers, so the widget doesn't show them.

### Proxmox VE

1. In the Proxmox web interface, go to **Datacenter > Permissions > API Tokens** and add a token, for example `ghostlight` for `root@pam`. Copy the secret: Proxmox only shows it once
2. Give the token read-only access: under **Datacenter > Permissions**, add an **API Token Permission** for path `/`, your token, role **PVEAuditor**
3. Under **Integrations > Server**, choose **Proxmox VE** and enter the address (for example `192.168.1.10:8006`), the token ID (for example `root@pam!ghostlight`) and the secret. Leave **Node** empty unless you have more than one
4. Add the server widgets to a screen:
   - **Server load**: CPU and RAM use, and uptime
   - **Server VMs/containers**: how many are running, out of all of them (templates aren't counted)
   - **Server storage**: one storage's use. It shows the fullest storage on the node, or the one you pick under **Storage widget shows** (save the Proxmox details first so the list fills in)
   - **Server storage (full width)**: the three fullest storages, each with a bar

Ghostlight checks every 30 seconds. **Token refused** means the token ID or secret is wrong; **No permission** means step 2 is missing.

Ghostlight also checks the node's ZFS pools every 5 minutes. If a pool stops being ONLINE (for example DEGRADED after a disk fails), it shows a pop-up and the server load widget shows **ZFS!** in red until the pool is healthy again. A pool that is already unhealthy when Ghostlight starts also gets a pop-up.

### Glances (any other server)

[Glances](https://nicolargo.github.io/glances/) runs on Linux, macOS and Windows, so it covers servers without Proxmox: a NAS, a Raspberry Pi or a plain Docker host.

1. On the server, run `glances -w` (its web server needs `pip install "glances[web]"`), or use its Docker image with `GLANCES_OPT=-w`. Versions 3 and 4 both work
2. Under **Integrations > Server**, choose **Glances** and enter the address with port 61208, for example `192.168.1.10:61208`. Fill in the user name and password only if you set a password in Glances
3. Add the server widgets above. **Server VMs/containers** shows the Docker and Podman containers, and the storage widgets show the file systems

### Pi-hole

1. Under **Integrations > Ad blocker**, choose **Pi-hole v6** and enter your Pi-hole's address, for example `192.168.1.2`
2. If your Pi-hole has a password, create an app password in Pi-hole under **Settings > Web interface / API** (switch the page to **Expert** to see it) and enter that. Leave the field empty if Pi-hole has no password
3. Add **Ad blocker** to a screen

The widget shows the share of queries blocked in the last 24 hours and how many, with a green dot while blocking is on. When blocking is switched off it shows **Off** in red. Ghostlight checks every 30 seconds. It needs Pi-hole v6; **Not Pi-hole v6** means an older version. **Password needed** means Pi-hole has a password and none is entered.

### AdGuard Home

Under **Integrations > Ad blocker**, choose **AdGuard Home** and enter its address (for example `192.168.1.2:3000`) and the user name and password of its web page. The widget covers the period set in AdGuard Home under **Settings > General settings > Statistics configuration**, 24 hours by default. With a longer period, each bar in the graph is a day.

### Disk health (Scrutiny)

If you run [Scrutiny](https://github.com/AnalogJ/scrutiny), enter the address of its web interface (for example `192.168.1.20:8080`) under **Integrations > Disk health**, then add **Disk health** to a screen. It shows how many drives pass (**12 OK**) and the hottest drive's temperature (**Max 36C (sdi)**), or **1 failing** in red with the drive names. When a drive starts failing, Ghostlight shows a pop-up. Ghostlight checks every 10 minutes; Scrutiny itself only updates as often as its collector runs.

### Downloads (SABnzbd, qBittorrent or Transmission)

Under **Integrations > Downloads**, choose the program and enter its address:

- **SABnzbd:** for example `192.168.1.30:8080`, and the API key from SABnzbd's **Config > General > Security**
- **qBittorrent:** the address, user name and password of its web interface. Leave the login empty if qBittorrent skips it for your network (**Bypass authentication for clients in whitelisted IP subnets**)
- **Transmission:** for example `192.168.1.30:9091`, and the login if you set one. Transmission also has to allow Ghostlight's address (`rpc-whitelist`)

Then add **Downloads** to a screen. It shows the download speed (or **Idle** or **Paused**), how many jobs are queued (top right), a progress bar for the job downloading now, the time left and the size left. When the folder for completed downloads has less than 20 GB free, the size left is replaced by the free space, in yellow (red below 5 GB). Ghostlight checks every 10 seconds. Tap the widget for a graph of the speed over the last hour.

Every 2 minutes Ghostlight also checks for failed downloads, and shows a pop-up when there is a new one. Failures from before Ghostlight started don't pop up.

For torrents, only the ones downloading or waiting to download count: paused and finished ones are left out, and the bar follows the fastest one. Torrents that stopped with an error count as failed. The free space isn't shown for qBittorrent.

### Custom widgets

Four widgets can show any number or short text, under **Custom widgets** on the web page. Give each a name and unit, and get its value in one of two ways. Then add **Custom 1** to **Custom 4** to a screen.

**Ghostlight fetches it.** Enter an address that answers with JSON, and say where the value is: names and positions separated by dots. For example, in `{"data":[{"value":21.5}]}` the value is at `data.0.value`. Positions count from 0, and `-1` is the last one. Leave it empty if the reply is just a number.

| Source | Address | Where the value is | Key |
|---|---|---|---|
| Home Assistant | `192.168.1.5:8123/api/states/sensor.solar_power` | `state` | A long-lived access token, from your Home Assistant profile under **Security** |
| Prometheus | `192.168.1.5:9090/api/v1/query?query=up` | `data.result.0.value.1` | |
| Uses a header | | | `X-Api-Key: yourkey` |

- The key is sent as a bearer token, unless you write it as `Header-Name: key` or `Basic ...`. Put it in the key field rather than the address: anyone on your network can read the address on the web page
- **Full bar at** adds a progress bar: the number that fills it
- **Decimals** on **Automatic** shortens large numbers, for example 1.2M

**You send it.** Leave the address empty, and send the value from a script or an automation:

```
curl -u admin:YOURPASSWORD -d widget=1 -d value=23.4 -d unit=kWh -d name=Solar http://ghostlight.local/api/custom
```

Leave out `-u admin:YOURPASSWORD` if Ghostlight has no device password. JSON works too, with the header `Content-Type: application/json`:

```json
{"widget": 1, "value": 23.4, "unit": "kWh", "name": "Solar", "detail": "today", "percent": 60, "ttl": 1800}
```

Only `widget` and `value` are needed. `detail` is a line of text under the value, `percent` draws a bar, and `ttl` is how many seconds the value stays current (1 hour if you leave it out). After that it's dimmed, with **No update**. Sent values are forgotten when Ghostlight restarts.

In Home Assistant, this sends a value whenever an automation calls `rest_command.ghostlight`:

```yaml
rest_command:
  ghostlight:
    url: http://ghostlight.local/api/custom
    method: post
    username: admin
    password: !secret ghostlight_password
    content_type: application/json
    payload: >-
      {"widget": 1, "name": "Solar", "unit": "W", "value": "{{ states('sensor.solar_power') }}"}
```

**Offline**, **Login refused**, **Not found**, **Reply isn't JSON** and **No value there** say what went wrong with an address. After a failure Ghostlight waits longer before each new try, up to 10 minutes; saving the settings tries again at once.

## 13. Energy Page (Octopus Agile)

If you're on Octopus Energy's Agile tariff in the UK, Ghostlight can show its half-hourly electricity prices. They come from Octopus's public price list, so no account details are needed.

1. Under **Integrations > Octopus Agile**, choose your region. It's the region on your bill; you can also find it by entering your postcode on Octopus's website
2. Leave **Product code** empty unless Octopus moves you to a newer Agile tariff: then enter the code shown for it (it looks like `AGILE-24-10-01`)
3. Save. An **Energy** button appears in the nav bar

The Energy page shows:

- **Now:** the price for this half hour, until when it lasts, and the next price with the difference
- **Cheapest 2 hours:** the cheapest two hours in a row from now on, with the average price. It's underlined in green on the chart
- **The chart:** every price from now until the last one published. Tomorrow's prices usually appear around 4 pm
- **Grid:** the electricity grid's carbon intensity in your region right now (grams of CO2 per kWh, coloured from very low to very high), and when the greenest two hours start. This comes from the National Grid's [Carbon Intensity API](https://carbonintensity.org.uk) and updates every 30 minutes

Prices are coloured: blue when Octopus pays you to use electricity, then green under 15p, yellow under 25p, orange under 35p, and red from 35p. Ghostlight checks for new prices every 10 minutes. **Tariff not found** means the product code or region is wrong.

### Price pop-ups

Ghostlight can tell you about cheap electricity. Set this up under **Integrations > Octopus Agile**:

- **Pop up when new prices come out, and when the cheapest two hours start** (on by default): around 4 pm, when the next day's prices are published, a pop-up says when the cheapest two hours in a row are and their average price. Another one shows when they start
- **Alert price:** a pop-up shows when the price drops to this many pence or less, and until when it stays there. It starts at 0, which means only when electricity is free or you're paid to use it. Agile prices change a lot through the year, so look at the chart for a few days before choosing a number. Leave it empty to turn it off
- **Quiet from / until** (10 pm to 7 am by default): no price pop-ups between these times. If electricity is still cheap when they end, the pop-up shows then. Choose the same time twice for no quiet hours

The cheapest hours are often in the middle of the night, so with quiet hours on, the 4 pm pop-up is usually the one to act on. Pop-ups close after a minute and stay in the event log. Prices that were already out when Ghostlight started aren't announced.

## 14. Troubleshooting

### The display stays black or white

- Your board may have the other display chip. Install again and pick **ILI9341** in the browser installer, or uncomment `#define GHOSTLIGHT_ILI9341` in `User_Setup.h` and build again
- Check the TFT_eSPI `User_Setup.h`
- Confirm the correct display driver is selected
- Verify that the board is receiving power

### The display works, but colors or rotation are wrong

- Check the TFT_eSPI configuration
- Verify display driver and pin mapping
- Confirm rotation settings in the code

### Touch does not work correctly

- Check touch wiring and controller support
- Verify rotation and calibration values

### Compile error: 'VSPI_HOST' was not declared

- ESP32 board package 4.x removed a name that TFT_eSPI 2.5.x still uses. The `User_Setup.h` in this repo includes a fix: make sure it is the one inside your TFT_eSPI library folder

### Upload fails

- Make sure the correct COM port is selected
- Try another USB cable, and plug it straight into the PC rather than a hub
- Hold the **BOOT** button during upload if needed
- "Wrong boot mode detected (0x13)" means the board didn't enter download mode by itself. Hold **BOOT**, tap **RST**, release **BOOT**, then upload. Once Ghostlight is running, use WiFi updates (section 10) instead

### WiFi does not connect

- Open the setup network again from the Status page and re-enter the password
- Make sure the network is in range. The ESP32 only supports 2.4 GHz WiFi, not 5 GHz
- Check the Serial Monitor for connection messages

### The Ghostlight-Setup page does not open

- Some phones stay on mobile data when a WiFi network has no internet. Turn mobile data off, or open **http://192.168.4.1** by hand

### Firmware update fails or the network port does not appear

- Make sure a device password is set (updates are off without one)
- Check that the partition scheme has "OTA" in its name. If the board was first flashed with a scheme without OTA, upload once more by USB with the right scheme
- "Not enough space" means the firmware is bigger than the app partition. Use **Minimal SPIFFS (1.9MB APP with OTA)**
- If **ghostlight.local** does not resolve, use the IP address from the Status page instead

### PlatformIO says "MSys/Mingw is not supported"

- The ESP32 tool installer doesn't run in Git Bash. Run `pio run` from PowerShell, Command Prompt or VS Code instead

### Time or weather does not update

- Confirm WiFi is connected
- Check that the location values are valid
- Verify that API requests are not being blocked

### Look and burn-in protection

Under **Theme and color**, the **Neon** theme pairs best with the **Neon cyan**, **Magenta** or **Acid** accents: card outlines take a dim version of the accent. **Background** adds a faint grid of dots or scanlines behind the cards. Under **Settings**, **Burn-in protection** (on by default) moves the whole picture by up to 2 pixels every 3 minutes. At start-up Ghostlight shows each boot step and then each configured service as it comes online (tap to skip). `GET /api/screen` accepts `theme=`, `accent=`, `text=` and `pattern=0..2` to try a look without saving it, and `overlay=boot` for the boot screen (`overlay=rain` for the screensaver, `page=log` and `page=music` for those pages, `overlay=log` for the event log with example events).

### Event log

Tap **Status** in the nav bar again, or the **Uptime** card, for the event log: the last 40 things that happened, newest first, such as pop-ups (print finished, failing disk, failed download...), WiFi dropping and coming back, the server going offline, prints starting, firmware updates, and every start with its reason (power on, restart, crash, watchdog, low power). Long entries wrap onto more lines. The dot shows what kind of event it is: the accent colour for good news (print finished, back online), yellow for a warning, red for a problem and grey for the rest. Tap the top or bottom half of the list for newer or older events.

The log survives restarts, firmware updates and power cuts: new events are copied to flash within about 10 seconds, so only the last few seconds before a power cut can be missing.

### Screensaver

Under **Settings > General**, **Screensaver** shows hex "digital rain" in the accent colour after 2 to 30 minutes without a touch (off by default). Tap to go back; a pop-up interrupts it too. Auto sleep still dims and turns the screen off as usual.

### Fonts

The screen uses anti-aliased fonts made from Chakra Petch (SIL Open Font License 1.1, see `src/fonts_OFL.txt`) in four sizes: 12 px for small labels, 15 px for most text, 24 px for big values and page titles, and 46 px for the Energy price. They are stored in flash as `src/ui_fonts.cpp`, which `tools/make_fonts.py` generates from the TrueType files in `tools/fonts/` (it needs Python with Pillow; edit the sizes or the characters at the top of the script, or point it at another font). `User_Setup.h` must keep `#define SMOOTH_FONT`.

## Final Notes

Ghostlight is designed to be easy to customize, but exact setup details may vary depending on your ESP32 touchscreen board version.

For most users, the **TFT_eSPI `User_Setup.h` configuration is the most important part** of the installation.

Once that is correct, the rest of the setup is usually straightforward.
