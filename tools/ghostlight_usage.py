#!/usr/bin/env python3
"""Send Claude, ChatGPT, OpenCode Go and Antigravity plan usage from this PC to
Ghostlight's "AI usage" widget,
and the PC's CPU, GPU and RAM use to its "PC stats" widget. Runs on Windows, Linux
and macOS with nothing but Python 3.

Data sources, best first. None of them are official APIs, so any may change:
  * Claude
      1. Anthropic's usage endpoint (api.anthropic.com/api/oauth/usage), the same
         numbers as Settings > Usage in the Claude apps. Uses the login token that
         Claude Code saved in ~/.claude/.credentials.json, read-only: this script
         never refreshes or rewrites it, because that would log Claude Code out.
         When the token has expired, run `claude` once to refresh it.
      2. The cache written by "statusline" mode, if Claude Code runs this script
         as its status line.
  * ChatGPT (Codex plan limits)
      1. The Codex app's local app-server (`codex app-server`), which uses Codex's
         own login. No tokens are read by this script.
      2. Codex session logs in ~/.codex/sessions.
  * OpenCode Go
      opencode.ai's usage endpoint (opencode.ai/zen/go/v1/usage), with the login
      OpenCode saved: its opencode.db (OpenCode 2) or auth.json (OpenCode 1), in
      ~/.local/share/opencode. Sends the 5-hour and weekly limits.
  * Antigravity
      Google's Cloud Code endpoint that the Antigravity app reads its model
      quotas from (cloudcode-pa.googleapis.com), with the Google login that the
      Antigravity CLI saved (antigravity-oauth-token), read-only. That login
      lasts an hour and is renewed only while Antigravity runs; after that the
      widget keeps the last reading until its window resets. Sends the Gemini models' 5-hour quota, with
      the other models (Claude, GPT) as the second bar.

Usage:
  python ghostlight_usage.py push --host ghostlight.local --watch 60
  python ghostlight_usage.py push --dry-run         # show what would be sent
  python ghostlight_usage.py push --ai none ...     # PC stats only
  python ghostlight_usage.py statusline            # as Claude Code's status line

Run with pythonw (a scheduled task, for instance) and there is no console, so Python
throws away everything printed. Add --log-file PATH to keep it instead; without the
option the script then writes to ~/.ghostlight/push.log by itself.

By default it sends the AI services it finds on this PC; --ai picks them by hand,
e.g. --ai claude,chatgpt,opencode,antigravity (in that order on the widget). The
small widget shows the first two; "AI usage (full width)" shows up to four.

The device password (if you set one on Ghostlight) is read from --password or the
GHOSTLIGHT_PASSWORD environment variable.

PC stats (every --pc-interval seconds, default 3; 0 = off). On Windows they come from
LibreHardwareMonitor's web server (Options > Remote Web Server, port 8085) when
it is running, which gives temperatures too. Without it, the script still sends
CPU load and RAM (from Windows) and the GPU from nvidia-smi if there is one.
On Linux they come from /proc and /sys, with the GPU from nvidia-smi or the AMD
driver. On macOS only CPU load and RAM are sent.

Now playing (Windows, with --watch; --no-media turns it off): what this PC is playing,
from the Windows media session (the one behind the volume flyout's media
controls), Spotify first. A small Windows PowerShell helper reads it, so
nothing needs installing. The album art is sent once per track, cut to 80x80.
Ghostlight's previous / play-pause / next buttons come back in its replies and
are carried out by the helper.

Firmware updates: with --firmware PATH (and --watch), the script also installs
PATH on Ghostlight over WiFi whenever that file changes, so dropping a freshly
built .bin there is all an update takes. Each attempt is recorded in
~/.ghostlight/firmware_status.json. Needs the device password.
"""

import argparse
import base64
import glob
import hashlib
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
import traceback
import unicodedata
import urllib.error
import urllib.request
import zlib

HOME = os.path.expanduser("~")


def _state_dir():
    """~/.ghostlight, taking over ~/.deskbuddy (the project's old name) if it's there."""
    new, old = os.path.join(HOME, ".ghostlight"), os.path.join(HOME, ".deskbuddy")
    if not os.path.exists(new) and os.path.isdir(old):
        try:
            os.rename(old, new)
        except OSError:
            return new if os.path.exists(new) else old  # in use: try again next time
    return new


STATE_DIR = _state_dir()
DEFAULT_CACHE = os.path.join(STATE_DIR, "claude_usage.json")
DEFAULT_LOG = os.path.join(STATE_DIR, "push.log")
LOG_MAX_BYTES = 512 * 1024      # the log keeps this much plus one older copy
CODEX_HOME = os.environ.get("CODEX_HOME") or os.path.join(HOME, ".codex")
CLAUDE_CREDENTIALS = os.path.join(HOME, ".claude", ".credentials.json")
TAIL_BYTES = 512 * 1024  # only read the end of each log file

CLAUDE_USAGE_URL = "https://api.anthropic.com/api/oauth/usage"
CLAUDE_MIN_INTERVAL = 180      # seconds between endpoint calls (it rate-limits hard)
CLAUDE_MAX_BACKOFF = 15 * 60   # cap for the 429 backoff
CODEX_MIN_INTERVAL = 120       # seconds between app-server queries
OPENCODE_DATA = (os.environ.get("OPENCODE_DATA_DIR")
                 or os.path.join(os.environ.get("XDG_DATA_HOME") or os.path.join(HOME, ".local", "share"), "opencode"))
OPENCODE_USAGE_URL = "https://opencode.ai/zen/go/v1/usage"
OPENCODE_MIN_INTERVAL = 120
# Where Antigravity CLIs keep their Google login: its own folder, and the copies
# run by other apps (T3 Code keeps one per provider instance).
ANTIGRAVITY_TOKEN_GLOBS = [
    os.path.join(HOME, ".gemini", "antigravity-cli", "antigravity-oauth-token"),
    os.path.join(HOME, ".gemini", "antigravity", "antigravity-oauth-token"),
    os.path.join(HOME, ".t3", "userdata", "providers", "antigravity", "*", "antigravity-acp", "antigravity-oauth-token"),
]
CLOUDCODE_URL = "https://cloudcode-pa.googleapis.com/v1internal:"
ANTIGRAVITY_MIN_INTERVAL = 180
SERVICES = ("claude", "chatgpt", "opencode", "antigravity")  # also their order on the widget
LHM_URL = "http://localhost:8085/data.json"  # LibreHardwareMonitor's web server


def log(msg):
    print(f"[{time.strftime('%H:%M:%S')}] {msg}", file=sys.stderr)


class RotatingLog:
    """A file that print() can write to, keeping the newest LOG_MAX_BYTES and one
    older copy, so a task left running for months can't fill the disk."""

    def __init__(self, path, max_bytes=LOG_MAX_BYTES):
        self.path, self.max_bytes = path, max_bytes
        self.file = self._open()

    def _open(self):
        folder = os.path.dirname(self.path)
        if folder:
            os.makedirs(folder, exist_ok=True)
        return open(self.path, "a", encoding="utf-8", errors="replace", buffering=1)

    def write(self, text):
        if self.file.tell() + len(text) > self.max_bytes:
            self.file.close()
            try:
                os.replace(self.path, self.path + ".1")
            except OSError:
                pass
            self.file = self._open()
        self.file.write(text)
        return len(text)

    def flush(self):
        self.file.flush()

    def isatty(self):
        return False


def start_logging(path):
    """Point stdout and stderr at a log file. Needed whenever the script runs with
    pythonw (a scheduled task, for instance): without a console, Python sets both
    to None, and every message this script prints is then silently thrown away."""
    sys.stdout = sys.stderr = RotatingLog(path)
    return path


# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------
def window_percent(used, resets_at, now):
    """Percent used in a window, or None if unknown. A window whose reset time has
    passed with no newer data started fresh, so it counts as 0%."""
    if used is None:
        return None
    try:
        used = float(used)
    except (TypeError, ValueError):
        return None
    if resets_at is not None:
        try:
            if now >= float(resets_at):
                return 0.0
        except (TypeError, ValueError):
            pass
    return max(0.0, min(100.0, used))


def seconds_until(resets_at, now):
    """Seconds until a window resets, or None if unknown or already past."""
    try:
        left = float(resets_at) - now
    except (TypeError, ValueError):
        return None
    return int(left) if left > 0 else None


def make_row(label, percent, percent2, resets_in=None):
    """One service's row. resets_in: seconds until the main (5-hour) window resets."""
    row = {"label": label}
    if percent is not None:
        row["percent"] = round(percent, 1)
        row["text"] = f"{round(percent)}%"
    else:
        row["text"] = "--"
    if percent2 is not None:
        row["percent2"] = round(percent2, 1)
    if resets_in is not None:
        row["resets_in"] = resets_in
    return row


