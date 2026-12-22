import QtQuick 2.6
import Sailfish.Silica 1.0

Page {
    id: pickerPage
    allowedOrientations: Orientation.All

    SilicaListView {
        id: listView
        anchors.fill: parent
        anchors.bottomMargin: appWindow.miniPlayerHeight
        clip: true
        model: appController.playerModel

        PullDownMenu {
            MenuItem {
                text: qsTr("Manage Players & Groups")
                onClicked: pageStack.replace(Qt.resolvedUrl("../pages/PlayersPage.qml"))
            }
            MenuItem {
                text: qsTr("Refresh Players")
                onClicked: appController.playerModel.refresh()
            }
        }

        header: PageHeader {
            title: qsTr("Select Player")
        }

        delegate: ListItem {
            id: pickerDelegate
            width: listView.width
            contentHeight: Theme.itemSizeMedium
            highlighted: down || model.isActiveSelection

            onClicked: {
                appController.playerModel.selectPlayer(model.playerId)
                pageStack.pop()
            }

            Row {
                anchors {
                    fill: parent
                    leftMargin: Theme.horizontalPageMargin
                    rightMargin: Theme.horizontalPageMargin
                }
                spacing: Theme.paddingMedium

                Icon {
                    anchors.verticalCenter: parent.verticalCenter
                    source: model.isGroup
                            ? "image://theme/icon-m-speaker"
                            : "image://theme/icon-m-media-artists"
                    highlighted: pickerDelegate.highlighted
                    width: Theme.iconSizeMedium
                    height: Theme.iconSizeMedium
                    opacity: model.available ? 1.0 : 0.4
                }

                Column {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - Theme.iconSizeMedium - Theme.iconSizeSmall - 2 * Theme.paddingMedium

                    Label {
                        width: parent.width
                        text: model.name
                        color: model.isActiveSelection ? Theme.highlightColor : Theme.primaryColor
                        opacity: model.available ? 1.0 : 0.5
                        truncationMode: TruncationMode.Fade
                    }

                    Label {
                        width: parent.width
                        text: {
                            if (!model.available) {
                                return qsTr("Unavailable")
                            }
                            if (model.currentTitle.length > 0) {
                                if (model.currentArtist.length > 0) {
                                    //: %1 is track title, %2 is artist name
                                    return qsTr("%1 — %2").arg(model.currentTitle).arg(model.currentArtist)
                                }
                                return model.currentTitle
                            }
                            return model.playbackState === "playing"
                                   ? qsTr("Playing")
                                   : (model.powered ? qsTr("Idle") : qsTr("Off"))
                        }
                        font.pixelSize: Theme.fontSizeExtraSmall
                        color: Theme.secondaryColor
                        truncationMode: TruncationMode.Fade
                    }
                }

                Icon {
                    anchors.verticalCenter: parent.verticalCenter
                    visible: model.isActiveSelection
                    source: "image://theme/icon-s-installed"
                    highlighted: true
                    width: Theme.iconSizeSmall
                    height: Theme.iconSizeSmall
                }
            }
        }

        ViewPlaceholder {
            enabled: listView.count === 0
            text: qsTr("No players found")
            hintText: qsTr("Pull down to refresh")
        }

        VerticalScrollDecorator { }
    }
}
