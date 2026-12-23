#!/usr/bin/env python3
"""Automated E2E UI test suite for harbour-music-assistant on the SFDK emulator.

Covers:
  1. Selecting active player "Sailfish OS" and navigating to a playlist
  2. Starting playback on "Sailfish OS"
  3. Pausing playback via UI transport controls
  4. Replacing the playback queue with another playlist
  5. Verifying zero crashes and zero error/warning messages in journal logs

Usage:
  ./scripts/sfdk-test-ui.sh
  # Optional credentials if Sailfish Secrets is locked after emulator reboot:
  MA_SERVER_URL=http://192.168.0.82:8095 MA_USERNAME=user MA_PASSWORD=pass ./scripts/sfdk-test-ui.sh
"""

import os
import re
import struct
import sys
import tempfile
import time
import unittest
import zlib
from pathlib import Path
from typing import Dict, List, Optional, Tuple

ROOT_DIR = Path(__file__).resolve().parent.parent.parent
SCRIPTS_DIR = ROOT_DIR / "scripts"
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

from sfdk_ui import APP_BIN, EmulatorUI  # noqa: E402


CONF_PATH = "/home/defaultuser/.config/harbour-music-assistant/harbour-music-assistant.conf"
COREDUMP_DIR = "/var/cache/core-dumps"

# Coordinates in native 1032x2272 screen space (scaled proportionally if geometry differs).
BASE_W = 1032.0
BASE_H = 2272.0

# HomePage
HOME_PLAYER_CHIP = (300, 260)
HOME_PLAYLISTS_ROW = (516, 1375)

# PlayerPickerPage
PICKER_SECOND_ROW = (300, 440)  # First "Sailfish OS" row below active player if needed

# LibraryListPage (Playlists)
PLAYLIST_ROW_COORDS = [
    (516, 550),   # index 0 (e.g. 160 BPM Mix)
    (516, 720),   # index 1
    (516, 890),   # index 2 (e.g. 70s Rock and Roll Mix)
    (516, 1060),  # index 3
]

# MediaDetailPage (Playlist)
DETAIL_PLAY_BTN = (412, 396)
DETAIL_FIRST_TRACK = (516, 580)

# MiniPlayerBar
MINI_OPEN_NOW_PLAYING = (360, 2180)
MINI_PLAY_PAUSE_BTN = (828, 2180)

# Sailfish Secrets Authorize prompts (after boot / binary update)
SECRETS_ACCESS_CONFIRM = (780, 490)
SECRETS_AUTH_CONFIRM = (765, 324)

# ConnectPage
CONNECT_URL_FIELD = (300, 830)
CONNECT_USER_FIELD = (300, 1136)
CONNECT_PASS_FIELD = (300, 1320)
CONNECT_SUBMIT_BTN = (516, 1590)

# In-page Silica PageStack back-swipe (avoid x < 40 system cover minimize edge)
PAGE_BACK_SWIPE = (150, 1100, 750, 1100)


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def decode_png_rgb(path: Path) -> Tuple[int, int, bytes]:
    """Decode an 8-bit RGB/RGBA PNG into raw RGB bytes using Python stdlib only."""
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"Not a PNG file: {path}")

    pos = 8
    width = height = bit_depth = color_type = 0
    idat_parts: List[bytes] = []
    while pos < len(data):
        length = struct.unpack(">I", data[pos:pos + 4])[0]
        ctype = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            width, height, bit_depth, color_type, _, _, _ = struct.unpack(">IIBBBBB", chunk)
        elif ctype == b"IDAT":
            idat_parts.append(chunk)
        elif ctype == b"IEND":
            break

    if bit_depth != 8 or color_type not in (2, 6):
        raise ValueError(f"Unsupported PNG format bit_depth={bit_depth} color_type={color_type}")

    bpp = 3 if color_type == 2 else 4
    stride = width * bpp
    raw = zlib.decompress(b"".join(idat_parts))

    rgb = bytearray(width * height * 3)
    prev = bytearray(stride)
    idx = 0
    out_idx = 0
    for _ in range(height):
        ftype = raw[idx]
        idx += 1
        row = bytearray(raw[idx:idx + stride])
        idx += stride

        if ftype == 1:
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif ftype == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif ftype == 3:
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif ftype == 4:
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                up = prev[i]
                upleft = prev[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + _paeth(left, up, upleft)) & 0xFF

        if bpp == 3:
            rgb[out_idx:out_idx + width * 3] = row
        else:
            for x in range(width):
                s = x * 4
                d = out_idx + x * 3
                rgb[d:d + 3] = row[s:s + 3]
        out_idx += width * 3
        prev = row

    return width, height, bytes(rgb)