def read_tail_lines(path):
    with open(path, "rb") as f:
        f.seek(0, os.SEEK_END)
        size = f.tell()
        f.seek(max(0, size - TAIL_BYTES))
        data = f.read()
    lines = data.decode("utf-8", errors="replace").splitlines()
    if size > TAIL_BYTES and lines:
        lines = lines[1:]  # first line is probably cut off
    return lines


def parse_iso(ts):
    try:
        from datetime import datetime
        return datetime.fromisoformat(ts.replace("Z", "+00:00")).timestamp()
    except Exception:
        return None


class Source:
    """Remembers the last good reading of one service and when to ask again.
    With a path, it also keeps that reading on disk, so a restart (at log on, say)
    shows the last known figure instead of nothing until the service answers."""

    def __init__(self, path=None):
        self.percent = None
        self.percent2 = None
        self.resets = (None, None)   # reset times for the two windows
        self.next_try = 0.0
        self.backoff = 0
        self.have_data = False
        self.fetched_at = 0.0
        self.warned = set()
        self.path = path

    def store(self, percent, resets_at, percent2, resets_at2, interval):
        self.percent, self.percent2 = percent, percent2
        self.resets = (resets_at, resets_at2)
        self.have_data = True
        self.fetched_at = time.time()
        self.backoff = 0
        self.next_try = time.time() + interval
        if self.path:
            try:
                tmp = self.path + ".tmp"
                with open(tmp, "w", encoding="utf-8") as f:
                    json.dump({"percent": percent, "resets": resets_at, "percent2": percent2,
                               "resets2": resets_at2, "saved_at": self.fetched_at}, f)
                os.replace(tmp, self.path)
            except OSError:
                pass

    def load(self):
        """The reading an earlier run saved, or nothing."""
        if not self.path:
            return
        try:
            with open(self.path, encoding="utf-8") as f:
                data = json.load(f)
        except (OSError, ValueError):
            return
        if data.get("percent") is None and data.get("percent2") is None:
            return
        self.percent, self.percent2 = data.get("percent"), data.get("percent2")
        self.resets = (data.get("resets"), data.get("resets2"))
        self.have_data = True
        self.fetched_at = data.get("saved_at") or 0.0
        self.next_try = 0.0  # still ask the service straight away

    def current(self, now):
        """Last reading, with windows whose reset time has passed shown as 0%."""
        return (window_percent(self.percent, self.resets[0], now),
                window_percent(self.percent2, self.resets[1], now),
                seconds_until(self.resets[0], now))

    def warn_once(self, key, msg):
        if key not in self.warned:
            self.warned.add(key)
            log(msg)


# ---------------------------------------------------------------------------
# Claude (via Claude Code's status line)
# ---------------------------------------------------------------------------
def run_statusline(cache_path):
    """Reads the status line JSON from stdin, caches rate_limits and prints a
    short status line. Never fails loudly: a broken status line is annoying."""
    try:
        data = json.load(sys.stdin)
    except Exception:
        data = {}

    limits = data.get("rate_limits") or {}
    five = limits.get("five_hour") or {}
    week = limits.get("seven_day") or {}

    if five or week:
        try:
            os.makedirs(os.path.dirname(cache_path), exist_ok=True)
            tmp = cache_path + ".tmp"
            with open(tmp, "w", encoding="utf-8") as f:
                json.dump({"saved_at": time.time(), "five_hour": five, "seven_day": week}, f)
            os.replace(tmp, cache_path)
        except Exception:
            pass

    model = (data.get("model") or {}).get("display_name") or "Claude"
    parts = [model]
    if five.get("used_percentage") is not None:
        parts.append(f"5h {round(float(five['used_percentage']))}%")
    if week.get("used_percentage") is not None:
        parts.append(f"7d {round(float(week['used_percentage']))}%")
    print(" | ".join(parts))


def read_claude_token():
    """Returns (token, expired). Never modifies Claude Code's credentials."""
    env_token = os.environ.get("CLAUDE_CODE_OAUTH_TOKEN")
    if env_token:
        return env_token, False
    try:
        with open(CLAUDE_CREDENTIALS, encoding="utf-8") as f:
            oauth = json.load(f).get("claudeAiOauth") or {}
    except (OSError, ValueError):
        return None, False
    token = oauth.get("accessToken")
    expires = oauth.get("expiresAt")
    if expires:
        expires = expires / 1000 if expires > 1e12 else expires  # stored in ms
        if time.time() >= expires - 30:
            return token, True
    return token, False


def fetch_claude_usage(token):
    """GET the usage endpoint. Returns the parsed JSON or raises urllib errors."""
    req = urllib.request.Request(CLAUDE_USAGE_URL, method="GET")
    req.add_header("Authorization", f"Bearer {token}")
    req.add_header("anthropic-beta", "oauth-2025-04-20")
    req.add_header("Accept", "application/json")
    req.add_header("User-Agent", "ghostlight-usage/1.0")
    with urllib.request.urlopen(req, timeout=10) as resp:
        return json.loads(resp.read().decode("utf-8"))


def parse_claude_usage(data):
    """-> (five_hour %, five_hour reset, seven_day %, seven_day reset)."""
    five = data.get("five_hour") or {}
    week = data.get("seven_day") or {}
    return (five.get("utilization"), parse_iso(five.get("resets_at") or ""),
            week.get("utilization"), parse_iso(week.get("resets_at") or ""))


def update_claude_from_endpoint(src):
    if time.time() < src.next_try:
        return
    token, expired = read_claude_token()
    if not token:
        src.warn_once("notoken", "Claude: no Claude Code login found (~/.claude/.credentials.json). "
                                 "Run `claude` and log in once.")
        src.next_try = time.time() + CLAUDE_MIN_INTERVAL
        return
    if expired:
        src.warn_once("expired", "Claude: the saved Claude Code login has expired. "
                                 "Run `claude` once to refresh it.")
        src.next_try = time.time() + 60  # re-read the file soon in case it was refreshed
        return
    src.warned.discard("expired")
    try:
        five, five_reset, week, week_reset = parse_claude_usage(fetch_claude_usage(token))
        src.store(five, five_reset, week, week_reset, CLAUDE_MIN_INTERVAL)
    except urllib.error.HTTPError as e:
        if e.code == 429:
            src.backoff = min(max(src.backoff * 2, CLAUDE_MIN_INTERVAL * 2), CLAUDE_MAX_BACKOFF)
            log(f"Claude: usage endpoint is rate limiting (HTTP 429), next try in {src.backoff // 60} min")
            src.next_try = time.time() + src.backoff
        elif e.code == 401:
            src.warn_once("expired", "Claude: login rejected (HTTP 401). Run `claude` once to refresh it.")
            src.next_try = time.time() + 60
        else:
            log(f"Claude: usage endpoint returned HTTP {e.code}")
            src.next_try = time.time() + CLAUDE_MIN_INTERVAL
    except (urllib.error.URLError, OSError, ValueError) as e:
        log(f"Claude: usage endpoint unreachable ({e})")
        src.next_try = time.time() + CLAUDE_MIN_INTERVAL


def read_statusline_cache(cache_path):
    """-> (saved_at, five %, five reset, week %, week reset) or None."""
    try:
        with open(cache_path, encoding="utf-8") as f:
            cache = json.load(f)
    except Exception:
        return None
    five = cache.get("five_hour") or {}
    week = cache.get("seven_day") or {}
    return (cache.get("saved_at") or 0, five.get("used_percentage"), five.get("resets_at"),
            week.get("used_percentage"), week.get("resets_at"))


def claude_row(src, cache_path, now, use_endpoint=True):
    if use_endpoint:
        update_claude_from_endpoint(src)
    cached = read_statusline_cache(cache_path)
    # Prefer whichever is newer: the endpoint reading or the status line cache.
    if cached and cached[0] > src.fetched_at:
        _, five, five_reset, week, week_reset = cached
        return make_row("Claude", window_percent(five, five_reset, now), window_percent(week, week_reset, now),
                        seconds_until(five_reset, now))
    if src.have_data:
        return make_row("Claude", *src.current(now))
    return make_row("Claude", None, None)


