import QtQuick 2.6
import Sailfish.Silica 1.0

ListItem {
    id: delegateItem

    property string titleText: ""
    property string subtitleText: ""
    property string durationText: ""
    property string imageKey: ""
    property string mediaType: ""
    property string itemId: ""
    property string provider: ""
    property string uri: ""
    property string libraryItemId: ""
    property bool favorite: false
    property bool isPlayable: true
    property bool isFolder: false
    property string fallbackIcon: "image://theme/icon-m-music"
    readonly property bool hasPlayableContext: isPlayable && uri.length > 0
    readonly property bool hasFavoriteAction: uri.length > 0 && !isFolder
    readonly property bool hasContextMenu: hasPlayableContext || hasFavoriteAction

    signal itemClicked()

    width: ListView.view ? ListView.view.width : parent.width
    contentHeight: Theme.itemSizeMedium

    onClicked: itemClicked()

    menu: hasContextMenu ? contextMenuComponent : null

    Component {
        id: contextMenuComponent

        ContextMenu {
            MenuItem {
                visible: delegateItem.hasPlayableContext
                text: qsTr("Play Now")
                onClicked: appController.playerModel.playMedia(delegateItem.uri, "play")
            }
            MenuItem {
                visible: delegateItem.hasPlayableContext
                text: qsTr("Play Next")
                onClicked: appController.playerModel.playMedia(delegateItem.uri, "next")
            }
            MenuItem {
                visible: delegateItem.hasPlayableContext
                text: qsTr("Add to Queue")
                onClicked: appController.playerModel.playMedia(delegateItem.uri, "add")
            }
            MenuItem {
                visible: delegateItem.hasPlayableContext
                         && (delegateItem.mediaType === "track"
                             || delegateItem.mediaType === "album"
                             || delegateItem.mediaType === "artist"
                             || delegateItem.mediaType === "playlist")
                text: qsTr("Start Radio")
                onClicked: appController.playerModel.playMedia(delegateItem.uri, "replace", true)
            }
            MenuItem {
                visible: delegateItem.hasFavoriteAction
                text: delegateItem.favorite ? qsTr("Remove from Favorites") : qsTr("Add to Favorites")
                onClicked: appController.toggleFavorite(
                               delegateItem.uri,
                               delegateItem.mediaType,
                               delegateItem.libraryItemId,
                               delegateItem.itemId,
                               delegateItem.favorite)
            }
        }
    }

    Item {
        id: rowContent
        anchors {
            fill: parent
            leftMargin: Theme.horizontalPageMargin
            rightMargin: Theme.horizontalPageMargin
        }

        Rectangle {
            id: thumbBox
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            width: Theme.itemSizeSmall
            height: Theme.itemSizeSmall
            radius: delegateItem.mediaType === "artist" ? width / 2 : Theme.paddingSmall / 2
            color: Theme.rgba(Theme.highlightBackgroundColor, 0.12)
            clip: true

            Image {
                id: thumbImage
                anchors.fill: parent
                source: delegateItem.imageKey.length > 0
                        ? appController.artworkImageSource(delegateItem.imageKey)
                        : ""
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
                cache: true
            }

            Icon {
                anchors.centerIn: parent
                visible: thumbImage.status !== Image.Ready
                source: delegateItem.isFolder
                        ? "image://theme/icon-m-folder"
                        : delegateItem.fallbackIcon
                highlighted: delegateItem.highlighted
                width: Theme.iconSizeSmallPlus
                height: Theme.iconSizeSmallPlus
                opacity: 0.7
            }
        }

        Column {
            anchors {
                left: thumbBox.right
                leftMargin: Theme.paddingMedium
                right: trailingRow.left
                rightMargin: Theme.paddingSmall
                verticalCenter: parent.verticalCenter
            }

            Label {
                width: parent.width
                text: delegateItem.titleText
                color: delegateItem.highlighted ? Theme.highlightColor : Theme.primaryColor
                truncationMode: TruncationMode.Fade
            }

            Label {
                width: parent.width
                visible: text.length > 0
                text: delegateItem.subtitleText
                font.pixelSize: Theme.fontSizeExtraSmall
                color: delegateItem.highlighted ? Theme.secondaryHighlightColor : Theme.secondaryColor
                truncationMode: TruncationMode.Fade
            }
        }

        Row {
            id: trailingRow
            anchors {
                right: parent.right
                verticalCenter: parent.verticalCenter
            }
            spacing: Theme.paddingSmall

            Icon {
                visible: delegateItem.favorite
                anchors.verticalCenter: parent.verticalCenter
                source: "image://theme/icon-s-favorite"
                highlighted: delegateItem.highlighted
                width: Theme.iconSizeExtraSmall
                height: Theme.iconSizeExtraSmall
            }

            Label {
                visible: delegateItem.durationText.length > 0
                anchors.verticalCenter: parent.verticalCenter
                text: delegateItem.durationText
                font.pixelSize: Theme.fontSizeExtraSmall
                color: delegateItem.highlighted ? Theme.secondaryHighlightColor : Theme.secondaryColor
            }
        }
    }
}