def image_diff_fraction(
    shot_a: Path,
    shot_b: Path,
    region_norm: Tuple[float, float, float, float] = (0.0, 0.0, 1.0, 1.0),
    pixel_threshold: int = 18,
) -> float:
    """Return fraction of pixels in normalized box [x0,y0,x1,y1] that changed."""
    wa, ha, rgba = decode_png_rgb(shot_a)
    wb, hb, rgbb = decode_png_rgb(shot_b)
    if (wa, ha) != (wb, hb):
        return 1.0

    x0 = max(0, int(region_norm[0] * wa))
    y0 = max(0, int(region_norm[1] * ha))
    x1 = min(wa, int(region_norm[2] * wa))
    y1 = min(ha, int(region_norm[3] * ha))

    changed = 0
    total = 0
    for y in range(y0, y1, 2):
        row_off = y * wa * 3
        for x in range(x0, x1, 2):
            off = row_off + x * 3
            if (
                abs(rgba[off] - rgbb[off]) > pixel_threshold
                or abs(rgba[off + 1] - rgbb[off + 1]) > pixel_threshold
                or abs(rgba[off + 2] - rgbb[off + 2]) > pixel_threshold
            ):
                changed += 1
            total += 1
    return (changed / total) if total else 0.0


def parse_mpris_properties(raw_output: str) -> Dict[str, object]:
    """Parse dbus-send GetAll output for org.mpris.MediaPlayer2.Player."""
    props: Dict[str, object] = {}
    lines = raw_output.splitlines()
    i = 0
    while i < len(lines):
        line = lines[i]
        m_key = re.match(r'^\s*string "([^"]+)"\s*$', line)
        if m_key and i + 1 < len(lines):
            key = m_key.group(1)
            nxt = lines[i + 1]
            if "variant" in nxt:
                m_str = re.search(r'string "(.*)"', nxt)
                m_bool = re.search(r'boolean (true|false)', nxt)
                m_int = re.search(r'int64 (-?\d+)', nxt)
                m_obj = re.search(r'object path "([^"]+)"', nxt)
                m_dbl = re.search(r'double ([-0-9.eE+]+)', nxt)
                if m_str:
                    props[key] = m_str.group(1)
                elif m_bool:
                    props[key] = m_bool.group(1) == "true"
                elif m_int:
                    props[key] = int(m_int.group(1))
                elif m_obj:
                    props[key] = m_obj.group(1)
                elif m_dbl:
                    props[key] = float(m_dbl.group(1))
        i += 1
    return props