# ---------------------------------------------------------------------------
# ChatGPT (via Codex CLI session logs)
# ---------------------------------------------------------------------------
def latest_codex_limits(codex_home, max_files=10):
    """Returns (rate_limits, event_time) from the newest Codex token_count event
    that carries primary/secondary windows, or (None, None)."""
    pattern = os.path.join(codex_home, "sessions", "**", "*.jsonl")
    files = sorted(glob.glob(pattern, recursive=True), key=os.path.getmtime, reverse=True)
    for path in files[:max_files]:
        try:
            lines = read_tail_lines(path)
        except OSError:
            continue
        for line in reversed(lines):
            if '"rate_limits"' not in line:
                continue
            try:
                event = json.loads(line)
            except ValueError:
                continue
            payload = event.get("payload") or {}
            limits = payload.get("rate_limits") if isinstance(payload, dict) else None
            if limits and (limits.get("primary") or limits.get("secondary")):
                return limits, parse_iso(event.get("timestamp") or "")
    return None, None


def codex_resets_at(window, event_time):
    resets_at = window.get("resets_at")
    if resets_at is None and window.get("resets_in_seconds") is not None and event_time:
        resets_at = event_time + float(window["resets_in_seconds"])  # older Codex versions
    return resets_at


def codex_window(window, event_time, now):
    if not window:
        return None
    return window_percent(window.get("used_percent"), codex_resets_at(window, event_time), now)


def find_codex_exe(explicit=None):
    if explicit:
        return explicit if os.path.exists(explicit) else None
    on_path = shutil.which("codex")
    if on_path:
        return on_path
    # The Codex desktop app keeps its CLI in a versioned folder; take the newest.
    pattern = os.path.join(os.environ.get("LOCALAPPDATA", ""), "OpenAI", "Codex", "bin", "*", "codex.exe")
    found = sorted(glob.glob(pattern), key=os.path.getmtime)
    return found[-1] if found else None


