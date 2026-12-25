Name:       harbour-spinfish
Summary:    Spinfish — native Music Assistant client for Sailfish OS
Version:    0.5.0
Release:    1
License:    MIT and BSD-3-Clause and MPLv2.0
URL:        https://github.com/music-assistant/harbour-spinfish
Source0:    %{name}-%{version}.tar.bz2

Requires:   sailfishsilica-qt5 >= 0.10.9
Requires:   qt5-qtwebsockets
Requires:   qt5-qtmultimedia
Requires:   amber-qml-plugin-mpris
Requires:   sailfishsecretsdaemon
Requires:   sailfishsecretsdaemon-secretsplugins-default

BuildRequires:  pkgconfig(sailfishapp) >= 1.0.2
BuildRequires:  pkgconfig(Qt5Core)
BuildRequires:  pkgconfig(Qt5Network)
BuildRequires:  pkgconfig(Qt5Qml)
BuildRequires:  pkgconfig(Qt5Gui)
BuildRequires:  pkgconfig(Qt5Quick)
BuildRequires:  pkgconfig(Qt5WebSockets)
BuildRequires:  pkgconfig(Qt5Multimedia)
BuildRequires:  pkgconfig(Qt5DBus)
BuildRequires:  qt5-qttools-linguist
BuildRequires:  pkgconfig(keepalive)
BuildRequires:  pkgconfig(sailfishsecrets)
BuildRequires:  pkgconfig(libcrypto)
BuildRequires:  pkgconfig(libssl)
BuildRequires:  cmake
BuildRequires:  desktop-file-utils

%description
Spinfish is a native Sailfish OS client for Music Assistant featuring library
browsing, queue and player group control, WebRTC remote access, and
local/Bluetooth playback via Sendspin.

%prep
%setup -q -n %{name}-%{version}

%build
%cmake -DBUILD_TESTING=OFF %{?_with_debug:-DCMAKE_BUILD_TYPE=Debug}
%make_build

%install
%make_install
%if 0%{!?__debug_package:1}
strip %{buildroot}%{_bindir}/%{name}
%endif

desktop-file-install --delete-original \
  --dir %{buildroot}%{_datadir}/applications \
  %{buildroot}%{_datadir}/applications/*.desktop

%files
%defattr(-,root,root,-)
%{_bindir}/%{name}
%{_datadir}/%{name}
%{_datadir}/applications/%{name}.desktop
%{_datadir}/icons/hicolor/*/apps/%{name}.png

%changelog
* Fri Dec 25 2026 Lukasz Tuz <lukasz@bitsandpixels.io> - 0.5.0-1
- Release 0.5.0

* Thu Dec 24 2026 Lukasz Tuz <lukasz@bitsandpixels.io> - 0.4.0-1
- Release 0.4.0

* Wed Dec 23 2026 Lukasz Tuz <lukasz@bitsandpixels.io> - 0.3.1-1
- Release 0.3.1

* Wed Dec 23 2026 Lukasz Tuz <lukasz@bitsandpixels.io> - 0.3.0-1
- Release 0.3.0

* Wed Dec 23 2026 Lukasz Tuz <lukasz@bitsandpixels.io> - 0.2.0-1
- Release 0.2.0

* Tue Dec 22 2026 Lukasz Tuz <lukasz@bitsandpixels.io> - 0.1.0-1
- Complete native Sailfish OS Music Assistant client with library browsing, search, queue/player group control, MPRIS, and Sendspin local/Bluetooth playback