class TestPlaybackFlow(unittest.TestCase):
    """Automated E2E UI test suite for playlist playback and queue replacement."""

    ui: EmulatorUI
    tmp_dir: tempfile.TemporaryDirectory
    test_start_ts: str
    app_pid: str = ""
    initial_coredumps: set
    saved_conf: Optional[str] = None
    playlist1_track_title: str = ""
    playlist1_track_id: str = ""

    @classmethod
    def setUpClass(cls) -> None:
        cls.ui = EmulatorUI()
        cls.ui.ensure_running()
        cls.tmp_dir = tempfile.TemporaryDirectory(prefix="ma-ui-tests-")

        # Record baseline time, crashdumps, and config before touching emulator state.
        cls.test_start_ts = cls.ui.ssh_run(cls.ui.ssh_user, "date '+%Y-%m-%d %H:%M:%S'").strip()
        cls.initial_coredumps = set(cls._list_coredumps())
        cls.saved_conf = cls._read_conf()
        cls._configure_sailfish_os_player_in_conf()

        cls.ui.keep_awake(True)
        try:
            cls.app_pid = cls.ui.launch(keep_awake_on=True, wait_s=3.5)
            if not cls.app_pid:
                raise AssertionError("harbour-music-assistant failed to start on emulator")

            cls._ensure_connected_and_ready()
        except Exception:
            cls._cleanup_emulator_state()
            raise

    @classmethod
    def _cleanup_emulator_state(cls) -> None:
        try:
            cls.ui.stop()
        finally:
            if cls.saved_conf is not None:
                cls.ui.ssh_run(
                    cls.ui.ssh_user,
                    f"cat > {CONF_PATH}",
                    stdin_data=cls.saved_conf,
                )
            try:
                cls.ui.keep_awake(False)
            except Exception:
                pass
            cls.tmp_dir.cleanup()

    @classmethod
    def tearDownClass(cls) -> None:
        try:
            # Pause playback cleanly if active before stopping the app.
            mpris = cls._query_mpris()
            if mpris.get("PlaybackStatus") == "Playing":
                cls._tap_scaled(*MINI_PLAY_PAUSE_BTN)
                time.sleep(1.0)
        except Exception:
            pass
        cls._cleanup_emulator_state()

    @classmethod
    def _scale_xy(cls, x: int, y: int) -> Tuple[int, int]:
        geom = cls.ui.geometry()
        return int(round(x * geom["width"] / BASE_W)), int(round(y * geom["height"] / BASE_H))

    @classmethod
    def _tap_scaled(cls, x: int, y: int) -> None:
        sx, sy = cls._scale_xy(x, y)
        cls.ui.click(sx, sy)

    @classmethod
    def _swipe_scaled(cls, x1: int, y1: int, x2: int, y2: int, duration_ms: int = 300) -> None:
        sx1, sy1 = cls._scale_xy(x1, y1)
        sx2, sy2 = cls._scale_xy(x2, y2)
        cls.ui.swipe(sx1, sy1, sx2, sy2, duration_ms=duration_ms)

    @classmethod
    def _take_shot(cls, name: str) -> Path:
        out = Path(cls.tmp_dir.name) / f"{name}.png"
        cls.ui.screenshot(str(out))
        return out

    @classmethod
    def _read_conf(cls) -> Optional[str]:
        out = cls.ui.ssh_run(cls.ui.ssh_user, f"cat {CONF_PATH} 2>/dev/null || true")
        return out if out.strip() else None

    @classmethod
    def _configure_sailfish_os_player_in_conf(cls) -> None:
        """Ensure Sailfish OS local Sendspin player is selected before playback."""
        if not cls.saved_conf:
            return
        m = re.search(r"(?m)^clientId=(.+)$", cls.saved_conf)
        if not m:
            return
        client_id = m.group(1).strip()
        if not client_id:
            return

        updated = cls.saved_conf
        if re.search(r"(?m)^lastPlayerId=", updated):
            updated = re.sub(r"(?m)^lastPlayerId=.*$", f"lastPlayerId={client_id}", updated)
        elif "[players]" in updated:
            updated = updated.replace("[players]\n", f"[players]\nlastPlayerId={client_id}\n", 1)
        else:
            updated += f"\n[players]\nlastPlayerId={client_id}\n"

        if re.search(r"(?m)^enabled=", updated):
            updated = re.sub(r"(?m)^enabled=.*$", "enabled=true", updated)
        elif "[sendspin]" in updated:
            updated = updated.replace("[sendspin]\n", "[sendspin]\nenabled=true\n", 1)

        cls.ui.ssh_run(cls.ui.ssh_user, f"cat > {CONF_PATH}", stdin_data=updated)

    @classmethod
    def _list_coredumps(cls) -> List[str]:
        out = cls.ui.ssh_run(
            "root",
            f"ls -1 {COREDUMP_DIR} 2>/dev/null || true",
        )
        return [line.strip() for line in out.splitlines() if line.strip()]

    @classmethod
    def _query_mpris(cls) -> Dict[str, object]:
        py = (
            "import os, subprocess\n"
            "env = dict(os.environ, DBUS_SESSION_BUS_ADDRESS='unix:path=/run/user/100000/dbus/user_bus_socket')\n"
            "names = subprocess.check_output(['dbus-send', '--session', '--dest=org.freedesktop.DBus', "
            "'--type=method_call', '--print-reply', '/org/freedesktop/DBus', 'org.freedesktop.DBus.ListNames'], env=env, text=True)\n"
            "svcs = [l.split('\"')[1] for l in names.splitlines() if 'mpris' in l.lower() and 'music-assistant' in l.lower()]\n"
            "if svcs:\n"
            "    print(subprocess.check_output(['dbus-send', '--session', '--dest=' + svcs[0], '--type=method_call', "
            "'--print-reply', '/org/mpris/MediaPlayer2', 'org.freedesktop.DBus.Properties.GetAll', "
            "'string:org.mpris.MediaPlayer2.Player'], env=env, text=True))\n"
        )
        out = cls.ui.ssh_run(cls.ui.ssh_user, "python3 -", stdin_data=py)
        if not out.strip():
            return {}
        return parse_mpris_properties(out)

    @classmethod
    def _wait_for_mpris(cls, predicate, timeout_s: float = 12.0, poll_s: float = 0.5) -> Dict[str, object]:
        deadline = time.monotonic() + timeout_s
        last: Dict[str, object] = {}
        while time.monotonic() < deadline:
            last = cls._query_mpris()
            if last and predicate(last):
                return last
            time.sleep(poll_s)
        return last

    @classmethod
    def _wait_for_ui_change(
        cls,
        baseline_shot: Path,
        label: str,
        region_norm: Tuple[float, float, float, float] = (0.0, 0.0, 1.0, 1.0),
        min_diff: float = 0.02,
        timeout_s: float = 6.0,
    ) -> Path:
        deadline = time.monotonic() + timeout_s
        attempt = 0
        while time.monotonic() < deadline:
            attempt += 1
            shot = cls._take_shot(f"{label}_{attempt}")
            diff = image_diff_fraction(baseline_shot, shot, region_norm=region_norm)
            if diff >= min_diff:
                return shot
            time.sleep(0.4)
        raise AssertionError(
            f"UI did not respond visually within {timeout_s}s for '{label}' (region={region_norm})"
        )

    @classmethod
    def _ensure_connected_and_ready(cls) -> None:
        """Wait for HomePage auto-connect or log in if MA credentials env vars are set."""
        # If Sailfish Secrets AccessControl dialog appears, confirm it cleanly.
        time.sleep(1.5)
        mpris = cls._query_mpris()
        if mpris.get("CanControl"):
            return

        # If credentials were provided in env, check if ConnectPage needs explicit login.
        server_url = os.environ.get("MA_SERVER_URL", "").strip()
        username = os.environ.get("MA_USERNAME", "").strip()
        password = os.environ.get("MA_PASSWORD", "")
        token = os.environ.get("MA_TOKEN", "").strip()

        # Wait up to 8s for auto-connect + Sendspin registration (CanControl == True).
        mpris = cls._wait_for_mpris(lambda p: bool(p.get("CanControl")), timeout_s=8.0)
        if mpris.get("CanControl"):
            return

        if username and password:
            if server_url:
                cls._tap_scaled(*CONNECT_URL_FIELD)
                time.sleep(0.3)
                cls.ui.text(server_url, clear=True)
            cls._tap_scaled(*CONNECT_USER_FIELD)
            time.sleep(0.3)
            cls.ui.text(username, clear=True)
            cls._tap_scaled(*CONNECT_PASS_FIELD)
            time.sleep(0.3)
            cls.ui.text(password, clear=True)
            cls._tap_scaled(*CONNECT_SUBMIT_BTN)
            mpris = cls._wait_for_mpris(lambda p: bool(p.get("CanControl")), timeout_s=15.0)
            if mpris.get("CanControl"):
                return

        if token and server_url:
            raise AssertionError(
                "Token UI login requires switching Sign-in Method combo box; "
                "use MA_USERNAME + MA_PASSWORD or unlock Sailfish Secrets on the emulator."
            )

        raise AssertionError(
            "App did not connect and register local 'Sailfish OS' player (MPRIS CanControl=False). "
            "Either sign in once on the emulator (if Sailfish Secrets locked after reboot) "
            "or set MA_SERVER_URL, MA_USERNAME, and MA_PASSWORD."
        )

    def _assert_no_crash_or_log_errors(self) -> None:
        pids = self.ui.ssh_run(self.ui.ssh_user, f"pgrep -f '^{APP_BIN}' || true").strip()
        self.assertEqual(
            pids.splitlines()[0] if pids else "",
            self.app_pid.splitlines()[0],
            f"App PID changed or exited unexpectedly (expected {self.app_pid}, got {pids!r})",
        )

        new_cores = set(self._list_coredumps()) - self.initial_coredumps
        self.assertFalse(
            new_cores,
            f"Crashdump(s) captured on emulator during test run: {sorted(new_cores)}",
        )

        logs = self.ui.ssh_run(
            self.ui.ssh_user,
            f"journalctl --since '{self.test_start_ts}' --no-pager "
            "SYSLOG_IDENTIFIER=harbour-music-assistant "
            "+ SYSLOG_IDENTIFIER=sailjail "
            "+ SYSLOG_IDENTIFIER=rich-core-dumper",
        )
        bad_lines: List[str] = []
        error_re = re.compile(
            r"(\[W\]|\[C\]|\[F\]|QML .*Error|TypeError:|ReferenceError:|segfault|ANOM_ABEND|rich-core:)"
        )
        for line in logs.splitlines():
            # Ignore informational firejail startup note unrelated to app errors.
            if "Warning: /usr/bin/bwrap was not disabled" in line:
                continue
            if error_re.search(line):
                bad_lines.append(line)
        self.assertFalse(
            bad_lines,
            "Error/warning messages detected in emulator journal:\n" + "\n".join(bad_lines),
        )

    def test_01_select_sailfish_os_player_and_playlist(self) -> None:
        """Select active device 'Sailfish OS', open Playlists, and open Playlist 1."""
        mpris = self._wait_for_mpris(lambda p: bool(p.get("CanControl")), timeout_s=10.0)
        self.assertTrue(
            mpris.get("CanControl"),
            f"Local 'Sailfish OS' Sendspin player is not active/controllable in MPRIS: {mpris}",
        )

        home_shot = self._take_shot("home")
        self._tap_scaled(*HOME_PLAYLISTS_ROW)
        playlists_shot = self._wait_for_ui_change(home_shot, "playlists_list")

        pl1_idx = int(os.environ.get("MA_PLAYLIST_1_INDEX", "0"))
        pl1_xy = PLAYLIST_ROW_COORDS[pl1_idx]
        self._tap_scaled(*pl1_xy)
        self._wait_for_ui_change(playlists_shot, "playlist1_detail")
        time.sleep(0.8)
        self._assert_no_crash_or_log_errors()

    def test_02_start_playback(self) -> None:
        """Start playback of Playlist 1 and verify playback state and progression."""
        before_play = self._take_shot("before_play")
        self._tap_scaled(*DETAIL_PLAY_BTN)

        mpris = self._wait_for_mpris(
            lambda p: p.get("PlaybackStatus") == "Playing"
            and bool(p.get("xesam:title"))
            and p.get("mpris:trackid", "/org/mpris/MediaPlayer2/TrackList/NoTrack")
            != "/org/mpris/MediaPlayer2/TrackList/NoTrack",
            timeout_s=15.0,
        )
        self.assertEqual(
            mpris.get("PlaybackStatus"),
            "Playing",
            f"Expected PlaybackStatus=='Playing' after tapping Play, got: {mpris}",
        )
        title = str(mpris.get("xesam:title", ""))
        track_id = str(mpris.get("mpris:trackid", ""))
        self.assertTrue(title, f"Expected non-empty track title in MPRIS metadata: {mpris}")

        TestPlaybackFlow.playlist1_track_title = title
        TestPlaybackFlow.playlist1_track_id = track_id

        # Verify MiniPlayerBar reacted visually (bottom 10% of screen).
        self._wait_for_ui_change(before_play, "mini_player_playing", region_norm=(0.0, 0.90, 1.0, 1.0))

        # Verify playback position progresses over 2 seconds.
        pos_start = int(mpris.get("Position", 0))
        time.sleep(2.2)
        mpris_later = self._query_mpris()
        pos_later = int(mpris_later.get("Position", 0))
        self.assertGreater(
            pos_later,
            pos_start,
            f"Playback position did not advance while Playing (start={pos_start}, later={pos_later})",
        )
        self._assert_no_crash_or_log_errors()

    def test_03_pause_playback(self) -> None:
        """Pause active playback via MiniPlayerBar and verify playback stops advancing."""
        before_pause = self._take_shot("before_pause")
        self._tap_scaled(*MINI_PLAY_PAUSE_BTN)

        mpris = self._wait_for_mpris(
            lambda p: p.get("PlaybackStatus") == "Paused",
            timeout_s=10.0,
        )
        self.assertEqual(
            mpris.get("PlaybackStatus"),
            "Paused",
            f"Expected PlaybackStatus=='Paused' after tapping Pause, got: {mpris}",
        )

        # Verify MiniPlayerBar button icon visually toggled.
        self._wait_for_ui_change(
            before_pause,
            "mini_player_paused",
            region_norm=(0.70, 0.92, 0.92, 0.99),
            min_diff=0.01,
        )

        # Verify position stops advancing while paused.
        pos_a = int(mpris.get("Position", 0))
        time.sleep(2.0)
        pos_b = int(self._query_mpris().get("Position", 0))
        self.assertLessEqual(
            abs(pos_b - pos_a),
            300_000,
            f"Playback position kept advancing while Paused (a={pos_a}, b={pos_b})",
        )
        self._assert_no_crash_or_log_errors()

    def test_04_replace_queue_with_another_playlist(self) -> None:
        """Navigate back, open Playlist 2, and replace playback queue with it."""
        pl1_detail = self._take_shot("pl1_before_back")
        self._swipe_scaled(*PAGE_BACK_SWIPE, duration_ms=250)
        playlists_shot = self._wait_for_ui_change(pl1_detail, "back_to_playlists")

        pl2_idx = int(os.environ.get("MA_PLAYLIST_2_INDEX", "2"))
        pl2_xy = PLAYLIST_ROW_COORDS[pl2_idx]
        self._tap_scaled(*pl2_xy)
        self._wait_for_ui_change(playlists_shot, "playlist2_detail")
        time.sleep(1.0)

        # Tapping a track inside Playlist MediaDetailPage invokes playMedia(playlistUri, "replace", false, trackUri).
        self._tap_scaled(*DETAIL_FIRST_TRACK)

        mpris = self._wait_for_mpris(
            lambda p: p.get("PlaybackStatus") == "Playing"
            and (
                str(p.get("xesam:title", "")) != self.playlist1_track_title
                or str(p.get("mpris:trackid", "")) != self.playlist1_track_id
            ),
            timeout_s=15.0,
        )
        self.assertEqual(
            mpris.get("PlaybackStatus"),
            "Playing",
            f"Expected PlaybackStatus=='Playing' after replacing queue, got: {mpris}",
        )
        new_title = str(mpris.get("xesam:title", ""))
        new_track_id = str(mpris.get("mpris:trackid", ""))
        self.assertTrue(
            (new_title and new_title != self.playlist1_track_title)
            or (new_track_id and new_track_id != self.playlist1_track_id),
            f"Queue/playlist did not change after Replace Queue: old=({self.playlist1_track_title}, "
            f"{self.playlist1_track_id}), new=({new_title}, {new_track_id})",
        )

        # Verify UI remains responsive when opening NowPlayingPage.
        detail2_shot = self._take_shot("pl2_playing")
        self._tap_scaled(*MINI_OPEN_NOW_PLAYING)
        self._wait_for_ui_change(detail2_shot, "now_playing")
        self._assert_no_crash_or_log_errors()

    def test_05_no_crashes_or_log_errors_warnings(self) -> None:
        """Final check confirming zero crashes and zero warnings/errors in journal."""
        self._assert_no_crash_or_log_errors()


if __name__ == "__main__":
    unittest.main(verbosity=2)