def query_codex_app_server(exe, timeout=20):
    """Asks `codex app-server` for the plan's rate limits. Returns the
    rateLimits object or raises RuntimeError."""
    flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)  # no console flash on Windows
    proc = subprocess.Popen([exe, "app-server"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL, text=True, encoding="utf-8",
                            bufsize=1, creationflags=flags)
    replies = {}
    got = threading.Event()

    def reader():
        for line in proc.stdout:
            try:
                msg = json.loads(line)
            except ValueError:
                continue
            if "id" in msg:
                replies[msg["id"]] = msg
                got.set()

    threading.Thread(target=reader, daemon=True).start()

    def send(obj):
        proc.stdin.write(json.dumps(obj) + "\n")
        proc.stdin.flush()

    def wait(msg_id, deadline):
        while msg_id not in replies:
            if time.time() > deadline or proc.poll() is not None:
                raise RuntimeError("no answer from codex app-server")
            got.wait(0.2)
            got.clear()
        reply = replies[msg_id]
        if "error" in reply:
            raise RuntimeError(f"codex app-server error: {reply['error']}")
        return reply.get("result") or {}

    try:
        deadline = time.time() + timeout
        send({"id": 1, "method": "initialize",
              "params": {"clientInfo": {"name": "ghostlight-usage", "version": "1.0"}}})
        wait(1, deadline)
        send({"method": "initialized"})
        send({"id": 2, "method": "account/rateLimits/read"})
        result = wait(2, deadline)
        limits = result.get("rateLimits")
        if not limits:
            raise RuntimeError("codex app-server returned no rate limits")
        return limits
    finally:
        proc.terminate()


def update_chatgpt_from_app_server(src, exe):
    if time.time() < src.next_try:
        return
    try:
        limits = query_codex_app_server(exe)
        primary = limits.get("primary") or {}
        secondary = limits.get("secondary") or {}
        src.store(primary.get("usedPercent"), primary.get("resetsAt"),
                  secondary.get("usedPercent"), secondary.get("resetsAt"), CODEX_MIN_INTERVAL)
    except (RuntimeError, OSError) as e:
        log(f"ChatGPT: {e}; using Codex logs instead")
        src.next_try = time.time() + CODEX_MIN_INTERVAL


def chatgpt_row(src, codex_home, codex_exe, now):
    exe = find_codex_exe(codex_exe)
    if exe:
        update_chatgpt_from_app_server(src, exe)
    else:
        src.warn_once("noexe", "ChatGPT: Codex app not found; using Codex logs instead")
    if src.have_data:
        return make_row("ChatGPT", *src.current(now))

    limits, event_time = latest_codex_limits(codex_home)
    if not limits:
        return make_row("ChatGPT", None, None)
    return make_row(
        "ChatGPT",
        codex_window(limits.get("primary"), event_time, now),
        codex_window(limits.get("secondary"), event_time, now),
        seconds_until(codex_resets_at(limits.get("primary") or {}, event_time), now),
    )


# ---------------------------------------------------------------------------
# Shared by the web sources below
# ---------------------------------------------------------------------------
def http_json(url, token, body=None, headers=None, timeout=15):
    """GET (or POST body as JSON) with a bearer token. Returns the parsed reply or
    raises urllib errors. A real User-Agent matters: Cloudflare turns away
    Python's default one."""
    data = None if body is None else json.dumps(body).encode("utf-8")
    req = urllib.request.Request(url, data=data, method="GET" if body is None else "POST")
    req.add_header("Authorization", f"Bearer {token}")
    req.add_header("Accept", "application/json")
    req.add_header("User-Agent", "ghostlight-usage/1.0")
    if body is not None:
        req.add_header("Content-Type", "application/json")
    for name, value in (headers or {}).items():
        req.add_header(name, value)
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8") or "{}")


def web_error(src, name, e, interval, login_hint):
    """Logs a failed request and sets when to try again."""
    if isinstance(e, urllib.error.HTTPError) and e.code in (401, 403):
        src.warn_once("login", f"{name}: login rejected (HTTP {e.code}). {login_hint}")
    elif isinstance(e, urllib.error.HTTPError):
        log(f"{name}: usage endpoint returned HTTP {e.code}")
    else:
        log(f"{name}: usage endpoint unreachable ({e})")
    src.next_try = time.time() + interval


def service_row(src, label, now):
    return make_row(label, *src.current(now)) if src.have_data else make_row(label, None, None)


# ---------------------------------------------------------------------------
# OpenCode Go (via opencode.ai's usage endpoint)
# ---------------------------------------------------------------------------
def read_opencode_key(data_dir=OPENCODE_DATA):
    """The OpenCode Go login, or None. OpenCode 2 keeps it in opencode.db, OpenCode 1
    in auth.json. Read-only: OpenCode renews it itself."""
    try:
        with open(os.path.join(data_dir, "auth.json"), encoding="utf-8") as f:
            entry = json.load(f).get("opencode-go") or {}
        key = entry.get("key") or entry.get("access")
        if key:
            return key
    except (OSError, ValueError, AttributeError):
        pass
    db = os.path.join(data_dir, "opencode.db")
    if not os.path.exists(db):
        return None
    try:
        import sqlite3
        uri = "file:" + urllib.request.pathname2url(db) + "?mode=ro"
        with sqlite3.connect(uri, uri=True, timeout=2) as con:
            rows = con.execute("SELECT integration_id, value FROM credential WHERE active = 1 AND "
                               "integration_id IN ('opencode-go', 'opencode')").fetchall()
    except Exception:
        return None
    for _, value in sorted(rows, key=lambda r: r[0] != "opencode-go"):  # a Go key first
        try:
            cred = json.loads(value)
        except ValueError:
            return value or None  # a bare API key
        key = cred.get("key") or cred.get("access")
        expires = cred.get("expires") or 0
        if key and (not expires or expires / 1000 > time.time()):
            return key
    return None


def update_opencode(src):
    if time.time() < src.next_try:
        return
    key = read_opencode_key()
    if not key:
        src.warn_once("nokey", "OpenCode: no OpenCode Go login found. Sign in with `opencode auth login`.")
        src.next_try = time.time() + OPENCODE_MIN_INTERVAL
        return
    try:
        usage = http_json(OPENCODE_USAGE_URL, key).get("usage") or {}
        rolling, weekly = usage.get("rolling") or {}, usage.get("weekly") or {}
        src.store(rolling.get("percent"), parse_iso(rolling.get("resetsAt") or ""),
                  weekly.get("percent"), parse_iso(weekly.get("resetsAt") or ""), OPENCODE_MIN_INTERVAL)
    except (urllib.error.URLError, OSError, ValueError) as e:
        web_error(src, "OpenCode", e, OPENCODE_MIN_INTERVAL, "Sign in again with `opencode auth login`.")


# ---------------------------------------------------------------------------
# Antigravity (via Google's Cloud Code endpoint, with the Antigravity CLI's login)
# ---------------------------------------------------------------------------
def antigravity_token_files():
    return [p for pattern in ANTIGRAVITY_TOKEN_GLOBS for p in glob.glob(pattern)]


def read_antigravity_token():
    """Returns (token, expired): the newest saved login. Read-only."""
    newest = None
    for path in antigravity_token_files():
        try:
            with open(path, encoding="utf-8") as f:
                token = json.load(f).get("token") or {}
        except (OSError, ValueError, AttributeError):
            continue
        # Go writes 7 decimal places; Python reads at most 6.
        expiry = parse_iso(re.sub(r"\.(\d{6})\d*", r".\1", token.get("expiry") or "")) or 0
        if token.get("access_token") and (newest is None or expiry > newest[1]):
            newest = (token["access_token"], expiry)
    if newest is None:
        return None, False
    return newest[0], time.time() >= newest[1] - 30


def antigravity_usage(models):
    """-> (Gemini %, its reset, other models %, their reset): the most used model
    in each group. Models left out of the quotas (no reset time, like tab
    completion) don't count. An unused quota's reset time keeps moving (always
    5 hours away), so it is only kept once some of the quota is used."""
    worst = {"gemini": (None, None), "other": (None, None)}
    for name, model in (models or {}).items():
        quota = (model or {}).get("quotaInfo") or {}
        if "resetTime" not in quota:
            continue
        # A left-out fraction means none left (protobuf drops zeros).
        used = (1.0 - float(quota.get("remainingFraction", 0.0))) * 100.0
        reset = parse_iso(quota["resetTime"]) if used > 0 else None
        group = "gemini" if name.startswith("gemini") else "other"
        if worst[group][0] is None or used > worst[group][0]:
            worst[group] = (used, reset)
    return worst["gemini"] + worst["other"]


def update_antigravity(src, state):
    if time.time() < src.next_try:
        return
    token, expired = read_antigravity_token()
    if not token:
        src.warn_once("notoken", "Antigravity: no saved login found. Sign in to the Antigravity CLI once.")
        src.next_try = time.time() + ANTIGRAVITY_MIN_INTERVAL
        return
    if expired:
        src.warn_once("expired", "Antigravity: the saved login has expired (it lasts an hour); "
                                 "it is renewed while Antigravity runs.")
        src.next_try = time.time() + 60
        return
    src.warned.discard("expired")
    headers = {"User-Agent": "antigravity", "X-Client-Name": "antigravity"}
    try:
        if state.get("token") != token:  # the project goes with the login
            reply = http_json(CLOUDCODE_URL + "loadCodeAssist", token,
                              {"metadata": {"ideType": "ANTIGRAVITY", "pluginType": "GEMINI"}}, headers)
            project = reply.get("cloudaicompanionProject")
            state["project"] = project.get("id") if isinstance(project, dict) else project
            state["token"] = token
        body = {"project": state["project"]} if state.get("project") else {}
        models = http_json(CLOUDCODE_URL + "fetchAvailableModels", token, body, headers).get("models")
        gemini, gemini_reset, other, other_reset = antigravity_usage(models)
        src.store(gemini, gemini_reset, other, other_reset, ANTIGRAVITY_MIN_INTERVAL)
    except (urllib.error.URLError, OSError, ValueError, AttributeError) as e:
        state.pop("token", None)
        web_error(src, "Antigravity", e, ANTIGRAVITY_MIN_INTERVAL, "Sign in to the Antigravity CLI again.")


# ---------------------------------------------------------------------------
# Push to Ghostlight
# ---------------------------------------------------------------------------
def ai_services(args):
    """Which services to send: the ones asked for, or with "auto" the ones used on this PC."""
    if args.ai != "auto":
        return args.ai
    found = []
    if os.path.isdir(os.path.join(HOME, ".claude")) or os.path.exists(args.cache):
        found.append("claude")
    if os.path.isdir(args.codex_home) or find_codex_exe(args.codex_exe):
        found.append("chatgpt")
    if read_opencode_key():
        found.append("opencode")
    if antigravity_token_files():
        found.append("antigravity")
    return found


def parse_ai(text):
    text = text.strip().lower()
    if text in ("auto", "none"):
        return "auto" if text == "auto" else []
    services = [s.strip() for s in text.split(",") if s.strip()]
    if not services or any(s not in SERVICES for s in services):
        raise argparse.ArgumentTypeError("use auto, none, or a list from: " + ",".join(SERVICES))
    return [s for s in SERVICES if s in services]


class Sources:
    """The last reading of each service, kept between pushes and between runs."""

    def __init__(self):
        self.claude, self.chatgpt, self.opencode, self.antigravity = (
            Source(os.path.join(STATE_DIR, f"{name}_last.json")) for name in SERVICES)
        for src in (self.claude, self.chatgpt, self.opencode, self.antigravity):
            src.load()
        self.antigravity_state = {}


SERVICE_LABELS = {"claude": "Claude", "chatgpt": "ChatGPT", "opencode": "OpenCode", "antigravity": "Antigravity"}
_traced_services = set()


def last_known_row(sources, service, now):
    """The service's last good reading, or a blank row if it never had one."""
    src = getattr(sources, service, None)
    label = SERVICE_LABELS[service]
    if src is not None and src.have_data:
        return make_row(label, *src.current(now))
    return make_row(label, None, None)


def build_payload(args, sources):
    """One row per service. A service that raises is logged and falls back to its
    last good reading, so one broken source can't freeze the others."""
    now = time.time()
    rows = []
    for service in ai_services(args):
        try:
            if service == "claude":
                row = claude_row(sources.claude, args.cache, now, use_endpoint=not args.no_claude_api)
            elif service == "chatgpt":
                row = chatgpt_row(sources.chatgpt, args.codex_home, args.codex_exe, now)
            elif service == "opencode":
                update_opencode(sources.opencode)
                row = service_row(sources.opencode, "OpenCode", now)
            elif service == "antigravity":
                update_antigravity(sources.antigravity, sources.antigravity_state)
                row = service_row(sources.antigravity, "Antigravity", now)
            else:
                continue
        except Exception as e:
            log(f"{SERVICE_LABELS.get(service, service)}: could not read usage ({e}); "
                f"keeping the last reading")
            if service not in _traced_services:  # the full trace once, then just the message
                _traced_services.add(service)
                log(traceback.format_exc().rstrip())
            row = last_known_row(sources, service, now)
        rows.append(row)
    return {"rows": rows}


def send(host, password, payload, timeout=5, path="/api/usage"):
    body = json.dumps(payload).encode("utf-8")
    req = urllib.request.Request(f"http://{host}{path}", data=body, method="POST")
    req.add_header("Content-Type", "application/json")
    if password:
        token = base64.b64encode(f"admin:{password}".encode("utf-8")).decode("ascii")
        req.add_header("Authorization", f"Basic {token}")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.status, resp.read().decode("utf-8", errors="replace")


# ---------------------------------------------------------------------------
# PC stats
# ---------------------------------------------------------------------------
def _sensor_number(text):
    """'70.1 °C' or '14,1 %' -> 70.1 / 14.1; None if there is no number."""
    m = re.match(r"\s*(-?\d+(?:[.,]\d+)?)", text or "")
    return float(m.group(1).replace(",", ".")) if m else None


def _lhm_sensors(timeout=2):
    """LibreHardwareMonitor's sensors as {SensorId: (name, value)}."""
    with urllib.request.urlopen(LHM_URL, timeout=timeout) as resp:
        tree = json.load(resp)
    sensors = {}

    def walk(node):
        sid = node.get("SensorId")
        if sid:
            value = _sensor_number(node.get("Value"))
            if value is not None:
                sensors[sid] = (node.get("Text", ""), value)
        for child in node.get("Children", []):
            walk(child)

    walk(tree)
    return sensors


def _first(sensors, pattern, prefer=()):
    """The value of the first sensor whose id matches pattern; names in prefer win."""
    matches = [(sid, name, v) for sid, (name, v) in sensors.items() if re.fullmatch(pattern, sid)]
    for wanted in prefer:
        for sid, name, v in matches:
            if name == wanted:
                return v
    return matches[0][2] if matches else None


def _cpu_times():
    """(idle, total) CPU time so far, or None if this system has no counter for it."""
    if sys.platform == "win32":
        import ctypes
        from ctypes import wintypes
        idle, kernel, user = wintypes.FILETIME(), wintypes.FILETIME(), wintypes.FILETIME()
        if not ctypes.windll.kernel32.GetSystemTimes(ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user)):
            return None
        to_int = lambda ft: (ft.dwHighDateTime << 32) | ft.dwLowDateTime
        return to_int(idle), to_int(kernel) + to_int(user)  # kernel time includes idle time
    if sys.platform.startswith("linux"):
        try:
            with open("/proc/stat", encoding="ascii") as f:
                # user nice system idle iowait irq softirq steal (guest time is already in user)
                times = [int(v) for v in f.readline().split()[1:9]]
            return times[3] + times[4], sum(times)
        except (OSError, ValueError, IndexError):
            return None
    return None


