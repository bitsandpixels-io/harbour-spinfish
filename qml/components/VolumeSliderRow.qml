import QtQuick 2.6
import Sailfish.Silica 1.0

Row {
    id: root

    property string playerId: ""
    property int volumeLevel: 0
    property bool volumeMuted: false

    width: parent.width
    height: Theme.itemSizeSmall
    spacing: Theme.paddingSmall

    IconButton {
        id: muteBtn
        anchors.verticalCenter: parent.verticalCenter
        icon.source: root.volumeMuted
                     ? "image://theme/icon-m-speaker-mute"
                     : "image://theme/icon-m-speaker-on"
        onClicked: appController.playerModel.toggleMute(root.playerId)
    }

    Slider {
        id: volSlider
        anchors.verticalCenter: parent.verticalCenter
        width: parent.width - muteBtn.width - Theme.paddingSmall
        minimumValue: 0
        maximumValue: 100
        stepSize: 1
        //: Volume percentage
        valueText: qsTr("%1%").arg(Math.round(value))

        Binding {
            target: volSlider
            property: "value"
            value: root.volumeLevel
            when: !volSlider.pressed
        }

        onReleased: {
            appController.playerModel.setVolume(root.playerId, Math.round(value))
        }
    }
}
