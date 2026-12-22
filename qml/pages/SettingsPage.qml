import QtQuick 2.6
import Sailfish.Silica 1.0

Page {
    id: page
    allowedOrientations: Orientation.All

    property real cacheMb: Math.round((appController.artworkCacheBytes() / (1024.0 * 1024.0)) * 10) / 10

    SilicaFlickable {
        anchors.fill: parent
        anchors.bottomMargin: appWindow.miniPlayerHeight
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: page.width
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
                       ? (appController.serverVersion + " (schema v" + appController.schemaVersion + ")")
                       : "-"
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
                    }
                }
            }

            ComboBox {
                width: parent.width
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
                width: parent.width
                label: qsTr("Jitter Buffer Size")
                minimumValue: 80
                maximumValue: 1000
                stepSize: 10
                value: appController.bufferMs
                valueText: Math.round(value) + " ms"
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
                width: parent.width
                label: qsTr("Bluetooth A2DP Sync Offset")
                minimumValue: 0
                maximumValue: 500
                stepSize: 10
                value: appController.bluetoothMonitor.syncOffsetMs
                valueText: "+" + Math.round(value) + " ms"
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
                value: qsTr("%1 MB / 100 MB").arg(page.cacheMb)
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Clear Artwork Cache")
                onClicked: {
                    appController.clearArtworkCache()
                    page.cacheMb = Math.round((appController.artworkCacheBytes() / (1024.0 * 1024.0)) * 10) / 10
                }
            }
        }

        VerticalScrollDecorator { }
    }
}