class _Cpu:
    """CPU load between two calls (no extra packages)."""

    def __init__(self):
        self.last = None

    def percent(self):
        now = _cpu_times()
        last, self.last = self.last, now
        if not now or not last:
            return None
        total = now[1] - last[1]
        return round(100.0 * (total - (now[0] - last[0])) / total, 1) if total > 0 else None


def _read_number(path, scale=1.0):
    try:
        with open(path, encoding="ascii") as f:
            return float(f.read()) / scale
    except (OSError, ValueError):
        return None


def _linux_ram_percent():
    try:
        with open("/proc/meminfo", encoding="ascii") as f:
            info = {k: float(v.split()[0]) for k, v in (line.split(":", 1) for line in f)}
        return 100.0 * (1.0 - info["MemAvailable"] / info["MemTotal"])
    except (OSError, ValueError, KeyError, IndexError, ZeroDivisionError):
        return None


def _linux_cpu_temp():
    """The CPU package temperature from the kernel's sensors."""
    for folder in sorted(glob.glob("/sys/class/hwmon/hwmon*")):
        try:
            with open(os.path.join(folder, "name"), encoding="ascii") as f:
                driver = f.read().strip()
        except OSError:
            continue
        if driver in ("coretemp", "k10temp", "zenpower", "cpu_thermal"):
            value = _read_number(os.path.join(folder, "temp1_input"), 1000.0)
            if value is not None:
                return value
    for folder in sorted(glob.glob("/sys/class/thermal/thermal_zone*")):
        try:
            with open(os.path.join(folder, "type"), encoding="ascii") as f:
                kind = f.read().strip().lower()
        except OSError:
            continue
        if "x86_pkg" in kind or "cpu" in kind:
            return _read_number(os.path.join(folder, "temp"), 1000.0)
    return None


def _linux_amd_gpu():
    """(load %, temperature C) of the first AMD GPU, or (None, None)."""
    for path in sorted(glob.glob("/sys/class/drm/card*/device/gpu_busy_percent")):
        load = _read_number(path)
        temps = sorted(glob.glob(os.path.join(os.path.dirname(path), "hwmon", "hwmon*", "temp1_input")))
        if load is not None:
            return load, _read_number(temps[0], 1000.0) if temps else None
    return None, None


def _mac_stats():
    """CPU load and RAM on macOS: from psutil if it's installed, otherwise from top."""
    try:
        import psutil
        return {"cpu": psutil.cpu_percent(None), "ram": psutil.virtual_memory().percent}
    except ImportError:
        pass
    stats = {}
    try:
        # The first of the two samples is the average since the Mac started.
        out = subprocess.run(["top", "-l", "2", "-n", "0", "-s", "1"], capture_output=True, text=True, timeout=10).stdout
        idle = re.findall(r"CPU usage:.*?([\d.]+)% idle", out)
        if idle:
            stats["cpu"] = round(100.0 - float(idle[-1]), 1)
        out = subprocess.run(["memory_pressure", "-Q"], capture_output=True, text=True, timeout=10).stdout
        free = re.search(r"free percentage: (\d+)%", out)
        if free:
            stats["ram"] = 100.0 - float(free.group(1))
    except (OSError, ValueError, subprocess.SubprocessError):
        pass
    return stats


def _windows_ram_percent():
    if sys.platform != "win32":
        return None
    import ctypes

    class MEMORYSTATUSEX(ctypes.Structure):
        _fields_ = [("dwLength", ctypes.c_ulong), ("dwMemoryLoad", ctypes.c_ulong),
                    ("ullTotalPhys", ctypes.c_ulonglong), ("ullAvailPhys", ctypes.c_ulonglong),
                    ("ullTotalPageFile", ctypes.c_ulonglong), ("ullAvailPageFile", ctypes.c_ulonglong),
                    ("ullTotalVirtual", ctypes.c_ulonglong), ("ullAvailVirtual", ctypes.c_ulonglong),
                    ("ullAvailExtendedVirtual", ctypes.c_ulonglong)]

    status = MEMORYSTATUSEX()
    status.dwLength = ctypes.sizeof(MEMORYSTATUSEX)
    if not ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):
        return None
    return float(status.dwMemoryLoad)


def _nvidia_smi():
    """(load %, temperature C) of the first NVIDIA GPU, or (None, None)."""
    exe = shutil.which("nvidia-smi")
    if not exe:
        return None, None
    try:
        out = subprocess.run([exe, "--query-gpu=utilization.gpu,temperature.gpu", "--format=csv,noheader,nounits"],
                             capture_output=True, text=True, timeout=5,
                             creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).stdout
        load, temp = (float(v) for v in out.splitlines()[0].split(","))
        return load, temp
    except (OSError, ValueError, IndexError, subprocess.SubprocessError):
        return None, None


class PcStats:
    def __init__(self):
        self.cpu = _Cpu()
        self.cpu.percent()  # the first reading starts the measurement

    def read(self):
        stats = {"name": socket.gethostname().split(".")[0][:19]}
        if sys.platform == "win32":
            self._read_lhm(stats)
        elif sys.platform == "darwin":
            stats.update(_mac_stats())
        elif sys.platform.startswith("linux"):
            stats["ram"] = _linux_ram_percent()
            stats["cpu_temp"] = _linux_cpu_temp()
        cpu = self.cpu.percent()
        if stats.get("cpu") is None:
            stats["cpu"] = cpu
        if stats.get("ram") is None:
            stats["ram"] = _windows_ram_percent()
        if stats.get("gpu") is None:
            stats["gpu"], gpu_temp = _nvidia_smi()
            if stats["gpu"] is None:
                stats["gpu"], gpu_temp = _linux_amd_gpu()
            if stats.get("gpu_temp") is None:
                stats["gpu_temp"] = gpu_temp
        return {k: (round(v, 1) if isinstance(v, float) else v) for k, v in stats.items() if v is not None}

    @staticmethod
    def _read_lhm(stats):
        try:
            s = _lhm_sensors()
            stats["cpu"] = _first(s, r"/(amdcpu|intelcpu)/\d+/load/0")
            stats["cpu_temp"] = _first(s, r"/(amdcpu|intelcpu)/\d+/temperature/\d+",
                                       prefer=("Core (Tctl/Tdie)", "CPU Package", "Core (Tctl)", "CPU Total"))
            stats["gpu"] = _first(s, r"/gpu-(nvidia|amd|intel)/\d+/load/0")
            stats["gpu_temp"] = _first(s, r"/gpu-(nvidia|amd|intel)/\d+/temperature/0")
            stats["ram"] = _first(s, r"/ram/load/0")
        except (urllib.error.URLError, OSError, ValueError):
            pass  # LibreHardwareMonitor isn't running: use what Windows and nvidia-smi give


FIRMWARE_STATUS = os.path.join(STATE_DIR, "firmware_status.json")
FIRMWARE_SETTLE_SECONDS = 3      # wait until the file stops changing before sending it
FIRMWARE_RETRY_SECONDS = 300     # wait between attempts after a failed upload
FIRMWARE_MAX_ATTEMPTS = 3        # per file, then wait for a new one
FIRMWARE_MAX_BYTES = 0x1E0000    # app partition size with "Minimal SPIFFS (1.9MB APP with OTA)"
ESP_IMAGE_MAGIC = 0xE9


# ---------------------------------------------------------------------------
# Now playing
# ---------------------------------------------------------------------------
MEDIA_ART_SIZE = 80          # must match MEDIA_ART_SIZE in the firmware (media.h)
MEDIA_KEEPALIVE = 10         # seconds between pushes when nothing changes (until Ghostlight asks otherwise)
MEDIA_CMD_FILE = os.path.join(os.environ.get("TEMP", HOME), "ghostlight_media_cmd.txt")

