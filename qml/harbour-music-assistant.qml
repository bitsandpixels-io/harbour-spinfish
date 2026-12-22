import QtQuick 2.6
import Sailfish.Silica 1.0
import Amber.Mpris 1.0
import Sailfish.Bluetooth 1.0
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
            pageStack.push(tlsCertDialogComponent)
        }
    }

    MiniPlayerBar {
        id: miniPlayerBar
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
        canControl: appController.mprisAdapter.canControl
        canPlay: appController.mprisAdapter.canPlay
        canPause: appController.mprisAdapter.canPause
        canGoNext: appController.mprisAdapter.canGoNext
        canGoPrevious: appController.mprisAdapter.canGoPrevious
        canSeek: appController.mprisAdapter.canSeek
        hasShuffle: appController.mprisAdapter.hasShuffle
        hasLoopStatus: appController.mprisAdapter.hasLoopStatus
        playbackStatus: appController.mprisAdapter.playbackStatus
        shuffle: appController.mprisAdapter.shuffle
        loopStatus: appController.mprisAdapter.loopStatus
        volume: appController.mprisAdapter.volume
        position: appController.mprisAdapter.positionUs

        onPlayRequested: appController.mprisAdapter.handlePlay()
        onPauseRequested: appController.mprisAdapter.handlePause()
        onPlayPauseRequested: appController.mprisAdapter.handlePlayPause()
        onStopRequested: appController.mprisAdapter.handleStop()
        onNextRequested: appController.mprisAdapter.handleNext()
        onPreviousRequested: appController.mprisAdapter.handlePrevious()
        onSeekRequested: appController.mprisAdapter.handleSeek(offset)
        onSetPositionRequested: appController.mprisAdapter.handleSetPosition(position)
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
        value: appController.mprisAdapter.durationUs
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
