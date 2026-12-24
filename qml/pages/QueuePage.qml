import QtQuick 2.6
import Sailfish.Silica 1.0

Page {
    id: page
    allowedOrientations: Orientation.All

    Component.onCompleted: appController.queueModel.setPageActive(true)
    Component.onDestruction: appController.queueModel.setPageActive(false)
    onStatusChanged: {
        if (status === PageStatus.Active) {
            appController.queueModel.setPageActive(true)
        } else if (status === PageStatus.Inactive) {
            appController.queueModel.setPageActive(false)
        }
    }

    SilicaListView {
        id: listView
        anchors.fill: parent
        anchors.bottomMargin: appWindow.miniPlayerHeight
        clip: true
        model: appController.queueModel

        PullDownMenu {
            MenuItem {
                visible: listView.count > 0
                text: qsTr("Clear Queue")
                onClicked: appController.playerModel.clearQueue()
            }
            MenuItem {
                text: qsTr("Refresh")
                onClicked: appController.queueModel.reload()
            }
        }

        header: PageHeader {
            title: qsTr("Queue (%1)").arg(appController.queueModel.count)
        }

        delegate: ListItem {
            id: qItem
            width: listView.width
            contentHeight: Theme.itemSizeMedium
            highlighted: down || model.isCurrent

            onClicked: appController.playerModel.playQueueIndex(index)

            menu: ContextMenu {
                MenuItem {
                    text: qsTr("Play Now")
                    onClicked: appController.playerModel.playQueueIndex(index)
                }
                MenuItem {
                    visible: index > 0
                    text: qsTr("Move Up")
                    onClicked: appController.playerModel.moveQueueItem(model.queueItemId, -1)
                }
                MenuItem {
                    visible: index + 1 < listView.count
                    text: qsTr("Move Down")
                    onClicked: appController.playerModel.moveQueueItem(model.queueItemId, 1)
                }
                MenuItem {
                    text: qsTr("Remove from Queue")
                    onClicked: appController.playerModel.deleteQueueItem(model.queueItemId)
                }
            }

            Row {
                anchors {
                    fill: parent
                    leftMargin: Theme.horizontalPageMargin
                    rightMargin: Theme.horizontalPageMargin
                }
                spacing: Theme.paddingMedium

                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: Theme.itemSizeSmall
                    height: Theme.itemSizeSmall
                    radius: Theme.paddingSmall / 2
                    color: Theme.rgba(Theme.highlightBackgroundColor, 0.12)
                    clip: true

                    Image {
                        id: qArt
                        anchors.fill: parent
                        source: model.imageUrl.length > 0
                                ? appController.artworkImageSource(model.imageUrl)
                                : ""
                        fillMode: Image.PreserveAspectCrop
                        asynchronous: true
                    }
                    Icon {
                        anchors.centerIn: parent
                        visible: qArt.status !== Image.Ready
                        source: "image://theme/icon-m-music"
                        highlighted: qItem.highlighted
                        width: Theme.iconSizeSmallPlus
                        height: Theme.iconSizeSmallPlus
                    }
                }

                Column {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - Theme.itemSizeSmall - durLabel.width - 2 * Theme.paddingMedium

                    Label {
                        width: parent.width
                        text: model.name
                        color: model.isCurrent ? Theme.highlightColor : Theme.primaryColor
                        font.bold: model.isCurrent
                        truncationMode: TruncationMode.Fade
                    }

                    Label {
                        width: parent.width
                        visible: text.length > 0
                        text: model.artist.length > 0 && model.album.length > 0
                              //: %1 is artist name, %2 is album title
                              ? qsTr("%1 • %2").arg(model.artist).arg(model.album)
                              : (model.artist.length > 0 ? model.artist : model.album)
                        font.pixelSize: Theme.fontSizeExtraSmall
                        color: model.isCurrent ? Theme.secondaryHighlightColor : Theme.secondaryColor
                        truncationMode: TruncationMode.Fade
                    }
                }

                Label {
                    id: durLabel
                    anchors.verticalCenter: parent.verticalCenter
                    text: model.durationText
                    font.pixelSize: Theme.fontSizeExtraSmall
                    color: Theme.secondaryColor
                }
            }
        }

        BusyIndicator {
            anchors.centerIn: parent
            size: BusyIndicatorSize.Medium
            running: appController.queueModel.loading && listView.count === 0
            visible: running
        }

        ViewPlaceholder {
            enabled: listView.count === 0 && !appController.queueModel.loading
            text: appController.queueModel.errorText.length > 0
                  ? appController.queueModel.errorText
                  : qsTr("Queue is empty")
            hintText: appController.queueModel.errorText.length > 0
                      ? qsTr("Pull down to refresh")
                      : qsTr("Play or enqueue music from your library")
        }

        VerticalScrollDecorator { }
    }
}