# Windows PowerShell 5.1 can call the WinRT media API directly. The helper prints
# one JSON line a second: the Spotify session if there is one, else the session
# Windows calls current. Commands arrive through MEDIA_CMD_FILE.
MEDIA_HELPER = r"""
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Runtime.WindowsRuntime
$asTask = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
  $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
function Await($op, [Type]$type) { $t = $asTask.MakeGenericMethod($type).Invoke($null, @($op)); $t.Wait(-1) | Out-Null; $t.Result }
$null = [Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager, Windows.Media.Control, ContentType = WindowsRuntime]
$null = [Windows.Storage.Streams.IRandomAccessStreamWithContentType, Windows.Storage.Streams, ContentType = WindowsRuntime]
# (PowerShell names are case-insensitive: these must not clash with $p, $s...)
$ManagerType = [Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager]
$PropsType = [Windows.Media.Control.GlobalSystemMediaTransportControlsSessionMediaProperties]
$StreamType = [Windows.Storage.Streams.IRandomAccessStreamWithContentType]
$asStreamForRead = [System.IO.WindowsRuntimeStreamExtensions].GetMethod('AsStreamForRead', [Type[]]@([Windows.Storage.Streams.IInputStream]))
# Spotify sometimes drops out of the Windows media sessions while it keeps
# playing (after a long run or a sleep). Its main window still shows
# "Artist - Title" while playing ("Spotify Premium"/"Spotify Free" when paused)
# and still obeys play/pause/next/previous sent to it as WM_APPCOMMAND.
Add-Type -TypeDefinition @'
using System; using System.Text; using System.Runtime.InteropServices;
public static class SpotifyWindow {
  delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc f, IntPtr l);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] static extern int GetWindowTextLength(IntPtr h);
  [DllImport("user32.dll")] static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  public static IntPtr Find(int[] pids) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, l) => {
      uint pid; GetWindowThreadProcessId(h, out pid);
      if (Array.IndexOf(pids, (int)pid) < 0 || GetWindowTextLength(h) == 0) return true;
      var c = new StringBuilder(64); GetClassName(h, c, 64);
      if (c.ToString() != "Chrome_WidgetWin_1") return true;
      found = h; return false;
    }, IntPtr.Zero);
    return found;
  }
  public static string Title(IntPtr h) { var s = new StringBuilder(512); GetWindowText(h, s, 512); return s.ToString(); }
  public static void Command(IntPtr h, int cmd) { SendMessage(h, 0x319, h, (IntPtr)(cmd << 16)); }
}
'@
$AppCommands = @{ toggle = 14; next = 11; prev = 12 }
$spotTrack = $null   # the last track seen in Spotify's window title
$mgr = Await ($ManagerType::RequestAsync()) ($ManagerType)
$cmdFile = '__CMD_FILE__'
$parentPid = __PARENT_PID__
$nextParentCheck = [DateTime]::MinValue
$lastKey = ''
$nextRead = [DateTime]::MinValue
while ($true) {
  # Quit with the script that started this helper, so no stray copy keeps
  # taking commands from the command file.
  if ([DateTime]::UtcNow -ge $nextParentCheck) {
    if (-not (Get-Process -Id $parentPid -ErrorAction SilentlyContinue)) { exit }
    $nextParentCheck = [DateTime]::UtcNow.AddSeconds(2)
  }
  try {
    $s = @($mgr.GetSessions()) | Where-Object { $_.SourceAppUserModelId -like '*Spotify*' } | Select-Object -First 1
    $sw = [IntPtr]::Zero; $dash = -1
    if (-not $s) {
      $spotPids = [int[]]@(Get-Process Spotify -ErrorAction SilentlyContinue | ForEach-Object { $_.Id })
      if ($spotPids.Count) { $sw = [SpotifyWindow]::Find($spotPids) }
      if ($sw -ne [IntPtr]::Zero) {
        $winTitle = [SpotifyWindow]::Title($sw)
        $dash = $winTitle.IndexOf(' - ')
        if ($dash -gt 0) { $spotTrack = @{ artist = $winTitle.Substring(0, $dash); title = $winTitle.Substring($dash + 3) } }
      } else { $spotTrack = $null }
      $cur = $mgr.GetCurrentSession()
      # The window when Spotify plays, or when it is paused and nothing else plays.
      $useWindow = $spotTrack -and ($dash -gt 0 -or -not $cur -or $cur.GetPlaybackInfo().PlaybackStatus -ne 'Playing')
      if (-not $useWindow) { $sw = [IntPtr]::Zero; $s = $cur }
    }
    if (Test-Path $cmdFile) {
      $c = (Get-Content $cmdFile -Raw).Trim(); Remove-Item $cmdFile -Force
      if ($s) {
        switch ($c) {
          'toggle' { $null = Await ($s.TryTogglePlayPauseAsync()) ([bool]) }
          'next'   { $null = Await ($s.TrySkipNextAsync()) ([bool]) }
          'prev'   { $null = Await ($s.TrySkipPreviousAsync()) ([bool]) }
        }
      } elseif ($sw -ne [IntPtr]::Zero -and $AppCommands.ContainsKey($c)) {
        [SpotifyWindow]::Command($sw, $AppCommands[$c])
      }
      $nextRead = [DateTime]::UtcNow.AddMilliseconds(250)  # read the result as soon as the player has reacted
    }
    if ([DateTime]::UtcNow -lt $nextRead) { Start-Sleep -Milliseconds 200; continue }
    $nextRead = [DateTime]::UtcNow.AddSeconds(1)
    $o = [ordered]@{ app = ''; title = '' }
    if ($sw -ne [IntPtr]::Zero) {
      # No length, position or art from a window title.
      $o = [ordered]@{ app = 'Spotify (window)'; title = $spotTrack.title; artist = $spotTrack.artist; album = ''
                       playing = ($dash -gt 0); pos = 0; dur = 0 }
      $lastKey = ''  # fetch the art once Spotify's media session is back
    } elseif ($s) {
      $p = Await ($s.TryGetMediaPropertiesAsync()) ($PropsType)
      $tl = $s.GetTimelineProperties(); $pb = $s.GetPlaybackInfo()
      $playing = $pb.PlaybackStatus -eq 'Playing'
      $pos = $tl.Position.TotalSeconds
      if ($playing -and $tl.LastUpdatedTime.Year -gt 2000) { $pos += ([DateTimeOffset]::UtcNow - $tl.LastUpdatedTime).TotalSeconds }
      $o = [ordered]@{ app = $s.SourceAppUserModelId; title = $p.Title; artist = $p.Artist; album = $p.AlbumTitle
                       playing = $playing; pos = [int][Math]::Max(0, $pos); dur = [int]$tl.EndTime.TotalSeconds }
      $key = "$($o.app)|$($o.title)|$($o.artist)"
      if ($key -ne $lastKey -and $p.Thumbnail) {
        $st = Await ($p.Thumbnail.OpenReadAsync()) ($StreamType)
        # The stream comes back as a bare COM object that PowerShell won't pass
        # as an IInputStream; invoking through reflection makes .NET cast it.
        $ms = New-Object System.IO.MemoryStream
        $asStreamForRead.Invoke($null, @($st)).CopyTo($ms)
        $bytes = $ms.ToArray()
        $o.art = [Convert]::ToBase64String($bytes)
      }
      $lastKey = $key
    }
    [Console]::Out.WriteLine(($o | ConvertTo-Json -Compress)); [Console]::Out.Flush()
  } catch {
    [Console]::Out.WriteLine((@{ error = $_.Exception.Message } | ConvertTo-Json -Compress)); [Console]::Out.Flush()
  }
  Start-Sleep -Milliseconds 200
}
"""


def ascii_text(text, limit):
    """Ghostlight's font has ASCII only: 'Sigur Rós' -> 'Sigur Ros', anything else -> '?'."""
    text = unicodedata.normalize("NFKD", text or "")
    text = "".join(c for c in text if not unicodedata.combining(c))
    text = text.replace("\u2019", "'").replace("\u2018", "'").replace("\u201c", '"').replace("\u201d", '"')
    text = text.replace("\u2013", "-").replace("\u2014", "-")
    out = "".join(c if 32 <= ord(c) < 127 else "?" for c in text)
    return out.strip()[:limit]


def app_name(aumid):
    a = (aumid or "").lower()
    for key, name in (("spotify", "Spotify"), ("chrome", "Chrome"), ("msedge", "Edge"), ("firefox", "Firefox"),
                      ("zunemusic", "Media Player"), ("vlc", "VLC"), ("foobar", "foobar2000")):
        if key in a:
            return name
    return "Media"


def art_rgb565(data):
    """The album art as MEDIA_ART_SIZE^2 RGB565 pixels, little-endian, centre-cropped."""
    from PIL import Image  # only needed when there is art
    import io
    img = Image.open(io.BytesIO(data)).convert("RGB")
    side = min(img.size)
    left, top = (img.width - side) // 2, (img.height - side) // 2
    img = img.crop((left, top, left + side, top + side)).resize((MEDIA_ART_SIZE, MEDIA_ART_SIZE), Image.LANCZOS)
    out = bytearray()
    # Pillow 12 renamed getdata to get_flattened_data and removes the old name in 14.
    flat = img.get_flattened_data if hasattr(img, "get_flattened_data") else img.getdata
    for r, g, b in flat():
        v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
        out += bytes((v & 0xFF, v >> 8))
    return bytes(out)


