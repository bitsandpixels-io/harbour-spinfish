import QtQuick 2.6
import Sailfish.Silica 1.0

Page {
    id: page

    readonly property real cacheMb: Math.round((appController.artworkCacheBytes / (1024.0 * 1024.0)) * 10) / 10

    allowedOrientations: Orientation.All

    Component.onCompleted: appController.refreshArtworkCacheBytes()
    onStatusChanged: {
        if (status === PageStatus.Active) {
            appController.refreshArtworkCacheBytes()
        }
    }

    Component {
        id: pairingDialogComponent
        Dialog {
            id: pairingDlg
            readonly property bool suppressMiniPlayer: true
            readonly property bool isDialog: true
            allowedOrientations: Orientation.All
            canAccept: remotePubField.text.trim().length > 0

            onAccepted: {
                appController.sendspinPlayer.importDirectPeerPairing(
                    remotePubField.text, pskField.text)
            }

            SilicaFlickable {
                anchors.fill: parent
                contentHeight: pairCol.height + Theme.paddingLarge

                Column {
                    id: pairCol
                    width: pairingDlg.width
                    spacing: Theme.paddingMedium

                    DialogHeader {
                        title: qsTr("Pair Direct Server")
                        acceptText: qsTr("Save")
                        cancelText: qsTr("Cancel")
                    }

                    TextField {
                        id: remotePubField
                        width: parent.width
                        label: qsTr("Server Public Key (Base64)")
                        placeholderText: qsTr("32-byte X25519 key in Base64")
                        inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                    }

                    PasswordField {
                        id: pskField
                        width: parent.width
                        label: qsTr("Pre-Shared Key (Base64, optional)")
                        placeholderText: qsTr("32-byte PSK in Base64")
                    }
                }
            }
        }
    }

    RemorsePopup {
        id: clearSecretsRemorse
    }

    SilicaFlickable {
        anchors.fill: parent
        anchors.bottomMargin: appWindow.miniPlayerHeight
        clip: true
        contentHeight: column.height + Theme.paddingLarge

        PullDownMenu {
            MenuItem {
                text: qsTr("Diagnostics")
                onClicked: pageStack.push(Qt.resolvedUrl("DiagnosticsPage.qml"))
            }
        }

        Column {
            id: column
            anchors.horizontalCenter: parent.horizontalCenter
            width: Screen.sizeCategory >= Screen.Large
                   ? Math.min(page.width, Theme.itemSizeHuge * 6)
                   : page.width
            spacing: Theme.paddingMedium

            PageHeader {
                title: qsTr("Settings")
            }

            SectionHeader {
                text: qsTr("Server & Security")
            }

            DetailItem {
                label: qsTr("Server URL")
                value: appController.serverUrl
            }

            DetailItem {
                label: qsTr("Server Version")
                value: appController.serverVersion.length > 0
                       ? qsTr("%1 (schema v%2)").arg(appController.serverVersion).arg(appController.schemaVersion)
                       : "-"
            }

            TextField {
                id: signalingUrlField
                width: parent.width
                label: qsTr("WebRTC Signaling Server")
                placeholderText: "wss://signaling.music-assistant.io/ws"
                text: appController.signalingUrl
                inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                EnterKey.onClicked: {
                    appController.signalingUrl = text
                    focus = false
                }
                onActiveFocusChanged: {
                    if (!activeFocus && text !== appController.signalingUrl) {
                        appController.signalingUrl = text
                    }
                }
            }

            ButtonLayout {
                Button {
                    text: qsTr("Disconnect & Switch Server")
                    onClicked: appController.disconnectAndLogout()
                }
                Button {
                    text: qsTr("Clear Trusted TLS Certs")
                    onClicked: appController.clearTrustedCertificates()
                }
            }

            SectionHeader {
                text: qsTr("Local Device Player (Sendspin)")
            }

            TextSwitch {
                text: qsTr("Enable Local Sailfish Player")
                description: qsTr("Stream audio directly to this phone or connected Bluetooth speaker")
                checked: appController.sendspinPlayer.enabled
                onClicked: appController.sendspinPlayer.enabled = checked
            }

            TextField {
                id: clientNameField
                width: parent.width
                label: qsTr("Player Display Name")
                text: appController.sendspinClientName
                EnterKey.iconSource: "image://theme/icon-m-enter-accept"
                EnterKey.onClicked: {
                    appController.sendspinClientName = text
                    appController.sendspinPlayer.reconnect()
                    focus = false
                }
                onActiveFocusChanged: {
                    if (!activeFocus && text !== appController.sendspinClientName) {
                        appController.sendspinClientName = text
                        appController.sendspinPlayer.reconnect()
                    }
                }
            }

            ComboBox {
                width: parent.width
                visible: !appController.isWebRtcUrl(appController.serverUrl)
                         && appController.serverUrl.toLowerCase().indexOf("https://") !== 0
                label: qsTr("Connection Mode")
                currentIndex: appController.sendspinMode === "direct" ? 1 : 0
                menu: ContextMenu {
                    MenuItem {
                        text: qsTr("MA Proxy (:8095/sendspin)")
                        onClicked: {
                            appController.sendspinMode = "proxy"
                            appController.sendspinPlayer.reconnect()
                        }
                    }
                    MenuItem {
                        text: qsTr("Direct Noise_KKpsk2 (:8927)")
                        onClicked: {
                            appController.sendspinMode = "direct"
                            appController.sendspinPlayer.reconnect()
                        }
                    }
                }
            }

            ComboBox {
                width: parent.width
                label: qsTr("Preferred Audio Codec")
                currentIndex: {
                    var c = appController.preferredCodec
                    if (c === "flac") return 1
                    if (c === "opus") return 2
                    if (c === "pcm") return 3
                    return 0
                }
                menu: ContextMenu {
                    MenuItem {
                        text: qsTr("Auto (FLAC → Opus → PCM)")
                        onClicked: {
                            appController.preferredCodec = "auto"
                            appController.sendspinPlayer.reconnect()
                        }
                    }
                    MenuItem {
                        text: qsTr("FLAC Only (Lossless)")
                        onClicked: {
                            appController.preferredCodec = "flac"
                            appController.sendspinPlayer.reconnect()
                        }
                    }
                    MenuItem {
                        text: qsTr("Opus (Low Bandwidth)")
                        onClicked: {
                            appController.preferredCodec = "opus"
                            appController.sendspinPlayer.reconnect()
                        }
                    }
                    MenuItem {
                        text: qsTr("PCM (Uncompressed)")
                        onClicked: {
                            appController.preferredCodec = "pcm"
                            appController.sendspinPlayer.reconnect()
                        }
                    }
                }
            }

            TextSwitch {
                text: qsTr("Allow 24-bit Audio")
                description: qsTr("Request 24-bit streams (converted to 32-bit/16-bit for PulseAudio)")
                checked: appController.allow24BitAudio
                onClicked: {
                    appController.allow24BitAudio = checked
                    appController.sendspinPlayer.reconnect()
                }
            }

            Slider {
                id: bufferSlider
                width: parent.width
                label: qsTr("Jitter Buffer Size")
                minimumValue: 80
                maximumValue: 1000
                stepSize: 10
                valueText: qsTr("%1 ms").arg(Math.round(value))

                Binding {
                    target: bufferSlider
                    property: "value"
                    value: appController.bufferMs
                    when: !bufferSlider.pressed
                }

                onReleased: appController.bufferMs = Math.round(value)
            }

            DetailItem {
                label: qsTr("Sendspin Status")
                value: appController.sendspinPlayer.statusText
            }

            DetailItem {
                label: qsTr("Active Stream")
                value: appController.sendspinPlayer.activeCodecBadge.length > 0
                       ? appController.sendspinPlayer.activeCodecBadge
                       : qsTr("Idle")
            }

            DetailItem {
                label: qsTr("Clock Sync / Buffer")
                value: qsTr("RTT %1 ms • Offset %2 ms • Buf %3 ms")
                       .arg(appController.sendspinPlayer.clockRttMs)
                       .arg(appController.sendspinPlayer.clockOffsetMs)
                       .arg(appController.sendspinPlayer.bufferMs)
            }

            DetailItem {
                visible: appController.sendspinMode === "direct"
                label: qsTr("Direct Key Pairing")
                value: appController.sendspinPlayer.hasDirectPairing
                       ? qsTr("Paired")
                       : qsTr("Not paired")
            }

            DetailItem {
                visible: appController.sendspinMode === "direct"
                         && appController.sendspinPlayer.localPublicKeyBase64.length > 0
                label: qsTr("Device Public Key")
                value: appController.sendspinPlayer.localPublicKeyBase64
            }

            ButtonLayout {
                Button {
                    text: qsTr("Reconnect Sendspin")
                    onClicked: appController.sendspinPlayer.reconnect()
                }
                Button {
                    visible: appController.sendspinMode === "direct"
                    text: qsTr("Generate Direct Keys")
                    onClicked: appController.sendspinPlayer.generateAndSaveDirectKeys()
                }
                Button {
                    visible: appController.sendspinMode === "direct"
                    text: qsTr("Pair Server Key")
                    onClicked: pageStack.push(pairingDialogComponent)
                }
            }

            SectionHeader {
                text: qsTr("Bluetooth & Multi-Room Sync")
            }

            DetailItem {
                label: qsTr("Active BT Audio Device")
                value: appController.bluetoothMonitor.available
                       ? appController.bluetoothMonitor.address
                       : qsTr("None connected")
            }

            Slider {
                id: btOffsetSlider
                width: parent.width
                label: qsTr("Bluetooth A2DP Sync Offset")
                minimumValue: 0
                maximumValue: 500
                stepSize: 10
                valueText: qsTr("+%1 ms").arg(Math.round(value))

                Binding {
                    target: btOffsetSlider
                    property: "value"
                    value: appController.bluetoothMonitor.syncOffsetMs
                    when: !btOffsetSlider.pressed
                }

                onReleased: appController.bluetoothMonitor.syncOffsetMs = Math.round(value)
            }

            TextSwitch {
                text: qsTr("Auto-Pause on Bluetooth Disconnect")
                description: qsTr("Pause playback immediately if Bluetooth speaker/headset disconnects")
                checked: appController.bluetoothMonitor.autoPauseOnDisconnect
                onClicked: appController.bluetoothMonitor.autoPauseOnDisconnect = checked
            }

            SectionHeader {
                text: qsTr("Artwork Cache")
            }

            DetailItem {
                label: qsTr("Disk Usage")
                value: qsTr("%1 MB / 100 MB").arg(Number(page.cacheMb).toLocaleString(Qt.locale(), 'f', 1))
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Clear Artwork Cache")
                onClicked: appController.clearArtworkCache()
            }

            SectionHeader {
                text: qsTr("Live Debug & Diagnostics")
            }

            TextSwitch {
                text: qsTr("Log Debug Events to Journal")
                description: qsTr("Write verbose spinfish.* diagnostics live to systemd-journald")
                checked: appController.journalLoggingEnabled
                onClicked: appController.journalLoggingEnabled = checked
            }

            ButtonLayout {
                Button {
                    text: qsTr("Open Diagnostics")
                    onClicked: pageStack.push(Qt.resolvedUrl("DiagnosticsPage.qml"))
                }
                Button {
                    text: qsTr("Clear Stored Secrets")
                    onClicked: clearSecretsRemorse.execute(
                                   qsTr("Clearing all stored secrets"),
                                   function() { appController.clearStoredSecrets() })
                }
            }
        }

        VerticalScrollDecorator { }
    }
}
