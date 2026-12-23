# harbour-music-assistant

Native Sailfish OS client for **Music Assistant** (2.7+ / 2.8+, API `schema_version >= 28`), built with **C++17** and **QML / Sailfish Silica**.

## Features

- **Server Discovery & Secure Auth**: LAN mDNS discovery (`_mass._tcp.local`, `_sendspin-server._tcp.local`), manual `http(s)://` URL entry, **WebRTC Remote Access** via Music Assistant Remote ID (`wss://signaling.music-assistant.io/ws` + static `libdatachannel` with DTLS certificate pinning, `ma-api`, `http_proxy`, and `sendspin` DataChannels), username/password or Long-Lived Access Token login, `Sailfish.Secrets` credential storage, and opt-in SHA-256 self-signed TLS certificate pinning.
- **Full Library Browsing & Search**: Home/Discover (*Recently Played*, *In Progress*, *Recommendations*), Artists, Albums, Tracks, Playlists, Radios, Podcasts, Audiobooks, hierarchical provider folders (`music/browse`), and debounced cross-provider search (`music/search`).
- **Queue, Players & Group Sync**: Play Now, Replace Queue, Play Next, Add to Queue, Start Radio, live queue reordering/removal, per-player volume/mute/power controls, group leader resolution, and group member editing.
- **Local & Bluetooth Playback (Sendspin)**: Built-in `player@v1` / `controller@v1` / `metadata@v1` / `artwork@v1` client supporting MA Proxy (`:8095/sendspin`) and Direct Noise_KKpsk2 (`:8927/sendspin`) modes, streaming **FLAC** (`dr_flac`), **Opus** (static `libopus`), and **PCM** on dedicated decoder and `QAudioOutput` threads with NTP-style clock sync, `libkeepalive` background playback, `Amber.Mpris 1.0` lockscreen/AVRCP controls, and Bluetooth A2DP latency calibration + disconnect auto-pause.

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
