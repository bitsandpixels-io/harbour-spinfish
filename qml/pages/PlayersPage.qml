import QtQuick 2.6
import Sailfish.Silica 1.0
import "../components"

Page {
    id: page
    allowedOrientations: Orientation.All

    Component {
        id: groupEditorDialog
        Dialog {
            id: dlg
            property string targetPlayerId: ""
            property string targetPlayerName: ""
            property var candidates: []
            property var addList: []
            property var removeList: []

            onOpened: {
                candidates = appController.playerModel.availableGroupCandidates(targetPlayerId)
                addList = []
                removeList = []
            }

            onAccepted: {
                if (addList.length > 0 || removeList.length > 0) {
                    appController.playerModel.setGroupMembers(targetPlayerId, addList, removeList)
                }
            }

            SilicaFlickable {
                anchors.fill: parent
                contentHeight: dlgCol.height + Theme.paddingLarge

                Column {
                    id: dlgCol
                    width: dlg.width

                    DialogHeader {
                        title: qsTr("Group: %1").arg(dlg.targetPlayerName)
                        acceptText: qsTr("Apply")
                    }

                    Repeater {
                        model: dlg.candidates
                        delegate: TextSwitch {
                            checked: modelData.isMember
                            text: modelData.name
                            description: modelData.available ? qsTr("Available") : qsTr("Unavailable")
                            onClicked: {
                                var pid = modelData.playerId
                                var a = dlg.addList.slice()
                                var r = dlg.removeList.slice()
                                var ai = a.indexOf(pid)
                                var ri = r.indexOf(pid)
                                if (ai >= 0) a.splice(ai, 1)
                                if (ri >= 0) r.splice(ri, 1)
                                if (checked !== modelData.isMember) {
                                    if (checked) {
                                        a.push(pid)
                                    } else {
                                        r.push(pid)
                                    }
                                }
                                dlg.addList = a
                                dlg.removeList = r
                            }
                        }
                    }

                    ViewPlaceholder {
                        enabled: dlg.candidates.length === 0
                        text: qsTr("No compatible group members")
                    }
                }
            }
        }
    }

    SilicaListView {
        id: listView
        anchors.fill: parent
        anchors.bottomMargin: appWindow.miniPlayerHeight
        model: appController.playerModel

        PullDownMenu {
            MenuItem {
                text: qsTr("Refresh Players")
                onClicked: appController.playerModel.refresh()
            }
        }

        header: PageHeader {
            title: qsTr("Players & Groups")
        }

        delegate: ListItem {
            id: pDelegate
            width: listView.width
            contentHeight: cardCol.height + Theme.paddingMedium

            onClicked: appController.playerModel.selectPlayer(model.playerId)

            menu: ContextMenu {
                MenuItem {
                    text: qsTr("Set as Active Player")
                    onClicked: appController.playerModel.selectPlayer(model.playerId)
                }
                MenuItem {
                    visible: model.canGroupWith.length > 0 || model.isGroup
                    text: qsTr("Edit Group Members")
                    onClicked: pageStack.push(groupEditorDialog, {
                        targetPlayerId: model.playerId,
                        targetPlayerName: model.name
                    })
                }
                MenuItem {
                    text: model.powered ? qsTr("Turn Off") : qsTr("Turn On")
                    onClicked: appController.playerModel.togglePower(model.playerId)
                }
            }

            Column {
                id: cardCol
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.paddingSmall / 2

                Row {
                    width: parent.width
                    spacing: Theme.paddingMedium

                    Column {
                        width: parent.width - powerBtn.width - Theme.paddingMedium
                        anchors.verticalCenter: parent.verticalCenter

                        Label {
                            width: parent.width
                            text: model.name + (model.isActiveSelection ? "  ✓" : "")
                            color: model.isActiveSelection ? Theme.highlightColor : Theme.primaryColor
                            opacity: model.available ? 1.0 : 0.45
                            truncationMode: TruncationMode.Fade
                        }

                        Label {
                            width: parent.width
                            text: {
                                if (!model.available) {
                                    return qsTr("Offline")
                                }
                                if (model.syncedTo.length > 0) {
                                    return qsTr("Synced to %1").arg(model.syncedTo)
                                }
                                if (model.currentTitle.length > 0) {
                                    return model.currentArtist.length > 0
                                           ? model.currentTitle + " — " + model.currentArtist
                                           : model.currentTitle
                                }
                                return model.playbackState === "playing"
                                       ? qsTr("Playing")
                                       : (model.powered ? qsTr("Idle") : qsTr("Standby"))
                            }
                            font.pixelSize: Theme.fontSizeExtraSmall
                            color: Theme.secondaryColor
                            truncationMode: TruncationMode.Fade
                        }
                    }

                    IconButton {
                        id: powerBtn
                        anchors.verticalCenter: parent.verticalCenter
                        icon.source: model.isGroup
                                     ? "image://theme/icon-m-speaker"
                                     : "image://theme/icon-m-play"
                        highlighted: model.playbackState === "playing"
                        onClicked: appController.playerModel.playPause(model.playerId)
                    }
                }

                VolumeSliderRow {
                    width: parent.width
                    playerId: model.playerId
                    volumeLevel: model.volumeLevel
                    volumeMuted: model.volumeMuted
                }
            }
        }

        ViewPlaceholder {
            enabled: listView.count === 0
            text: qsTr("No players discovered")
            hintText: qsTr("Pull down to refresh")
        }

        VerticalScrollDecorator { }
    }
}
