<p align="center">
<img src="icons/172x172/harbour-music-assistant.png" alt="Application Logo" />
<h1>Music Assistant for Sailfish OS</h1>
<h2>Native Sailfish OS client for **Music Assistant**, with local on-device playback</h2>
</p>

---



## Features

- **Server Discovery & Secure Auth**: LAN mDNS discovery (`_mass._tcp.local`, `_sendspin-server._tcp.local`), manual `http(s)://` URL entry, **WebRTC Remote Access** via Music Assistant Remote ID (`wss://signaling.music-assistant.io/ws` + static `libdatachannel` with DTLS certificate pinning, `ma-api`, `http_proxy`, and `sendspin` DataChannels), username/password or Long-Lived Access Token login, `Sailfish.Secrets` credential storage, and opt-in SHA-256 self-signed TLS certificate pinning.
- **Full Library Browsing & Search**: Home/Discover (*Recently Played*, *In Progress*, *Recommendations*), Artists, Albums, Tracks, Playlists, Radios, Podcasts, Audiobooks, hierarchical provider folders (`music/browse`), and debounced cross-provider search (`music/search`).
- **Queue, Players & Group Sync**: Play Now, Replace Queue, Play Next, Add to Queue, Start Radio, live queue reordering/removal, per-player volume/mute/power controls, group leader resolution, and group member editing.
- **Local & Bluetooth Playback (Sendspin)**: Built-in `player@v1` / `controller@v1` / `metadata@v1` / `artwork@v1` client supporting MA Proxy (`:8095/sendspin`) and Direct Noise_KKpsk2 (`:8927/sendspin`) modes, streaming **FLAC** (`dr_flac`), **Opus** (static `libopus`), and **PCM** on dedicated decoder and `QAudioOutput` threads with NTP-style clock sync, `libkeepalive` background playback, `Amber.Mpris 1.0` lockscreen/AVRCP controls, and Bluetooth A2DP latency calibration + disconnect auto-pause.

## Requirements

(2.7+ / 2.8+, API `schema_version >= 28`), built with **C++17** and **QML / Sailfish Silica**.

## Building, Signing & Testing

Requires Sailfish OS SDK (`sfdk`). To preserve forward ABI compatibility across Sailfish OS releases, build release RPMs against the oldest supported SDK target (`SFOS_VERSION=4.5.0.24` or the oldest installed SDK target):

```bash
# Run i486 ctest suite, build RPMs, and verify Harbour / rpmlint / rpmspec (0 errors, 0 warnings)
./scripts/sfdk-build.sh

# Run unit tests only (i486 target)
./scripts/sfdk-build.sh --test-only

# Build GPG-signed release RPMs and verify with rpm -K
./scripts/sfdk-build.sh --sign

# Build and run unit tests manually (i486 target)
mkdir -p build/test-i486 && cd build/test-i486
sfdk -c target=SailfishOS-5.1.0.11-i486 build-shell \
    bash -c 'cmake ../.. -DBUILD_TESTING=ON && make -j8 && ctest --output-on-failure'
```

To configure external GPG package signing:

```bash
gpg --full-generate-key
sfdk config --global --push package.signing.user <gpg-key-id>
# Store passphrase in a chmod 0600 file outside this git repository:
sfdk config --global --push package.signing-passphrase-file /path/to/passphrase.txt
```

Set `SFDK_BIN=/path/to/sfdk` or `SFOS_VERSION=<version>` if needed.

## Debugging on the SFDK Emulator

Use [`scripts/sfdk-debug.sh`](scripts/sfdk-debug.sh) to configure and debug the application on the Sailfish OS emulator with full debug symbols (`-debuginfo` / `-debugsource`), `sp-rich-core` crashdump capture, GDB/QML stacktraces, and live `systemd-journald` streaming:

```bash
# 1. One-time emulator & SFDK setup (sets default device, installs sp-rich-core,
#    sp-rich-core-postproc, gdb, gdb-qml-stacktrace, configures persistent
#    unthrottled journald + full core/stacktrace capture)
./scripts/sfdk-debug.sh setup

# 2. Build debug RPMs (+ -debuginfo / -debugsource) and deploy to the emulator
./scripts/sfdk-debug.sh deploy

# 3. Launch under Sailjail and stream live application logs from the emulator
./scripts/sfdk-debug.sh run

# Stream emulator journal without relaunching (--all for full system journal)
./scripts/sfdk-debug.sh journal

# Attach GDB via sfdk debug (or 'gdb start' / 'gdb load-core')
./scripts/sfdk-debug.sh gdb attach
./scripts/sfdk-debug.sh gdb start

# Inspect, pull, or debug captured crashdumps (/var/cache/core-dumps/*.rcore.lzo)
./scripts/sfdk-debug.sh crashdumps list
./scripts/sfdk-debug.sh crashdumps inspect
./scripts/sfdk-debug.sh crashdumps pull
./scripts/sfdk-debug.sh gdb load-core
```

