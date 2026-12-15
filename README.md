<p align="center">
  <img src="docs/banner.png" alt="Ghostlight: a tiny dashboard for your desk" width="100%">
</p>

<p align="center">
  <a href="#what-you-need"><img alt="Board: ESP32-2432S028R" src="https://img.shields.io/badge/board-ESP32--2432S028R-00c8d7?style=flat-square&labelColor=0b1220"></a>
  <a href="https://jgaynon.github.io/Ghostlight/"><img alt="Install from your browser" src="https://img.shields.io/badge/install-from%20your%20browser-ff2bd6?style=flat-square&labelColor=0b1220"></a>
  <a href="SETUP_GUIDE.md#building-with-platformio"><img alt="Built with PlatformIO" src="https://img.shields.io/badge/built%20with-PlatformIO-00c8d7?style=flat-square&labelColor=0b1220"></a>
  <a href="SETUP_GUIDE.md#10-firmware-updates-over-wifi-ota"><img alt="Updates over WiFi" src="https://img.shields.io/badge/updates-over%20WiFi-ff2bd6?style=flat-square&labelColor=0b1220"></a>
  <a href="LICENSE"><img alt="Licence: MIT" src="https://img.shields.io/badge/licence-MIT-00c8d7?style=flat-square&labelColor=0b1220"></a>
</p>

<p align="center">
  <a href="#getting-started"><b>Getting started</b></a> &nbsp;·&nbsp;
  <a href="#what-it-can-do"><b>What it can do</b></a> &nbsp;·&nbsp;
  <a href="#make-it-yours"><b>Make it yours</b></a> &nbsp;·&nbsp;
  <a href="SETUP_GUIDE.md"><b>Setup guide</b></a>
</p>

Ghostlight turns a cheap ESP32 touchscreen into a small dashboard for your desk. It shows the time and weather, and can keep an eye on your 3D printer, home server, PC and electricity prices. You set it up from a web page on your own network, so there's normally no code to edit.

![Four Ghostlight screens: the clock and weather; a 3D printer, home server, ad blocker, custom solar widget and downloads; electricity prices; and the music player](docs/screens.png)

<p align="center"><sub>Real screenshots from the device, filled with made-up data.</sub></p>

## What it can do

**Widgets.** Arrange them on up to four screens. Many of them turn into a history graph when you tap them.

| Type | Widgets |
|---|---|
| **Everyday** | Clock, week number, focus timer, AI usage (Claude, ChatGPT/Codex, OpenCode Go and Antigravity plan limits) |
| **Weather and sky** | Temperature, rain, wind, UV, sunrise and sunset, moon phase, Kp index (geomagnetic activity) |
| **3D printer** | Progress, time left, layer and temperatures, from Bambu Lab, Klipper or OctoPrint |
| **Home server** | Load, containers and storage (Proxmox or Glances), ad blocker (Pi-hole or AdGuard Home), disk health (Scrutiny), downloads (SABnzbd, qBittorrent or Transmission) |
| **PC** | CPU, GPU and RAM use, and temperatures |
| **Your own** | Four widgets for any number or short text, fetched from an address (Home Assistant, Prometheus, your own script) or sent to Ghostlight |

**Pages**

- **Notes:** a note you write on the web page
- **Status and event log:** the connection details, and the last 40 things that happened
- **Energy:** half-hourly Octopus Agile electricity prices (UK), the cheapest two hours, and the grid's carbon intensity
- **Music:** what your Windows PC is playing, with album art and previous, play/pause and next buttons

**Pop-ups** when a print finishes or fails, a disk or ZFS pool has a problem, a download fails, or electricity is cheap.

**Also:** a digital-rain screensaver, burn-in protection, and updates over WiFi that go back to the previous version if the new one crashes.

![Four more Ghostlight screens: history graphs, the focus timer menu, the start-up screen and the digital-rain screensaver](docs/screens-more.png)

## Make it yours

Choose from 11 themes and 15 accent colours, add a faint grid or scanlines behind the cards, and put any widget on any screen. It's all on the web page.

![Ghostlight in four colour schemes: neon with magenta, neon with acid green, coffee with amber, and forest with mint](docs/themes.png)

## What you need

- An **ESP32-2432S028R** board, often sold as the "Cheap Yellow Display" (2.8 inch, 320 x 240, touch)
- A USB data cable for the first install
- A 2.4 GHz WiFi network

Everything else is optional. The printer and home server widgets connect over your own network. AI usage, PC stats and the Music page need a small Python script running on your PC (Windows, Linux or macOS; music is Windows only).

## Getting started

1. Open the **[browser installer](https://jgaynon.github.io/Ghostlight/)** in Chrome or Edge, connect the board by USB and press **Install**
2. Join the **Ghostlight-Setup** WiFi network from your phone and choose your own network
3. Open **http://ghostlight.local** to choose widgets and change settings

If the colours are wrong or the screen stays blank, your board may have the other display chip: install again and pick **ILI9341**.

To build it yourself instead, install [PlatformIO](https://platformio.org/install), download this repository, connect the board and run `pio run -t upload` in the project folder (on Windows, use PowerShell rather than Git Bash). For an ILI9341 display, uncomment `#define GHOSTLIGHT_ILI9341` near the top of `User_Setup.h` first.

Until you set a **device password** on the web page, anyone on your network can change Ghostlight's settings. Setting one also turns on updates over WiFi.

## Setup guide

The [setup guide](SETUP_GUIDE.md) covers everything in detail:

- [Installing from your browser](SETUP_GUIDE.md#installing-from-your-browser)
- [Building with PlatformIO](SETUP_GUIDE.md#building-with-platformio), or with [Arduino IDE](SETUP_GUIDE.md#1-install-esp32-board-support)
- [Building with more free memory](SETUP_GUIDE.md#building-with-more-free-memory), recommended if you connect a printer
- [Widget screens](SETUP_GUIDE.md#widget-screens)
- [Updates over WiFi](SETUP_GUIDE.md#10-firmware-updates-over-wifi-ota)
- [AI usage, PC stats and music](SETUP_GUIDE.md#11-ai-usage-widget)
- [Printer, home server and custom widgets](SETUP_GUIDE.md#12-printer-home-server-and-custom-widgets)
- [Electricity prices](SETUP_GUIDE.md#13-energy-page-octopus-agile)
- [Endpoints for scripts](SETUP_GUIDE.md#endpoints-for-scripts)
- [Troubleshooting](SETUP_GUIDE.md#14-troubleshooting)

## Credits and licence

Ghostlight began as a fork of [Deskbuddy](https://github.com/LextZip/Deskbuddy) by [LextZip](https://github.com/LextZip), and has its own name now that it has grown in a different direction. Both are released under the [MIT licence](LICENSE).

Coming from Deskbuddy? Your settings are kept; the [setup guide](SETUP_GUIDE.md) says what else changes.

- Weather: [Open-Meteo](https://open-meteo.com)
- Kp index: [NOAA Space Weather Prediction Center](https://www.swpc.noaa.gov)
- Electricity prices: [Octopus Energy](https://octopus.energy)
- Carbon intensity: [Carbon Intensity API](https://carbonintensity.org.uk)
- Font: [Chakra Petch](src/fonts_OFL.txt), under the SIL Open Font License 1.1