def send_art(host, password, art_id, pixels, timeout=10):
    boundary = "ghostlightart%08x" % art_id
    body = (f"--{boundary}\r\nContent-Disposition: form-data; name=\"art\"; filename=\"art.raw\"\r\n"
            f"Content-Type: application/octet-stream\r\n\r\n").encode("ascii") + pixels + f"\r\n--{boundary}--\r\n".encode("ascii")
    req = urllib.request.Request(f"http://{host}/api/media/art?id={art_id}", data=body, method="POST")
    req.add_header("Content-Type", f"multipart/form-data; boundary={boundary}")
    if password:
        token = base64.b64encode(f"admin:{password}".encode("utf-8")).decode("ascii")
        req.add_header("Authorization", f"Basic {token}")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.status


class MediaWatcher:
    """Runs the PowerShell helper and pushes what's playing to Ghostlight."""

    def __init__(self, host, password):
        self.host, self.password = host, password
        self.proc = None
        self.lock = threading.Lock()
        self.latest = None          # the last state from the helper
        self.art_id, self.art = 0, None
        self.sent_key = None
        self.next_push = 0.0
        self.interval = MEDIA_KEEPALIVE  # Ghostlight shortens it while its Music page shows
        self.running = False
        self.next_start = 0.0
        self.failing = False

    def _start(self):
        script = MEDIA_HELPER.replace("__CMD_FILE__", MEDIA_CMD_FILE.replace("'", "''")).replace(
            "__PARENT_PID__", str(os.getpid()))
        encoded = base64.b64encode(script.encode("utf-16-le")).decode("ascii")
        flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        self.proc = subprocess.Popen(["powershell.exe", "-NoProfile", "-NonInteractive", "-EncodedCommand", encoded],
                                     stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL,
                                     creationflags=flags, text=True, encoding="utf-8", errors="replace")
        threading.Thread(target=self._read, args=(self.proc,), daemon=True).start()

    def _read(self, proc):
        for line in proc.stdout:
            try:
                data = json.loads(line)
            except ValueError:
                continue
            if "error" in data:
                continue
            art = data.pop("art", None)
            if art:
                try:
                    pixels = art_rgb565(base64.b64decode(art))
                    with self.lock:
                        self.art, self.art_id = pixels, (zlib.crc32(pixels) & 0xFFFFFFFF) or 1
                except Exception as e:  # a bad image just means no art
                    log(f"Now playing: could not read the album art: {e}")
            with self.lock:
                if data.get("title") and art is None and self.latest and \
                        (data.get("title"), data.get("artist")) != (self.latest.get("title"), self.latest.get("artist")):
                    self.art, self.art_id = None, 0  # a new track without art
                self.latest = data

    def tick(self, now, dry_run=False):
        if self.proc is None or self.proc.poll() is not None:
            if now < self.next_start:
                return
            self.next_start = now + 30  # restart at most twice a minute if it keeps dying
            try:
                self._start()
            except OSError as e:
                log(f"Now playing: could not start PowerShell: {e}")
            return
        with self.lock:
            state, art_id, art = self.latest, self.art_id, self.art
        if not state:
            return
        payload = {"app": app_name(state.get("app")), "title": ascii_text(state.get("title"), 70),
                   "artist": ascii_text(state.get("artist"), 54), "album": ascii_text(state.get("album"), 54),
                   "playing": bool(state.get("playing")), "pos": int(state.get("pos") or 0),
                   "dur": int(state.get("dur") or 0), "art_id": art_id}
        key = (payload["title"], payload["artist"], payload["playing"], art_id)
        if key == self.sent_key and now < self.next_push:
            return
        if not payload["title"] and self.sent_key is None:
            return  # nothing playing and nothing shown: no need to tell Ghostlight
        self.next_push = now + self.interval
        if dry_run:
            print("Now playing:", json.dumps(payload))
            self.sent_key = key
            return
        try:
            _, body = send(self.host, self.password, payload, path="/api/media")
            reply = json.loads(body or "{}")
            poll_ms = reply.get("poll_ms")
            if isinstance(poll_ms, int) and poll_ms > 0:
                self.interval = min(max(poll_ms / 1000.0, 0.2), 60.0)
                self.next_push = now + self.interval
            if reply.get("art") and art:
                send_art(self.host, self.password, art_id, art)
            cmd = reply.get("cmd")
            if cmd in ("prev", "toggle", "next"):
                with open(MEDIA_CMD_FILE, "w", encoding="ascii") as f:
                    f.write(cmd)
                self.next_push = now + 0.4  # pick up the result soon
            self.sent_key = key
            if self.failing:
                log("Now playing: sending again")
            self.failing = False
        except (urllib.error.URLError, OSError, ValueError) as e:
            if not self.failing:
                log(f"Now playing: could not send to {self.host}: {e}")
            self.failing = True

    def run(self, dry_run=False):
        """Ticks in its own thread, so the slow usage queries never hold it up."""
        self.running = True
        while self.running:
            try:
                self.tick(time.time(), dry_run)
            except Exception as e:  # never let one bad reading stop Now playing
                log(f"Now playing error: {e}")
            time.sleep(0.1)

    def stop(self):
        self.running = False
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()


def file_sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def fetch_device_info(host, timeout=5):
    with urllib.request.urlopen(f"http://{host}/api/info", timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))


def upload_firmware(host, password, path, timeout=180):
    """POST the .bin to Ghostlight's /update page. Returns (status, text)."""
    with open(path, "rb") as f:
        data = f.read()
    boundary = "ghostlight" + hashlib.sha1(data[:4096]).hexdigest()[:16]
    body = (f"--{boundary}\r\nContent-Disposition: form-data; name=\"firmware\"; "
            f"filename=\"{os.path.basename(path)}\"\r\nContent-Type: application/octet-stream\r\n\r\n"
            ).encode("ascii") + data + f"\r\n--{boundary}--\r\n".encode("ascii")
    req = urllib.request.Request(f"http://{host}/update", data=body, method="POST")
    req.add_header("Content-Type", f"multipart/form-data; boundary={boundary}")
    token = base64.b64encode(f"admin:{password}".encode("utf-8")).decode("ascii")
    req.add_header("Authorization", f"Basic {token}")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.status, resp.read().decode("utf-8", errors="replace")


class FirmwareWatcher:
    """Installs the firmware file on Ghostlight each time the file changes."""

    def __init__(self, path, host, password, status_path=FIRMWARE_STATUS):
        self.path, self.host, self.password, self.status_path = path, host, password, status_path
        self.status = self._load()
        self.seen = None           # (size, mtime) last observed
        self.seen_since = 0.0
        self.seen_sha = None
        self.next_try = 0.0
        if "installed_sha256" not in self.status and os.path.isfile(path):
            # First run: assume the file already there is what Ghostlight runs.
            self.status.update(installed_sha256=file_sha256(path), result="baseline",
                               message="existing file taken as installed", time=time.time())
            self._save()

    def _load(self):
        try:
            with open(self.status_path, encoding="utf-8") as f:
                return json.load(f)
        except (OSError, ValueError):
            return {}

    def _save(self):
        os.makedirs(os.path.dirname(self.status_path), exist_ok=True)
        tmp = self.status_path + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(self.status, f, indent=2)
        os.replace(tmp, self.status_path)

    def _record(self, result, message, **extra):
        self.status.update(result=result, message=message, time=time.time(),
                           time_text=time.strftime("%Y-%m-%d %H:%M:%S"), **extra)
        self._save()
        log(f"firmware: {result}: {message}")

    def tick(self, now):
        try:
            st = os.stat(self.path)
        except OSError:
            return
        sig = (st.st_size, st.st_mtime)
        if sig != self.seen:
            self.seen, self.seen_since, self.seen_sha = sig, now, None
            return
        if now - self.seen_since < FIRMWARE_SETTLE_SECONDS or now < self.next_try:
            return
        if self.seen_sha is None:
            self.seen_sha = file_sha256(self.path)
        sha = self.seen_sha
        if sha == self.status.get("installed_sha256"):
            return
        if sha == self.status.get("sha256") and self.status.get("result") in ("rejected", "gave up"):
            return  # already decided about this file; wait for a new one

        attempts = self.status.get("attempts", 0) if sha == self.status.get("sha256") else 0
        with open(self.path, "rb") as f:
            first = f.read(1)
        if not first or first[0] != ESP_IMAGE_MAGIC or not (64 * 1024 <= st.st_size <= FIRMWARE_MAX_BYTES):
            self._record("rejected", "not an ESP32 app image of a sensible size", sha256=sha, attempts=0)
            return
        if not self.password:
            self._record("waiting", "no device password (set GHOSTLIGHT_PASSWORD)", sha256=sha, attempts=attempts)
            self.next_try = now + FIRMWARE_RETRY_SECONDS
            return

        attempts += 1
        try:
            before = fetch_device_info(self.host).get("build")
        except (urllib.error.URLError, OSError, ValueError):
            before = None
        try:
            status, text = upload_firmware(self.host, self.password, self.path)
        except urllib.error.HTTPError as e:
            detail = e.read().decode("utf-8", errors="replace")[:200]
            hint = " (wrong device password?)" if e.code == 401 else ""
            self._fail(sha, attempts, f"HTTP {e.code}{hint} {detail}".strip())
            return
        except (urllib.error.URLError, OSError) as e:
            self._fail(sha, attempts, f"could not reach {self.host}: {e}")
            return

        # Ghostlight restarts after installing; wait for it to come back.
        info, deadline = None, time.time() + 240
        time.sleep(5)
        while time.time() < deadline:
            try:
                info = fetch_device_info(self.host)
                break
            except (urllib.error.URLError, OSError, ValueError):
                time.sleep(3)
        extra = dict(sha256=sha, attempts=attempts, http_status=status, build_before=before,
                     device_build=info.get("build") if info else None,
                     device_ota_state=info.get("ota_state") if info else None)
        self.status["installed_sha256"] = sha
        if not info:
            self._record("installed", text.strip() + " (device not back yet)", **extra)
        elif before and info.get("build") == before:
            # Accepted, but the old build is running: it crashed and rolled back.
            self._record("rolled back", "Ghostlight accepted the file but is still running the previous build",
                         **extra)
        else:
            self._record("installed", text.strip(), **extra)

    def _fail(self, sha, attempts, message):
        if attempts >= FIRMWARE_MAX_ATTEMPTS:
            self._record("gave up", message, sha256=sha, attempts=attempts)
        else:
            self._record("failed", message + f" (retrying in {FIRMWARE_RETRY_SECONDS // 60} min)",
                         sha256=sha, attempts=attempts)
            self.next_try = time.time() + FIRMWARE_RETRY_SECONDS