### UI Remote Control & Automated Tests

Use [`scripts/sfdk-ui.sh`](scripts/sfdk-ui.sh) (CLI) or [`scripts/sfdk_ui.py`](scripts/sfdk_ui.py) (`EmulatorUI` Python class) to drive touch, swipe, keyboard, and screenshot operations via a persistent `/dev/uinput` daemon (`sfdk-ui-inputd`) on the emulator:

```bash
# 1. Install and start sfdk-ui-inputd (virtual touch + keyboard) on the emulator
./scripts/sfdk-ui.sh setup

# 2. Wake/unlock display and launch the app
./scripts/sfdk-ui.sh launch

# 3. Remote input operations (native 1032x2272 coords, --norm 0..1, or --shot screenshot coords)
./scripts/sfdk-ui.sh click 300 830
./scripts/sfdk-ui.sh long-press 300 830
./scripts/sfdk-ui.sh swipe 516 1400 516 900 --duration-ms 250
./scripts/sfdk-ui.sh scroll down
./scripts/sfdk-ui.sh edge-swipe left
./scripts/sfdk-ui.sh text "http://192.168.0.82:8095" --clear
./scripts/sfdk-ui.sh key enter

# 4. Capture PNG screenshot and inspect status
./scripts/sfdk-ui.sh screenshot build/screenshots/screen.png
./scripts/sfdk-ui.sh status
```

#### Automated UI E2E Test Cases ([`tests/ui/test_playback_flow.py`](tests/ui/test_playback_flow.py))

Covers selecting the `"Sailfish OS"` active player, opening a playlist, starting playback, pausing playback, replacing the playback queue with another playlist, UI responsiveness (visual screenshot diffs), and zero crashes/warnings/errors in `journalctl`:

```bash
# Run automated UI E2E test suite (use --setup on first run)
./scripts/sfdk-test-ui.sh

# Optional: supply login credentials if Sailfish Secrets is locked after emulator reboot
MA_SERVER_URL=http://192.168.0.82:8095 MA_USERNAME=<user> MA_PASSWORD=<pass> ./scripts/sfdk-test-ui.sh
```

## Version Management

The single source of truth for the application version is [`VERSION`](VERSION). CMake reads `VERSION` at configure time to generate `AppVersion.h` for C++ (`QCoreApplication::applicationVersion()`, HTTP `User-Agent`, and Sendspin `software_version`).

```bash
# Verify VERSION and RPM spec are in sync
./scripts/sync-version.sh --check

# Propagate manual edits to VERSION into rpm/harbour-music-assistant.spec
./scripts/sync-version.sh

# Bump version (patch | minor | major | X.Y.Z), sync spec, commit, and create annotated tag vX.Y.Z
./scripts/bump-version.sh patch -m "Bug fixes and stability improvements"
```

## CI / CD & Automated Releases

GitHub Actions workflows in [`.github/workflows/`](.github/workflows/) run on standard `ubuntu-latest` runners using only MIT-licensed official GitHub actions, GitHub CLI (`gh`), and the official Sailfish OS Platform SDK (`https://releases.sailfishos.org/sdk/`):

- **CI ([`ci.yml`](.github/workflows/ci.yml))**: Runs on pushes and pull requests to `main`/`master`. Verifies `VERSION` ↔ `.spec` synchronization, runs the `i486` `ctest` unit test suite, and builds + validates (`harbour`, `rpmlint`, `rpmspec`) RPM packages for `aarch64`, `armv7hl`, and `i486`.
- **Release ([`release.yml`](.github/workflows/release.yml))**: Runs on `v*` tags (or manual dispatch). Verifies that the tag matches `VERSION`, runs the `i486` unit test suite, builds and validates RPMs for all three architectures (`aarch64`, `armv7hl`, `i486`), generates `SHA256SUMS.txt`, and publishes a GitHub Release with all RPM assets attached.
- **Optional GPG Signing in CI**: Configure `RPM_GPG_PRIVATE_KEY` (and `RPM_GPG_PASSPHRASE` if the key is passphrase-protected) in repository secrets to automatically sign release RPMs with GnuPG (`rpmsign`) and attach `RPM-GPG-KEY.asc`.
