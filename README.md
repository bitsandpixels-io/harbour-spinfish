<p align="center">
  <img src="icons/128x128/harbour-spinfish.png" alt="Spinfish Logo" />
</p>
<h1 align="center">Spinfish</h1>
<p align="center">Native Sailfish OS client for Music Assistant, with local on-device playback</p>

---

Spinfish[^1] is a native Sailfish OS application which implements the [Sendspin](https://www.sendspin-audio.com/) protocol. Spinfish is developed for[^2] and tested using the [Music Assistant](https://www.music-assistant.io/) server.

The name is a really bad pun on the Sendspin standard name, and the [Spinner Shark](https://en.wikipedia.org/wiki/Spinner_shark). Send in the Spinning Fish!

[^1]: Apparently, all Sailfish OS applications must have "fish" in their names. Or refer to fish, sailing, or be maritime in general.
[^2]: In a completely unsurpising turn of events, it is developed _by_ an AI agent.

## Features

<p align="center"><img src="docs/assets/home-screen.png" alt="Home screen" width=150 /> <img src="docs/assets/currently-playing.png" alt="Currently playing" width=150 /> <img src="docs/assets/playlists-miniplayer.png" alt="Playlists and a mini-player" width=150 /> <img src="docs/assets/speakers-devices.png" alt="List of devices" width=150 /></p>


- **Server Discovery & Secure Auth**: Spinfish scans your LAN network for instances of Music Assistant, but also works outside of the local network. Log in using username/password, Music Assistant Remote ID, Long-Lived Access Token, it's up to you.
- **Full Library Browsing & Search**: Browse your Music Assistant library, recently played, recommendations, artists, albums, tracks, playlists, radios, podcasts, audiobooks - multiple music providers integrated into single, searchable library.
- **Queue, Players & Group Sync**: Play Now, Replace Queue, Play Next, Add to Queue, Start Radio, live queue reordering/removal, per-player volume/mute/power controls, group leader resolution, and group member editing.
- **Local & Bluetooth Playback (Sendspin)**: Built-in Sendspin client, streaming FLAC, Opus, and PCM. Also supports Bluetooth speakers.
- **Native Silica UI** for that Sailfish OS look and feel.[^3]

[^3]: For the language purists: built using C++ and QML. For the AI bros: Antigravity, mostly with Gemini Hydrogen, and Carbon doing some light orchestration and adversarial review.

## Requirements

- Sailfish OS 5.1+ (tested on emulation with SFOS 5.1.0.11, and Jolla Phone 2026 with 5.2.0.23)
- Music Assistant server versions 2.8+ (Sendspin API with schema version >= 28).

## Installation

Download the RPM from the [Releases](https://github.com/bitsandpixels-io/harbour-spinfish/releases) page, install the downloaded file using GUI (you'll need a file browser). Alternatively, enable the Developer Mode and install from the Terminal:

```bash
devel-su pkcon install-local harbour-spinfish-0.2.0-1.aarch64.rpm # or whatever the latest version is
```

Submission to the Jolla Store is pending.

## The Usual Disclaimers

This project is on so early stage of development, that it's not even an Alpha[^4] version. It's been seen to lag horribly or crash the Jolla Phone's home screen. Use at your own risk.

[^4]: "Alpha", noun, /ˈæl.fə/: ancient Greek for "doesn't work".
