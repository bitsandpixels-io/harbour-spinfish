# harbour-music-assistant

Native Sailfish OS client for **Music Assistant** (2.7+ / 2.8+, API `schema_version >= 28`), built with **C++17** and **QML / Sailfish Silica**.

## Features

- **Server Discovery & Secure Auth**: LAN mDNS discovery (`_mass._tcp.local`, `_sendspin-server._tcp.local`), manual `http(s)://` URL entry, username/password or Long-Lived Access Token login, `Sailfish.Secrets` credential storage, and opt-in SHA-256 self-signed TLS certificate pinning.
- **Full Library Browsing & Search**: Home/Discover (*Recently Played*, *In Progress*, *Recommendations*), Artists, Albums, Tracks, Playlists, Radios, Podcasts, Audiobooks, hierarchical provider folders (`music/browse`), and debounced cross-provider search (`music/search`).
- **Queue, Players & Group Sync**: Play Now, Replace Queue, Play Next, Add to Queue, Start Radio, live queue reordering/removal, per-player volume/mute/power controls, group leader resolution, and group member editing.
- **Local & Bluetooth Playback (Sendspin)**: Built-in `player@v1` / `controller@v1` / `metadata@v1` / `artwork@v1` client supporting MA Proxy (`:8095/sendspin`) and Direct Noise_KKpsk2 (`:8927/sendspin`) modes, streaming **FLAC** (`dr_flac`), **Opus** (static `libopus`), and **PCM** on dedicated decoder and `QAudioOutput` threads with NTP-style clock sync, `libkeepalive` background playback, `Amber.Mpris 1.0` lockscreen/AVRCP controls, and Bluetooth A2DP latency calibration + disconnect auto-pause.

## Building & Testing

Requires Sailfish OS SDK (`sfdk`) targeting `SailfishOS-5.1.0.11-{aarch64,armv7hl,i486}`:

```bash
# Build RPMs and run Harbour / rpmlint / rpmspec checks across all architectures
./scripts/sfdk-build.sh

# Build and run unit tests (i486 target)
mkdir -p build/test-i486 && cd build/test-i486
/home/lukasz/Applications/SailfishOS/bin/sfdk -c target=SailfishOS-5.1.0.11-i486 build-shell \
    bash -c 'cmake ../.. -DBUILD_TESTING=ON && make -j8 && ctest --output-on-failure'
```

Set `SFDK_BIN=/path/to/sfdk` if your Sailfish SDK is installed in a custom location.
