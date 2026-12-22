import QtQuick 2.6
import Sailfish.Silica 1.0
import harbour.musicassistant 1.0
import "../components"

Page {
    id: page
    property bool _initialFocusDone: false
    allowedOrientations: Orientation.All

    onStatusChanged: {
        if (status === PageStatus.Active && !_initialFocusDone) {
            _initialFocusDone = true
            searchField.forceActiveFocus()
        }
    }

    SearchModel {
        id: searchModel
        client: appController.maClient
    }

    function openOrPlay(item) {
        if (!item) {
            return
        }
        var mt = item.mediaType || ""
        if (mt === "artist" || mt === "album" || mt === "playlist"
                || mt === "podcast" || mt === "audiobook") {
            pageStack.push(Qt.resolvedUrl("MediaDetailPage.qml"), {
                itemId: item.itemId || "",
                mediaType: mt,
                provider: item.provider || "",
                uri: item.uri || "",
                title: item.name || "",
                subtitle: item.subtitle || "",
                imageUrl: item.imageUrl || ""
            })
        } else if (item.uri && item.uri.length > 0) {
            appController.playerModel.playMedia(item.uri, "play")
        }
    }

    readonly property var resultSections: [
        { title: qsTr("Artists"), items: searchModel.artists },
        { title: qsTr("Albums"), items: searchModel.albums },
        { title: qsTr("Tracks"), items: searchModel.tracks },
        { title: qsTr("Playlists"), items: searchModel.playlists },
        { title: qsTr("Radios"), items: searchModel.radios },
        { title: qsTr("Podcasts"), items: searchModel.podcasts },
        { title: qsTr("Audiobooks"), items: searchModel.audiobooks }
    ]

    SilicaFlickable {
        anchors.fill: parent
        anchors.bottomMargin: appWindow.miniPlayerHeight
        clip: true
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: page.width
            spacing: Theme.paddingSmall

            PageHeader {
                id: pageHeader
                title: qsTr("Search")
            }

            SearchField {
                id: searchField
                width: parent.width
                placeholderText: qsTr("Search artists, albums, tracks...")
                onTextChanged: searchModel.query = text
                EnterKey.iconSource: "image://theme/icon-m-search"
                EnterKey.onClicked: {
                    searchModel.searchNow()
                    focus = false
                }
            }

            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                size: BusyIndicatorSize.Medium
                running: searchModel.loading
                visible: running
            }

            Repeater {
                model: page.resultSections
                delegate: Column {
                    width: column.width
                    visible: (modelData.items || []).length > 0

                    SectionHeader {
                        text: modelData.title
                    }

                    Repeater {
                        model: modelData.items || []
                        delegate: MediaItemDelegate {
                            width: column.width
                            titleText: modelData.name || ""
                            subtitleText: modelData.subtitle || ""
                            durationText: modelData.durationText || ""
                            imageKey: modelData.imageUrl || ""
                            mediaType: modelData.mediaType || ""
                            itemId: modelData.itemId || ""
                            provider: modelData.provider || ""
                            uri: modelData.uri || ""
                            libraryItemId: modelData.libraryItemId || ""
                            favorite: !!modelData.favorite
                            onItemClicked: page.openOrPlay(modelData)
                        }
                    }
                }
            }
        }

        Item {
            anchors {
                top: parent.top
                topMargin: pageHeader.height + searchField.height
                left: parent.left
                right: parent.right
                bottom: parent.bottom
            }

            ViewPlaceholder {
                enabled: !searchModel.loading && searchModel.totalCount === 0
                text: searchModel.errorText.length > 0
                      ? searchModel.errorText
                      : (searchField.text.length > 0
                         ? qsTr("No search results")
                         : qsTr("Search Music Assistant"))
                hintText: searchModel.errorText.length > 0
                          ? qsTr("Check your connection and try again")
                          : (searchField.text.length > 0
                             ? qsTr("Try a different query")
                             : qsTr("Type above to search across all providers"))
            }
        }

        VerticalScrollDecorator { }
    }
}