def push_once(args, password, sources):
    payload = build_payload(args, sources)
    if not payload["rows"]:  # none wanted or none found: leave the widget to other scripts
        if args.dry_run:
            print("AI usage: nothing to send")
        return
    if args.dry_run:
        print(json.dumps(payload, indent=2))
        return
    stamp = time.strftime("%H:%M:%S")
    try:
        status, text = send(args.host, password, payload)
        summary = ", ".join(f"{r['label']} {r['text']}" for r in payload["rows"])
        print(f"[{stamp}] sent: {summary} -> {status} {text}")
    except urllib.error.HTTPError as e:
        hint = " (wrong or missing device password?)" if e.code == 401 else ""
        print(f"[{stamp}] Ghostlight refused: HTTP {e.code}{hint}", file=sys.stderr)
    except (urllib.error.URLError, OSError) as e:
        print(f"[{stamp}] could not reach {args.host}: {e}", file=sys.stderr)


class PcPusher:
    """Sends PC stats every interval; logs only when sending starts failing or recovers."""

    def __init__(self, host, password, interval):
        self.host, self.password, self.interval = host, password, interval
        self.stats = PcStats()
        self.next = 0.0
        self.failing = False

    def tick(self, now, dry_run=False):
        if now < self.next:
            return
        self.next = now + self.interval
        payload = self.stats.read()
        if dry_run:
            print("PC stats:", json.dumps(payload))
            return
        try:
            send(self.host, self.password, payload, path="/api/pc")
            if self.failing:
                log("PC stats: sending again")
            self.failing = False
        except (urllib.error.URLError, OSError) as e:
            if not self.failing:
                log(f"PC stats: could not send to {self.host}: {e}")
            self.failing = True


def run_push(args):
    log_path = args.log_file or (DEFAULT_LOG if sys.stderr is None else None)
    if log_path:
        start_logging(os.path.abspath(log_path))
        log(f"started: push to {args.host} every {args.watch or 0}s"
            + (f", firmware {os.path.abspath(args.firmware)}" if args.firmware and args.watch else "")
            + f"; logging to {os.path.abspath(log_path)}")
    password = (args.password or os.environ.get("GHOSTLIGHT_PASSWORD")
                or os.environ.get("DESKBUDDY_PASSWORD", ""))  # the old name still works
    sources = Sources()
    firmware = None
    if args.firmware and args.watch and not args.dry_run:
        firmware = FirmwareWatcher(os.path.abspath(args.firmware), args.host, password)
    pc = PcPusher(args.host, password, args.pc_interval) if args.pc_interval > 0 else None
    media = MediaWatcher(args.host, password) if args.watch and not args.no_media and os.name == "nt" else None
    if pc and args.dry_run:
        time.sleep(1)  # CPU load is measured between two readings
    next_push = 0.0
    if media:
        threading.Thread(target=media.run, args=(args.dry_run,), daemon=True).start()
    try:
        _push_loop(args, password, sources, firmware, pc, next_push)
    finally:
        if media:
            media.stop()


def _push_loop(args, password, sources, firmware, pc, next_push):
    while True:
        now = time.time()
        if pc:
            try:
                pc.tick(now, args.dry_run)
            except Exception as e:  # never let a sensor problem stop the usage pushes
                log(f"PC stats error: {e}")
        if now >= next_push:
            try:
                push_once(args, password, sources)
            except Exception as e:  # never let one bad push stop the loop
                log(f"usage push error: {e}")
            if not args.watch:
                return
            next_push = now + args.watch
        if firmware:
            try:
                firmware.tick(time.time())
            except Exception as e:  # never let an update problem stop the usage pushes
                log(f"firmware watcher error: {e}")
            time.sleep(1)
        else:
            wake = next_push if not pc else min(next_push, pc.next)
            time.sleep(max(0.0, wake - time.time()))


def main():
    parser = argparse.ArgumentParser(description="Send AI plan usage and PC stats to Ghostlight.")
    sub = parser.add_subparsers(dest="mode", required=True)

    p_status = sub.add_parser("statusline", help="run as Claude Code's status line command")
    p_status.add_argument("--cache", default=DEFAULT_CACHE, help="where to save Claude's limits")

    p_push = sub.add_parser("push", help="send usage to Ghostlight")
    p_push.add_argument("--host", default="ghostlight.local", help="Ghostlight address (default: ghostlight.local)")
    p_push.add_argument("--password", default="", help="device password (or set GHOSTLIGHT_PASSWORD)")
    p_push.add_argument("--watch", type=int, default=0, metavar="SECONDS", help="keep sending every N seconds")
    p_push.add_argument("--dry-run", action="store_true", help="print the data instead of sending it")
    p_push.add_argument("--cache", default=DEFAULT_CACHE, help="Claude limits cache written by statusline mode")
    p_push.add_argument("--codex-home", default=CODEX_HOME, help="Codex CLI folder (default: ~/.codex)")
    p_push.add_argument("--codex-exe", default=None, help="path to codex.exe (default: found automatically)")
    p_push.add_argument("--ai", type=parse_ai, default="auto", metavar="SERVICES",
                        help="AI usage to send: auto (what's used on this PC), none, or a list from "
                             "claude,chatgpt,opencode,antigravity")
    p_push.add_argument("--no-claude-api", action="store_true",
                        help="don't call Anthropic's usage endpoint; use only the status line cache")
    p_push.add_argument("--pc-interval", type=int, default=3, metavar="SECONDS",
                        help="send PC stats every N seconds with --watch (default 3, 0 = off)")
    p_push.add_argument("--no-media", action="store_true",
                        help="don't send what's playing (Now playing) with --watch")
    p_push.add_argument("--firmware", default=None, metavar="PATH",
                        help="with --watch: install this .bin on Ghostlight whenever it changes")
    p_push.add_argument("--log-file", default=None, metavar="PATH",
                        help="write every message to this file, keeping the newest ~512 KB "
                             f"(default {DEFAULT_LOG} when there is no console, as with pythonw)")

    args = parser.parse_args()
    if args.mode == "statusline":
        run_statusline(args.cache)
    else:
        try:
            run_push(args)
        except KeyboardInterrupt:
            pass
        except Exception:
            # Task Scheduler restarts the task on a non-zero exit, so leave a record
            # of what went wrong before going.
            log("stopping after an unexpected error:\n" + traceback.format_exc().rstrip())
            sys.exit(1)


if __name__ == "__main__":
    main()
