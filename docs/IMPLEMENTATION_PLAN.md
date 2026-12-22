# Implementation Plan: `harbour-music-assistant` (Native Sailfish OS Music Assistant Client)

**Target Platform:** Sailfish OS 5.1+ (Qt 5.6.3, Sailfish Silica 1.0, GCC 13.4.0 / C++17, `aarch64` / `armv7hl` / `i486`)  
**Target Server:** Music Assistant Server 2.7+ / 2.8+ (API `schema_version >= 28`, Sendspin protocol)  
**Packaging:** Jolla Harbour-compliant RPM (`harbour-music-assistant`)  
**Plan Status:** Reviewed & Approved (Consensus reached with `plan-reviewer` sub-agent)

---

## 1. Executive Summary & Architectural Goals

`harbour-music-assistant` is a native Sailfish OS client for **Music Assistant**, built in **C++17** and **QML/Silica** without web views or cross-platform mobile runtime wrappers. It provides feature parity with the core user workflows of the official [`music-assistant/mobile-app`](https://github.com/music-assistant/mobile-app) while adhering strictly to Sailfish OS UX conventions, Sailjail sandboxing, and Jolla Harbour RPM validation rules.

### Core Capabilities
1. **Remote & Local Server Connectivity**:
   - Connect to a Music Assistant instance via direct URL (`http(s)://host:port` -> `ws(s)://host:port/ws`), LAN mDNS discovery (`_mass._tcp.local`, `_sendspin-server._tcp.local`), or VPN/Tailscale/WireGuard/reverse-proxy TLS (with opt-in SHA-256 certificate pinning for self-signed homelab certificates).
   - Authenticate via Music Assistant username/password (`POST /auth/login`) or Long-Lived Access Token (`auth` WebSocket command), persisting credentials securely in `Sailfish.Secrets` (`libsailfishsecrets`).
   - Isolate network transport behind `IMaTransport`, `IMaImageFetcher`, and `ISendspinTransport` interfaces so a future **WebRTC remote access transport** (`wss://signaling.music-assistant.io/ws` via `libdatachannel`) can be added in a later phase without refactoring domain models or Silica UI.
2. **Local Device & Bluetooth Accessory Playback (Sendspin)**:
   - Turn the Sailfish OS device into a native, multi-room-synchronized Music Assistant player (`player@v1`, `controller@v1`, `metadata@v1`, `artwork@v1`) implementing the **Sendspin** protocol over WebSocket Proxy (`ws(s)://<host>:8095/sendspin`) and Direct Sendspin (`ws://<host>:8927/sendspin` with `Noise_KKpsk2`).
   - Decode **FLAC**, **Opus**, and **PCM** streams on a dedicated high-priority worker thread, synchronize server/device clocks via RTT + drift regression filtering, and play out via a dedicated audio thread using `QAudioOutput` (PulseAudio backend).
   - Seamlessly output to the phone speaker, wired headset, or **connected Bluetooth A2DP speakers/headphones** via Sailfish PulseAudio + `ohm` routing, complete with lockscreen & Bluetooth AVRCP media controls (`Amber.Mpris 1.0`), incoming call/alarm interruption handling (`QAudioOutput::stateChanged`), background CPU keepalive (`libkeepalive`), and per-Bluetooth-A2DP sync latency calibration.
3. **Full Library Browsing, Search, Play & Enqueue**:
   - Browse Home/Discover (`music/recommendations`, `music/recently_played_items`, `music/in_progress_items`), Artists, Albums, Tracks, Playlists, Radios, Podcasts, Audiobooks, and hierarchical provider folders (`music/browse`) with paginated loading, sorting, favorites filtering, and debounced unified search (`music/search`).
   - Play Now, Replace Queue, Play Next, Replace Next, Add to Queue, and Start Radio (`player_queues/play_media`) targeting any Music Assistant player or sync group, including the local Sailfish device player.
4. **Native Sailfish Silica UX**:
   - Idiomatic Silica `PageStack`, `PulleyMenu`, `ContextMenu`, `SearchField`, `DockedPanel` mini-player, `Dialog`/`Sheet` pickers, `CoverPage` with `CoverAction`s, and dynamic Silica ambience theming.

---

## 2. Verified SDK, Platform & Harbour Constraints

### 2.1 Sailfish OS SDK Environment
- **SDK Path**: Specified as `/home/ltuz/Applications/SailfishOS`; verified on this build host at `/home/lukasz/Applications/SailfishOS` (Release `SailfishOS-5.1.0.11`). Build scripts and developer docs should parameterize `SFDK_BIN` (auto-detecting `/home/lukasz/Applications/SailfishOS/bin/sfdk` or `/home/ltuz/Applications/SailfishOS/bin/sfdk`).
- **Configured Targets**:
  - `SailfishOS-5.1.0.11-aarch64` (primary 64-bit ARM phones)
  - `SailfishOS-5.1.0.11-armv7hl` (32-bit ARM phones)
  - `SailfishOS-5.1.0.11-i486` (Sailfish Emulator & fast host-like x86 testing)
- **Toolchain & Packages Verified in SDK**:
  - Compiler: `aarch64-meego-linux-gnu-g++` **GCC 13.4.0** (full C++17 support via `-std=c++17`)
  - Build System: **CMake 3.31.8** (`%cmake` / `%cmake_build` / `%cmake_install`)
  - Qt Stack: **Qt 5.6.3** (`Qt5Core`, `Qt5Network`, `Qt5Gui`, `Qt5Qml`, `Qt5Quick`, `Qt5DBus`, `Qt5Concurrent`, `Qt5Test`), **QtMultimedia 5.6.2** (PulseAudio & GStreamer 1.0 plugins), **QtWebSockets 5.5.1**
  - Sailfish Stack: `sailfishsilica-qt5 1.2.154`, `libsailfishapp 1.2.17`, `amber-mpris 1.2.9` (`Amber.Mpris 1.0`), `libkeepalive 1.8.13`, `libsailfishsecrets 0.2.44` (`Sailfish.Secrets 1.0`), `Sailfish.Bluetooth 1.0`, `openssl-libs 3.5.6`
- **Quality & Harbour Check Suites**: `sfdk check -s harbour,rpmlint,rpmspec`

### 2.2 Qt 5.6.3 / QML 2.6 Compatibility Guardrails
Because Sailfish OS 5.1 ships **Qt 5.6.3** and **QtWebSockets 5.5.1** (despite GCC 13.4.0), the codebase MUST obey these strict rules:
- **Use**:
  - QML imports: `QtQuick 2.6`, `QtQml 2.2`, `QtQml.Models 2.2`, `QtMultimedia 5.6`, `Sailfish.Silica 1.0`, `Amber.Mpris 1.0`, `Sailfish.Secrets 1.0` (and `Sailfish.Bluetooth 1.0` pending M0 Harbour gate).
  - `QQuickAsyncImageProvider` (introduced in Qt 5.6.0) for non-blocking network/disk artwork loading.
  - `QWebSocket::open(const QUrl &)` (Qt 5.5.1 compatible; `open(const QNetworkRequest &)` was added in Qt 5.6 and is absent in `qt5-qtwebsockets-5.5.1`).
  - `static_cast` for overloaded signal pointers (e.g., `QAbstractSocket::error`) and `std::as_const` / `const auto &` loops.
  - `std::mt19937` / `RAND_bytes` / `QUuid::createUuid()` for random IDs and nonces.
- **Forbid**:
  - Qt 5.7+ helpers: `qAsConst`, `QOverload`, `QVariant::toFloat` pitfalls.
  - Qt 5.10+ helpers: `QRandomGenerator`.
  - Qt 5.15+ helpers: `QWebSocket::setMaxAllowedIncomingMessageSize`, QML `required property`, QML `inline component`.

### 2.3 Sailjail Sandboxing & `QStandardPaths` Identity Alignment
In `harbour-music-assistant.desktop`:
```ini
[Desktop Entry]
Type=Application
X-Nemo-Application-Type=silica-qt5
Icon=harbour-music-assistant
Exec=harbour-music-assistant
Name=Music Assistant
Name[en]=Music Assistant
Categories=AudioVideo;Audio;Player;Network;

[X-Sailjail]
Permissions=Internet;Audio;Bluetooth;Secrets;Notifications;
OrganizationName=harbour-music-assistant
ApplicationName=harbour-music-assistant
```
**Critical Identity Rule**: Sailjail isolates `~/.config/<Org>/<App>/`, `~/.local/share/<Org>/<App>/`, and `~/.cache/<Org>/<App>/` strictly according to `[X-Sailjail]`. Therefore, `src/main.cpp` **must** call:
```cpp
QCoreApplication::setOrganizationName(QStringLiteral("harbour-music-assistant"));
QCoreApplication::setApplicationName(QStringLiteral("harbour-music-assistant"));
```
**before** instantiating `SettingsStore`, `SecretStore`, or `MaImageProvider` (and note Harbour forbids `.` in `ApplicationName`).

### 2.4 Jolla Harbour Compliance Strategy
1. **Audio Policy (`libresourceqt` NOT used)**: `libresourceqt-qt5` is not Harbour-allowed and must **not** be linked directly. `QAudioOutput` (via `qt5-qtmultimedia-plugin-audio-pulseaudio` + `qt5-qtmultimedia-plugin-resourcepolicy-resourceqt`) already integrates with Sailfish `ohm`/`ofono` policy. Incoming phone calls and alarms trigger `QAudioOutput::stateChanged(QAudio::SuspendedState)` or `StoppedState`, which `AudioOutputSink` handles to pause playback cleanly.
2. **MPRIS Integration (`Amber.Mpris 1.0` QML, NOT `libambermpris.so.1`)**: `libambermpris.so.1` is not on Harbour's C++ shared-library whitelist, whereas `Amber.Mpris 1.0` (`amber-qml-plugin-mpris`) is Harbour-allowed. Instantiate `MprisPlayer` and `MprisMetaData` in `qml/harbour-music-assistant.qml` and wire them to a C++ `MprisAdapter` context property. Verify `MprisPlayer.serviceName` (`harbour-music-assistant` vs `org.mpris.MediaPlayer2.harbour-music-assistant`) in Milestone 0.
3. **Bluetooth Detection (`Sailfish.Bluetooth 1.0` + Milestone 0 Gate)**: Instantiate `CurrentBluetoothAudioDevice` (`Sailfish.Bluetooth 1.0`) in QML to observe `available`, `address`, `iconName`, `audioPlaying`, and `audioStreamDisconnected`. **Milestone 0 Gate**: Verify `import Sailfish.Bluetooth 1.0` passes `sfdk check -s harbour`. Because Harbour restricts non-whitelisted `Sailfish.*` QML imports, if `Sailfish.Bluetooth 1.0` is rejected by the validator, replace it with C++ `BluetoothMonitor` querying `org.bluez.MediaTransport1` (`State == "active"`) and `org.bluez.Device1` over `QDBusConnection::systemBus()` (`QtDBus` is Harbour-allowed and `Permissions=Bluetooth` grants access).
4. **Audio Codecs (Zero External `.so` Dependencies)**: Vendor single-header **`dr_flac.h`** (MIT-0/Public Domain) and static **`libopus`** (BSD-3-Clause, built as `libopus_static.a`) under `third_party/`. This avoids Harbour rejecting `libFLAC.so` / `libopus.so` RPM dependencies and eliminates GStreamer pipeline startup jitter.
5. **Noise_KKpsk2 Cryptography (`libcrypto.so.3` + Milestone 0 Gate)**: Use OpenSSL 3 `libcrypto.so.3` (`EVP_PKEY_X25519`, `EVP_sha256`, `EVP_aes_256_gcm`, `EVP_chacha20_poly1305`) for `Noise_KKpsk2_25519_AESGCM_SHA256` / `Noise_KKpsk2_25519_ChaChaPoly_SHA256`. **Milestone 0 Gate**: Verify `sfdk check -s harbour` accepts `libcrypto.so.3`. If Harbour rejects direct `libcrypto.so.3` linking, fall back to a minimal vendored static C99 implementation of SHA-256 + AES-GCM / ChaCha20-Poly1305 + X25519 (do **not** use `libsailfishcrypto` for per-packet audio decryption, as `sailfishsecretsd` D-Bus IPC is far too high-latency for streaming audio frames).

---

## 3. Repository Layout & Build System

```
harbour-music-assistant/
├── CMakeLists.txt
├── rpm/
│   └── harbour-music-assistant.spec
├── harbour-music-assistant.desktop
├── icons/
│   ├── 86x86/harbour-music-assistant.png
│   ├── 108x108/harbour-music-assistant.png
│   ├── 128x128/harbour-music-assistant.png
│   └── 172x172/harbour-music-assistant.png
├── third_party/
│   ├── dr_flac/
│   │   └── dr_flac.h
│   └── opus/                           # Vendored BSD-3 libopus static target (libopus_static)
├── src/
│   ├── main.cpp
│   ├── app/
│   │   ├── AppController.{h,cpp}
│   │   ├── SettingsStore.{h,cpp}
│   │   └── SecretStore.{h,cpp}
│   ├── transport/
│   │   ├── IMaTransport.h
│   │   ├── IMaImageFetcher.h
│   │   ├── DirectWsTransport.{h,cpp}
│   │   ├── MaHttpClient.{h,cpp}
│   │   ├── MaImageProvider.{h,cpp}
│   │   └── MdnsDiscovery.{h,cpp}
│   ├── ma/
│   │   ├── MaClient.{h,cpp}
│   │   ├── MaModels.h
│   │   ├── PlayerListModel.{h,cpp}
│   │   ├── QueueListModel.{h,cpp}
│   │   ├── LibraryListModel.{h,cpp}
│   │   └── BrowseModel.{h,cpp}
│   ├── sendspin/
│   │   ├── ISendspinTransport.h
│   │   ├── SendspinWsTransport.{h,cpp}
│   │   ├── NoiseSession.{h,cpp}
│   │   ├── ClockSyncFilter.{h,cpp}
│   │   ├── AudioDecoder.{h,cpp}
│   │   ├── JitterBuffer.{h,cpp}
│   │   ├── AudioOutputSink.{h,cpp}
│   │   └── SendspinPlayer.{h,cpp}
│   └── platform/
│       ├── KeepAliveManager.{h,cpp}
│       ├── MprisAdapter.{h,cpp}
│       └── BluetoothMonitor.{h,cpp}
├── qml/
│   ├── harbour-music-assistant.qml
│   ├── cover/
│   │   └── CoverPage.qml
│   ├── pages/
│   │   ├── ConnectPage.qml
│   │   ├── HomePage.qml
│   │   ├── LibraryListPage.qml
│   │   ├── MediaDetailPage.qml
│   │   ├── BrowsePage.qml
│   │   ├── SearchPage.qml
│   │   ├── NowPlayingPage.qml
│   │   ├── QueuePage.qml
│   │   ├── PlayersPage.qml
│   │   └── SettingsPage.qml
│   └── components/
│       ├── MiniPlayerBar.qml
│       ├── MediaItemDelegate.qml
│       ├── PlayerPickerSheet.qml
│       ├── VolumeSliderRow.qml
│       └── TlsCertPromptDialog.qml
└── tests/
    ├── CMakeLists.txt
    ├── tst_maclient.cpp
    ├── tst_clocksync.cpp
    ├── tst_jitterbuffer.cpp
    ├── tst_audiodecoder.cpp
    └── tst_noise.cpp
```

### Build & Packaging Specification (`CMakeLists.txt` & `.spec`)
- **`CMakeLists.txt`**:
  - `cmake_minimum_required(VERSION 3.16)` (SDK provides 3.31.8), `set(CMAKE_CXX_STANDARD 17)`, `set(CMAKE_AUTOMOC ON)`.
  - `option(BUILD_TESTING "Build unit tests" OFF)` — OFF during RPM packaging so test binaries are never packaged into Harbour RPMs; ON for host/`i486` `ctest` runs (or `%check` target).
  - Split core logic into a static library `harbour_ma_core` (`transport/`, `ma/`, `sendspin/`, `app/`, `platform/` excluding `sailfishapp`) so unit tests link `harbour_ma_core` + `Qt5::Test` without needing `Sailfish.Silica` UI.
  - Install destinations (Harbour standard):
    - Binary -> `${CMAKE_INSTALL_BINDIR}` (`/usr/bin/harbour-music-assistant`)
    - QML tree -> `share/harbour-music-assistant/qml`
    - Desktop file -> `share/applications/harbour-music-assistant.desktop`
    - Icons -> `share/icons/hicolor/{86x86,108x108,128x128,172x172}/apps/harbour-music-assistant.png`
- **`rpm/harbour-music-assistant.spec`**:
  - `BuildRequires`: `pkgconfig(sailfishapp)`, `pkgconfig(Qt5Core)`, `pkgconfig(Qt5Qml)`, `pkgconfig(Qt5Quick)`, `pkgconfig(Qt5Network)`, `pkgconfig(Qt5WebSockets)`, `pkgconfig(Qt5Multimedia)`, `pkgconfig(Qt5DBus)`, `pkgconfig(Qt5Concurrent)`, `pkgconfig(keepalive)`, `pkgconfig(sailfishsecrets)`, `pkgconfig(openssl)` (gated by M0 check), `cmake`, `desktop-file-utils`.
  - `Requires`: `sailfishsilica-qt5 >= 0.10.9`, `qt5-qtwebsockets`, `qt5-qtmultimedia`, `amber-qml-plugin-mpris`, `sailfishsecretsdaemon`, `sailfishsecretsdaemon-secretsplugins-default`.
  - Build macros: `%cmake -DBUILD_TESTING=OFF` -> `%cmake_build` -> `%cmake_install` -> `desktop-file-install` validation.

---

## 4. Detailed Subsystem & Protocol Designs

### 4.1 Transport, Discovery, Auth & TLS Pinning (`src/transport/`, `src/app/`)
1. **LAN Discovery (`MdnsDiscovery`)**:
   - Iterates all active non-loopback `QNetworkInterface::allInterfaces()`.
   - Queries PTR/SRV/TXT/A records for `_mass._tcp.local` and `_sendspin-server._tcp.local`.
   - Binds UDP port `5353` with `QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint` to coexist with `avahi-daemon`; if multicast bind fails, falls back to an ephemeral UDP socket sending DNS-SD queries with the `QU` (unicast-response) bit set.
   - Implements full DNS name decompression (`0xC0` pointer handling) and extracts MA server host, port, and server name from TXT records.
2. **Authentication & `SecretStore`**:
   - Stores MA access token, server URL, and Sendspin direct-mode static X25519 keypair + PSK inside `Sailfish.Secrets` (`Sailfish::Secrets::SecretManager`, collection `harbour-music-assistant`).
   - Supports two user sign-in paths on `ConnectPage.qml`:
     - **Username & Password**: `MaHttpClient` sends `POST <baseUrl>/auth/login` (`{"username": "...", "password": "..."}`) -> extracts access token.
     - **Long-Lived Access Token**: User enters token generated in MA Web UI (`Settings -> Profile -> Security`).
3. **WebSocket Control Plane (`DirectWsTransport`)**:
   - Connects via `QWebSocket::open(QUrl)` to `ws(s)://<host>:<port>/ws`.
   - **Self-Signed TLS Pinning**: On `sslErrors`, computes the leaf `QSslCertificate::digest(QCryptographicHash::Sha256)`. If it matches the user-approved SHA-256 fingerprint saved in `SettingsStore` for that host, calls `ignoreSslErrors(matchingErrors)`. Otherwise aborts the connection and triggers `TlsCertPromptDialog.qml` displaying host + SHA-256 fingerprint for explicit user trust.
   - **Auth & Schema Check**: Immediately sends `{"message_id": "1", "command": "auth", "args": {"token": "<token>"}}`. On success, calls `server/info` and enforces `schema_version >= 28` (surfacing a clear upgrade warning if older).
   - **Auth-Error Stop**: If `auth` fails (`InvalidToken` / auth rejection), **halts** reconnection immediately (never retries in an infinite backoff loop) and emits `authenticationFailed()` to return to `ConnectPage.qml`.
   - **Reconnect**: For transient network drops, reconnects with exponential backoff (`1s, 2s, 4s, ..., max 30s`) and listens to `QNetworkConfigurationManager::onlineStateChanged` to reconnect immediately upon Wi-Fi <-> cellular handoff.

### 4.2 Music Assistant API, Domain Models & Artwork (`src/ma/`, `MaImageProvider`)
1. **RPC & Event Dispatcher (`MaClient`)**:
   - Generates monotonically increasing string `message_id`s, tracks pending requests in a hash map with per-call timeouts (default 15s), resolves promises/callbacks on `result` or `error_code`, and dispatches unsolicited server events:
     - `player_added`, `player_updated`, `player_removed`
     - `queue_added`, `queue_updated`, `queue_items_updated`
     - `media_item_updated`, `media_item_added`, `media_item_deleted`
2. **Library, Home & Search Commands**:
   - **Home / Discover (`HomePage.qml`)**: `music/recommendations`, `music/recently_played_items`, `music/in_progress_items` (podcasts/audiobooks).
   - **Paginated Library (`LibraryListModel`)**: `music/artists/library_items`, `music/albums/library_items`, `music/tracks/library_items`, `music/playlists/library_items`, `music/radios/library_items`, `music/audiobooks/library_items`, `music/podcasts/library_items`. Implements `canFetchMore` / `fetchMore` (`limit: 50`, `offset: N`) with `order_by` (`sort_name`, `name`, `timestamp_added`, `random`, `play_count`), `favorites_only`, `album_type_filter`, and `search`.
   - **Details & Browse**: `music/artists/artist_albums`, `music/artists/artist_tracks`, `music/albums/album_tracks`, `music/playlists/playlist_tracks`, `music/item`, `music/browse` (path-stack `BrowseModel`), `music/search` (`search_query`, `media_types`, `limit`), `music/favorites/add_item`, `music/favorites/remove_item`.
3. **Playback, Queue & Player Group Commands**:
   - **Play / Enqueue (`player_queues/play_media`)**: `queue_id`, `media` (URI or URI list), `option` (`play | replace | next | replace_next | add`), `radio_mode`, `start_item`.
   - **Queue Control**: `player_queues/all`, `player_queues/items`, `player_queues/play`, `player_queues/pause`, `player_queues/next`, `player_queues/previous`, `player_queues/seek`, `player_queues/shuffle`, `player_queues/repeat`, `player_queues/clear`, `player_queues/delete_item`, `player_queues/move_item`.
   - **Player & Group Control (`PlayerListModel`)**: `players/all`, `players/cmd/play_pause`, `players/cmd/next`, `players/cmd/previous`, `players/cmd/seek`, `players/cmd/volume_set`, `players/cmd/volume_mute`, `players/cmd/power`, `players/cmd/set_members` (`target_player`, `player_ids_to_add`, `player_ids_to_remove`).
   - **Group Leader Resolution**: `PlayerListModel` inspects `synced_to` / `group_childs` / `active_source` so transport and queue commands targeting a grouped member automatically resolve to the group leader's `active_queue`.
4. **Async Artwork & MPRIS Local File Cache (`MaImageProvider`)**:
   - Subclasses `QQuickAsyncImageProvider` (`image://ma/<encoded-spec>?size=256`).
   - Fetches via `IMaImageFetcher` (`MaHttpClient` pinned to the network thread, attaching `Authorization: Bearer <token>` for `/imageproxy?...` URLs and remote artwork URLs).
   - Stores decoded/compressed images on disk under `QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/artwork/<sha256>.img"` with a 100 MB LRU eviction policy.
   - Exposes `QString cachedFilePath(const QString &imageKey)` returning a `file://...` URL for `Amber.Mpris` `MprisMetaData.artUrl` (so the Sailfish lockscreen/`lipstick` can read artwork directly without HTTP auth).

### 4.3 Local Device & Bluetooth Playback via Sendspin (`src/sendspin/`)
1. **Two Distinct Transport State Machines (`SendspinWsTransport`)**:
   - **Mode A — MA Webserver Proxy (`ws(s)://<host>:8095/sendspin`, Default)**:
     1. Open WebSocket.
     2. Send `{"type": "auth", "token": "<ma-token>"}` -> await `{"type": "auth_ok"}`.
     3. Proceed to Sendspin JSON/Binary session (`client/hello`).
   - **Mode B — Direct Sendspin (`ws://<host>:8927/sendspin`, Optional / Paired)**:
     1. Open WebSocket.
     2. `NoiseSession` executes `Noise_KKpsk2` handshake (OpenSSL 3 EVP X25519 + SHA-256 + AES-GCM/ChaCha20-Poly1305) using persistent device static keypair + server public key/PSK from `SecretStore` (supporting initial sentinel-PSK pairing UX in `SettingsPage`/`ConnectPage`).
     3. Wrap all subsequent JSON and binary messages inside Noise AEAD transport frames.
2. **Sendspin `player@v1` Session Lifecycle (`SendspinPlayer`)**:
   - **`client/hello`**: Sends persistent `client_id` UUID, `client_name` (user-configurable), `product_name` (`"Sailfish OS"`), `manufacturer`, `software_version`, `supported_roles`: `["player@v1", "controller@v1", "metadata@v1", "artwork@v1"]`, and `player@v1_support.supported_formats` ordered by user preference:
     1. `flac` 48kHz / 44.1kHz, 2ch, 16-bit (or 24-bit if enabled in settings)
     2. `opus` 48kHz, 2ch, 16-bit
     3. `pcm` 48kHz / 44.1kHz, 2ch, 16-bit
   - **`server/hello`**: Negotiates active roles and confirms connection parameters.
   - **`stream/start`**: Receives active `codec`, `sample_rate`, `channels`, `bit_depth`, and optional base64 `codec_header` (e.g., FLAC `fLaC`+`STREAMINFO`). Reconfigures `AudioDecoder` and `AudioOutputSink` if audio parameters changed.
   - **Binary Frames**:
     - Message Type `4` (Player Audio Chunk): Parses 13-byte header (`[uint8 type=4][int64 BE server_ts_us][uint32 BE send_ahead_us]`, with spec-version guard for legacy 9-byte headers if encountered) + encoded audio payload.
     - Message Types `8`–`11` (`artwork@v1`): Updates local album art cache if active.
   - **Control & State Messages**:
     - `client/state`: Periodically reports player availability, current volume, muted state, and buffer metrics (`min_buffer_ms`, `required_lead_time_ms`).
     - `server/state` / `group/update` / `server/command`: Updates group playback state, metadata, and handles server-initiated volume/mute/commands.
     - `client/command`: Sends play/pause/next/previous/volume commands triggered locally or via MPRIS/Bluetooth AVRCP.
     - `stream/clear` / `stream/end`: Immediately flushes `JitterBuffer` + resets `AudioDecoder` on seek/skip (`stream/clear`), or drains remaining buffered samples cleanly (`stream/end`).
3. **Clock Synchronization (`ClockSyncFilter`)**:
   - Uses `QElapsedTimer` (monotonic clock in microseconds).
   - Sends `client/time` (`client_transmitted`) every 250ms during initial startup (first 10 samples) and every 2s steady-state; parses `server/time` (`client_transmitted`, `server_received`, `server_transmitted`).
   - Computes RTT and offset `theta = ((t2 - t1) + (t3 - t4)) / 2`, rejects RTT spikes (`> 2x` rolling median RTT), and maintains a 2-parameter offset + drift linear regression / Kalman filter mapping `t_server_us -> t_local_us`.
   - Automatically resets filter state on `QNetworkConfigurationManager::onlineStateChanged` (Wi-Fi <-> cellular handoff).
4. **Thread Architecture & Audio Pipeline**:
   - **Thread 1 (Main/GUI + Network/WS)**: Runs QML Silica UI, `MaClient`, `SendspinWsTransport`, `SendspinPlayer`, and `ClockSyncFilter`.
   - **Thread 2 (Decoder Worker `QThread`, `QThread::HighPriority`)**: Receives raw encoded chunks from Thread 1 via mutex queue.
     - `AudioDecoder` initializes a streaming `drflac_open(onRead, onSeek, userdata)` instance on `stream/start`, feeding `codec_header` + complete frame chunks cleanly without returning `0` (EOF) mid-frame; or decodes Opus frames via `libopus`; or unpacks raw PCM.
     - Probes `QAudioDeviceInfo::defaultOutputDevice().isFormatSupported()` for the target `QAudioFormat`. If 24-bit `SignedInt` is rejected by Sailfish PulseAudio, converts 24-bit samples to `32-bit SignedInt` (`sample << 8`) or `Float` (falling back to `16-bit SignedInt`).
     - Pushes timestamped PCM frames (`t_play = server_to_local(t_server) + bt_latency_offset_us`) into a lock-free SPSC ring buffer (`JitterBuffer`).
   - **Thread 3 (Dedicated Audio Playout `QThread` with `exec()`)**: Owns `QAudioOutput` and a pull-mode `QIODevice` subclass reading from `JitterBuffer`. Isolating `QAudioOutput` from Thread 1 ensures QML page transitions or model updates never starve `QIODevice::readData()` callbacks!
     - On `stream/start` with changed rate/channels/sampleSize, drains/stops and recreates `QAudioOutput` cleanly on Thread 3.
     - Estimates playout delay from `(audioOutput->bufferSize() - audioOutput->bytesFree()) / bytesPerUs + periodLatencyUs` (avoiding Qt 5.6 PulseAudio `processedUSecs()` inaccuracies).
     - Handles buffer underruns (zero-fill + telemetry counter) and clock drift (`> 15ms` single-sample slip/drop; `> 50ms` hard resync).

### 4.4 Sailfish OS Platform Integration (`src/platform/`)
1. **Bluetooth Speaker & Accessory Handling (`BluetoothMonitor`)**:
   - PulseAudio + `ohm` automatically route `QAudioOutput` (`media.role=music`) to connected A2DP Bluetooth speakers/headphones.
   - `BluetoothMonitor` observes QML `CurrentBluetoothAudioDevice` (`Sailfish.Bluetooth 1.0`) — or BlueZ D-Bus `org.bluez.MediaTransport1` if gated by M0 Harbour check:
     - When A2DP is active, applies the user-configured **Bluetooth Sync Offset (ms)** (e.g., default `+180 ms`, adjustable `0–500 ms` in `SettingsPage.qml`) to `JitterBuffer` playout timestamps so multi-room playback with wired/Wi-Fi speakers stays in sync.
     - When `audioStreamDisconnected` fires (BT speaker turned off or out of range), immediately resets BT offset to `0 ms` and **auto-pauses** playback so audio never unexpectedly blares from the phone speaker.
2. **Incoming Calls & Alarms (`AudioOutputSink`)**:
   - Monitors `QAudioOutput::stateChanged`: when `ohm` suspends the audio stream (`QAudio::SuspendedState` or unexpected `StoppedState`), pauses Sendspin / active queue and updates `MprisAdapter` playback status.
3. **Background Keepalive (`KeepAliveManager`)**:
   - Wraps `libkeepalive` `BackgroundActivity`: transitions to `Running` strictly while Sendspin audio is actively playing, and `Stopped` when paused/idle to preserve battery.
4. **Lockscreen & Bluetooth AVRCP (`MprisAdapter` + `Amber.Mpris 1.0`)**:
   - `MprisPlayer` in `harbour-music-assistant.qml` binds to `MprisAdapter` (reflecting the local Sendspin player when active, or the currently selected remote MA player).
   - Populates `MprisMetaData` (`title`, `albumTitle`, `contributingArtist`, `duration`, `artUrl` from `MaImageProvider::cachedFilePath()`) and forwards `playRequested`, `pauseRequested`, `playPauseRequested`, `nextRequested`, `previousRequested`, `seekRequested`, `shuffleRequested`, and `loopStatusRequested` to `MaClient`.

---

## 5. Native Sailfish Silica UI / UX Design (`qml/`)

- **`harbour-music-assistant.qml` (`ApplicationWindow`)**:
  - Hosts `MprisPlayer` (`Amber.Mpris 1.0`), `CurrentBluetoothAudioDevice`, `TlsCertPromptDialog`, and a bottom `DockedPanel` (`MiniPlayerBar.qml`) visible whenever an active player has media loaded.
  - Initial page: `HomePage.qml` if saved server+token exists (connecting automatically), otherwise `ConnectPage.qml`.
- **`ConnectPage.qml`**:
  - Lists mDNS-discovered MA servers (`_mass._tcp.local`), manual server URL input (`http(s)://...`), auth mode switch (Username/Password vs Long-Lived Access Token), TLS certificate pinning prompt integration, and connection status indicator.
- **`HomePage.qml`**:
  - `PulleyMenu`: Switch Server / Settings, Players, Search, Refresh.
  - Header showing active player chip (tap opens `PlayerPickerSheet.qml`).
  - Horizontal carousels / sections: *Recently Played*, *Recommendations / Discover*, *In Progress* (Podcasts/Audiobooks), plus vertical navigation grid/list to Library Categories (*Artists, Albums, Tracks, Playlists, Radios, Podcasts, Audiobooks, Browse Folders*).
- **`LibraryListPage.qml`**:
  - Parameterized by `mediaType` (`artist | album | track | playlist | radio | podcast | audiobook`).
  - `PullDownMenu`: Sort Order (`Name`, `Sort Name`, `Recently Added`, `Play Count`, `Random`), Favorites-Only toggle, Play/Shuffle All.
  - `SearchField` header for instant server-side `search` filtering.
  - `SilicaListView` bound to `LibraryListModel` (`canFetchMore`/`fetchMore`) using `MediaItemDelegate.qml` with `ContextMenu` (*Play Now, Replace Queue, Play Next, Replace Next, Add to Queue, Start Radio, Toggle Favorite*).
- **`MediaDetailPage.qml`**:
  - Displays Artist (bio/artwork + Albums & Top Tracks), Album (artwork, artist link, tracklist + Play/Enqueue All pulley actions), or Playlist/Podcast/Audiobook detail.
- **`BrowsePage.qml` & `SearchPage.qml`**:
  - `BrowsePage`: Recursive `PageStack` navigation over `music/browse` paths (providers, filesystem, genre folders).
  - `SearchPage`: Debounced `music/search` across all media types grouped into collapsible/sectioned headers.
- **`NowPlayingPage.qml` & `QueuePage.qml`**:
  - `NowPlayingPage`: Full-width album artwork, track/artist/album labels, provider & audio quality badge (e.g., `FLAC 48kHz / 16-bit`), seek `Slider`, transport row (Previous, Play/Pause, Next, Shuffle, Repeat), Favorite button, active player/group pill, and `PullDownMenu` -> *View Queue*, *Switch Player*.
  - `QueuePage`: Active `QueueListModel` with tap-to-jump (`play_index`), `ContextMenu` (*Play Now, Move Up/Down, Remove*), and `PullDownMenu` -> *Clear Queue*.
- **`PlayersPage.qml` & `PlayerPickerSheet.qml`**:
  - Lists all MA players + `"This Device (Sailfish)"` Sendspin player with power switch, `VolumeSliderRow`, active track subtitle, and *Group Members* editor (`players/cmd/set_members`).
- **`SettingsPage.qml`**:
  - **Server & Security**: Server URL, auth status, logout/clear credentials, trusted TLS certificate fingerprint reset.
  - **Local Player (Sendspin)**: Enable/disable local player, player display name, connection mode (MA Proxy `:8095/sendspin` vs Direct `:8927/sendspin` + pairing status), preferred codec (`Auto: FLAC -> Opus -> PCM`, `FLAC Only`, `Opus Low-Bandwidth`, `PCM`), 24-bit audio toggle, buffer size (`ms`).
  - **Bluetooth & Sync**: Active BT audio device indicator, Bluetooth A2DP sync latency offset slider (`0–500 ms`), auto-pause on BT disconnect toggle.
  - **Cache**: Artwork disk cache usage & *Clear Cache* button.
- **`CoverPage.qml`**:
  - Blurred/dimmed album artwork background, current track title + artist, active player name, and `CoverActionList` (*Play/Pause* + *Next*).

---

## 6. Actionable Phased Milestones & Verification Gates

### Milestone 0: SDK Skeleton & Harbour Compliance Gate (Week 1)
- **Tasks**:
  1. Create `CMakeLists.txt`, `rpm/harbour-music-assistant.spec`, `harbour-music-assistant.desktop` (`[X-Sailjail]`), `icons/`, and minimal `src/main.cpp` + `qml/harbour-music-assistant.qml`.
  2. Configure `SFDK_BIN` detection (`/home/lukasz/Applications/SailfishOS/bin/sfdk` / `/home/ltuz/Applications/SailfishOS/bin/sfdk`).
  3. Compile across all 3 targets: `sfdk -c target=SailfishOS-5.1.0.11-{aarch64,armv7hl,i486} build`.
  4. **Compliance Gate**: Run `sfdk check -s harbour,rpmlint,rpmspec` verifying:
     - `Qt5WebSockets`, `Qt5Multimedia`, `Amber.Mpris 1.0`, `Sailfish.Secrets 1.0`, `libkeepalive.so.1`, and static `dr_flac`/`libopus`.
     - `libcrypto.so.3` RPM whitelist status (triggering static C99 fallback if rejected).
     - `Sailfish.Bluetooth 1.0` QML import whitelist status (triggering `QtDBus` `org.bluez.MediaTransport1` fallback if rejected).
     - `MprisPlayer.serviceName` format (`harbour-music-assistant` vs `org.mpris.MediaPlayer2.harbour-music-assistant`) in Sailfish Emulator.

### Milestone 1: Transport, Discovery, Auth & Async Image Provider (Week 2)
- **Tasks**:
  1. Implement `IMaTransport`, `IMaImageFetcher`, `DirectWsTransport` (`QWebSocket::open(QUrl)`, SHA-256 TLS cert pinning, auth-error backoff halt, reconnect), `MaHttpClient`, `MdnsDiscovery`, `SecretStore`, `SettingsStore`.
  2. Implement `MaClient` (`message_id` correlation, `server/info` `schema_version >= 28` check, event router) and `MaImageProvider` (`QQuickAsyncImageProvider` + disk LRU + `cachedFilePath`).
  3. Build `ConnectPage.qml` & `TlsCertPromptDialog.qml`.
  4. Write & run `tst_maclient` unit tests (`ctest`).

### Milestone 2: Library Browsing, Search & Play/Enqueue Flows (Weeks 3–4)
- **Tasks**:
  1. Implement `MaModels.h`, `LibraryListModel` (`canFetchMore`/`fetchMore`), `BrowseModel`, `PlayerListModel` (group leader resolution), `QueueListModel`.
  2. Build `HomePage.qml` (`recommendations`, `recently_played_items`, `in_progress_items`), `LibraryListPage.qml`, `MediaDetailPage.qml`, `BrowsePage.qml`, `SearchPage.qml`, `MediaItemDelegate.qml`, `MiniPlayerBar.qml`.
  3. Wire `player_queues/play_media` (`play | replace | next | replace_next | add | radio_mode`) and favorites toggling.

### Milestone 3: Now Playing, Queue, Players/Groups, Cover & MPRIS (Week 5)
- **Tasks**:
  1. Build `NowPlayingPage.qml`, `QueuePage.qml`, `PlayersPage.qml`, `PlayerPickerSheet.qml`, `VolumeSliderRow.qml`, `CoverPage.qml`.
  2. Implement `MprisAdapter` wired to QML `Amber.Mpris 1.0` (`MprisPlayer` + `MprisMetaData` with `file://` `artUrl`).
  3. Verify lockscreen controls and active player switching in emulator/device.

### Milestone 4: Sendspin Local Audio Player Core (Weeks 6–7)
- **Tasks**:
  1. Integrate `third_party/dr_flac/dr_flac.h` and `third_party/opus` static library.
  2. Implement `SendspinWsTransport` (Proxy `:8095/sendspin` + Direct `:8927/sendspin`), `NoiseSession`, `ClockSyncFilter`, `AudioDecoder` (`drflac_open` streaming + Opus + PCM + 24->32/16-bit fallback), `JitterBuffer` (SPSC ring + pull `QIODevice`), `AudioOutputSink` (dedicated audio `QThread`), and `SendspinPlayer` (`client/hello`, `server/hello`, `stream/start`, `client/state`, `server/state`, `stream/clear`, `stream/end`, `artwork@v1`).
  3. Write & run `tst_clocksync`, `tst_jitterbuffer`, `tst_audiodecoder`, and `tst_noise`.

### Milestone 5: Sailfish Audio Policy, Background Playback & Bluetooth Polish (Week 8)
- **Tasks**:
  1. Implement `KeepAliveManager` (`libkeepalive` `BackgroundActivity`), `BluetoothMonitor` (A2DP detection + BT sync offset + disconnect auto-pause), and `QAudioOutput::stateChanged` call/alarm suspension.
  2. Build full `SettingsPage.qml` (server/auth, Sendspin codec/24-bit/buffer, BT latency offset, artwork cache).
  3. Test Wi-Fi <-> cellular handoff, screen-off playback, incoming call pause, and Bluetooth speaker connect/disconnect.

### Milestone 6: End-to-End Verification, Multi-Arch Harbour Check & Release (Week 9)
- **Tasks**:
  1. End-to-end test against a live Music Assistant 2.7+/2.8+ server (LAN `ws://`, TLS reverse proxy `wss://`, library browsing, enqueueing, local device playback, Bluetooth speaker playback, multi-room group sync).
  2. Run `sfdk -c target=... check -s harbour,rpmlint,rpmspec` across `aarch64`, `armv7hl`, and `i486` with zero errors.
  3. Finalize README, build instructions, and RPM artifacts.

---

## 7. Risk Register & Mitigations

| Risk | Likelihood | Impact | Mitigation |
| :--- | :--- | :--- | :--- |
| Harbour validator rejects `libcrypto.so.3` or `Sailfish.Bluetooth 1.0` | Medium | High | Explicit Milestone 0 `sfdk check` gate with ready fallbacks: vendored static C99 crypto (SHA-256 + AES-GCM/ChaCha20-Poly1305 + X25519) and C++ `QtDBus` BlueZ `org.bluez.MediaTransport1`. |
| Qt 5.5.1 `QWebSocket` or TLS issues with modern reverse proxies | Medium | Medium | Strict Qt 5.6.3 API guardrails; `open(QUrl)` only; custom SHA-256 cert pinning dialog for self-signed homelab certs; early M1 live TLS server smoke test. |
| PulseAudio rejects 24-bit packed PCM on device | High | Medium | Probe `QAudioDeviceInfo::isFormatSupported()` and convert 24-bit decoded audio to `S32LE` (`<< 8`) or `Float` (with `S16LE` fallback). |
| Screen-off CPU sleep or QML UI stalls cause audio underruns | Medium | High | Isolate `QAudioOutput` + pull `QIODevice` onto its own `QThread`; decode on `QThread::HighPriority`; engage `libkeepalive` `BackgroundActivity` while playing. |
| Bluetooth A2DP codec delay breaks multi-room sync | High | Medium | Detect active BT A2DP via `BluetoothMonitor` and apply user-calibrated offset (`0–500 ms`) to `JitterBuffer` playout timestamps; reset to `0 ms` + auto-pause on BT disconnect. |
| Remote access needed outside LAN without VPN/reverse proxy | Medium | Low | All network code isolated behind `IMaTransport` / `IMaImageFetcher` / `ISendspinTransport` so a future Phase 2 `WebRtcTransport` (`libdatachannel`) plugs in cleanly. |
