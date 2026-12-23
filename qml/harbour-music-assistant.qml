import QtQuick 2.6
import Sailfish.Silica 1.0
import Amber.Mpris 1.0
import Sailfish.Bluetooth 1.0
import harbour.musicassistant 1.0
import "pages"
import "components"

ApplicationWindow {
    id: appWindow

    property real miniPlayerHeight: miniPlayerBar.open ? miniPlayerBar.height : 0

    initialPage: Component {
        ConnectPage { }
    }
    cover: Qt.resolvedUrl("cover/CoverPage.qml")
    allowedOrientations: defaultAllowedOrientations

    Connections {
        target: appController
        onConnectedChanged: {
            if (appController.connected) {
                pageStack.replaceAbove(null, Qt.resolvedUrl("pages/HomePage.qml"))
            } else {
                pageStack.replaceAbove(null, Qt.resolvedUrl("pages/ConnectPage.qml"))
            }
        }
        onTlsPromptRequested: {
            if (!(pageStack.currentPage && pageStack.currentPage.isTlsCertDialog)) {
                pageStack.push(tlsCertDialogComponent)
            }
        }
        onActionNotification: {
            notificationBanner.show(message)
        }
    }

    MiniPlayerBar {
        id: miniPlayerBar
    }

    Rectangle {
        id: notificationBanner

        property string text: ""
        property bool shown: false

        function show(message) {
            if (!message || message.length === 0) {
                return
            }
            text = message
            shown = true
            hideTimer.restart()
        }

        anchors {
            left: parent.left
            right: parent.right
            bottom: parent.bottom
            margins: Theme.paddingMedium
            bottomMargin: Theme.paddingMedium + appWindow.miniPlayerHeight
        }
        z: 100
        height: notifLabel.height + Theme.paddingMedium * 2
        radius: Theme.paddingSmall
        color: Theme.rgba(Theme.highlightDimmerColor, 0.96)
        border.color: Theme.rgba(Theme.highlightColor, 0.45)
        border.width: Theme.pixelRatio
        opacity: shown ? 1.0 : 0.0
        visible: opacity > 0.01

        Behavior on opacity {
            FadeAnimator { duration: 200 }
        }

        Timer {
            id: hideTimer
            interval: 3500
            onTriggered: notificationBanner.shown = false
        }

        MouseArea {
            anchors.fill: parent
            onClicked: {
                hideTimer.stop()
                notificationBanner.shown = false
            }
        }

        Label {
            id: notifLabel
            anchors {
                left: parent.left
                right: parent.right
                verticalCenter: parent.verticalCenter
                margins: Theme.paddingMedium
            }
            text: notificationBanner.text
            color: Theme.primaryColor
            font.pixelSize: Theme.fontSizeSmall
            wrapMode: Text.Wrap
            maximumLineCount: 3
            truncationMode: TruncationMode.Fade
        }
    }

    Component {
        id: tlsCertDialogComponent
        TlsCertPromptDialog { }
    }

    MprisPlayer {
        id: mprisPlayer
        serviceName: "harbour-music-assistant"
        identity: qsTr("Music Assistant")
        desktopEntry: "harbour-music-assistant"
        // Amber.Mpris locks canControl, hasShuffle, and hasLoopStatus after the first
        // controller connects, so they must remain constant for MprisPlayer's lifetime.
        canControl: true
        canPlay: appController.mprisAdapter.canPlay
        canPause: appController.mprisAdapter.canPause
        canGoNext: appController.mprisAdapter.canGoNext
        canGoPrevious: appController.mprisAdapter.canGoPrevious
        canSeek: appController.mprisAdapter.canSeek
        hasShuffle: true
        hasLoopStatus: true
        playbackStatus: appController.mprisAdapter.playbackStatus === MprisAdapter.Playing
                        ? Mpris.Playing
                        : (appController.mprisAdapter.playbackStatus === MprisAdapter.Paused
                           ? Mpris.Paused : Mpris.Stopped)
        shuffle: appController.mprisAdapter.shuffle
        loopStatus: appController.mprisAdapter.loopStatus === MprisAdapter.LoopTrack
                    ? Mpris.LoopTrack
                    : (appController.mprisAdapter.loopStatus === MprisAdapter.LoopPlaylist
                       ? Mpris.LoopPlaylist : Mpris.LoopNone)
        volume: appController.mprisAdapter.volume
        position: appController.mprisAdapter.positionMs

        onPositionRequested: appController.mprisAdapter.refreshPosition()
        onPlayRequested: appController.mprisAdapter.handlePlay()
        onPauseRequested: appController.mprisAdapter.handlePause()
        onPlayPauseRequested: appController.mprisAdapter.handlePlayPause()
        onStopRequested: appController.mprisAdapter.handleStop()
        onNextRequested: appController.mprisAdapter.handleNext()
        onPreviousRequested: appController.mprisAdapter.handlePrevious()
        onSeekRequested: appController.mprisAdapter.handleSeekMs(offset)
        onSetPositionRequested: appController.mprisAdapter.handleSetPositionMs(trackId, position)
        onShuffleRequested: appController.mprisAdapter.handleShuffle(shuffle)
        onLoopStatusRequested: appController.mprisAdapter.handleLoopStatus(loopStatus)
        onVolumeRequested: appController.mprisAdapter.handleVolume(volume)
    }

    Binding {
        target: mprisPlayer.metaData
        property: "title"
        value: appController.mprisAdapter.title
    }
    Binding {
        target: mprisPlayer.metaData
        property: "contributingArtist"
        value: appController.mprisAdapter.artist
    }
    Binding {
        target: mprisPlayer.metaData
        property: "albumTitle"
        value: appController.mprisAdapter.album
    }
    Binding {
        target: mprisPlayer.metaData
        property: "duration"
        value: appController.mprisAdapter.durationMs
    }
    Binding {
        target: mprisPlayer.metaData
        property: "artUrl"
        value: appController.mprisAdapter.artUrl
    }
    Binding {
        target: mprisPlayer.metaData
        property: "trackId"
        value: appController.mprisAdapter.trackId
    }

    CurrentBluetoothAudioDevice {
        id: btAudioProbe

        function syncToBackend() {
            appController.bluetoothMonitor.updateDeviceState(
                        available, address, iconName, audioPlaying)
        }

        Component.onCompleted: syncToBackend()
        onAvailableChanged: syncToBackend()
        onAddressChanged: syncToBackend()
        onIconNameChanged: syncToBackend()
        onAudioPlayingChanged: syncToBackend()
        onAudioStreamDisconnected: appController.bluetoothMonitor.handleAudioStreamDisconnected()
    }
}
