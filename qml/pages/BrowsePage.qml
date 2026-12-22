import QtQuick 2.6
import Sailfish.Silica 1.0
import harbour.musicassistant 1.0
import "../components"

Page {
    id: page
    allowedOrientations: Orientation.All

    property string path: ""
    property string pageTitle: qsTr("Browse")

    BrowseModel {
        id: browseModel
        client: appController.maClient
        path: page.path
    }

    SilicaListView {
        id: listView
        anchors.fill: parent
        anchors.bottomMargin: appWindow.miniPlayerHeight
        clip: true
        model: browseModel

        PullDownMenu {
            MenuItem {
                text: qsTr("Refresh")
                onClicked: browseModel.reload()
            }
        }

        header: PageHeader {
            title: page.pageTitle
        }

        delegate: MediaItemDelegate {
            titleText: model.name
            subtitleText: model.subtitle
            durationText: model.durationText
            imageKey: model.imageUrl
            mediaType: model.mediaType
            itemId: model.itemId
            provider: model.provider
            uri: model.uri
            favorite: model.favorite
            isPlayable: model.isPlayable
            isFolder: model.isFolder

            onItemClicked: {
                if (model.isFolder && model.path.length > 0) {
                    pageStack.push(Qt.resolvedUrl("BrowsePage.qml"), {
                        path: model.path,
                        pageTitle: model.name
                    })
                } else if (model.mediaType === "artist"
                           || model.mediaType === "album"
                           || model.mediaType === "playlist"
                           || model.mediaType === "podcast"
                           || model.mediaType === "audiobook") {
                    pageStack.push(Qt.resolvedUrl("MediaDetailPage.qml"), {
                        itemId: model.itemId,
                        mediaType: model.mediaType,
                        provider: model.provider,
                        uri: model.uri,
                        title: model.name,
                        subtitle: model.subtitle,
                        imageUrl: model.imageUrl
                    })
                } else if (model.uri.length > 0) {
                    appController.playerModel.playMedia(model.uri, "play")
                }
            }
        }

        BusyIndicator {
            anchors.centerIn: parent
            size: BusyIndicatorSize.Medium
            running: browseModel.loading && listView.count === 0
            visible: running
        }

        ViewPlaceholder {
            enabled: listView.count === 0 && !browseModel.loading
            text: browseModel.errorText.length > 0
                  ? browseModel.errorText
                  : qsTr("Folder is empty")
        }

        VerticalScrollDecorator { }
    }
}
