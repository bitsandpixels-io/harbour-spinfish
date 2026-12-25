import QtQuick 2.6
import Sailfish.Silica 1.0

Page {
    id: page

    property string recentLogs: ""
    readonly property var diag: appController.diagnostics

    allowedOrientations: Orientation.All

    function refreshNow() {
        appController.refreshDiagnostics()
        page.recentLogs = appController.recentDebugLogs()
    }

    function formatBytes(bytes) {
        var b = Number(bytes || 0)
        if (b >= 1024 * 1024) {
            return qsTr("%1 MB").arg((b / (1024 * 1024)).toFixed(1))
        }
        if (b >= 1024) {
            return qsTr("%1 KB").arg((b / 1024).toFixed(1))
        }
        return qsTr("%1 B").arg(Math.round(b))
    }

    function formatMs(val) {
        var n = Number(val)
        if (isNaN(n) || n < 0) {
            return "-"
        }
        return qsTr("%1 ms").arg(Math.round(n))
    }

    Component.onCompleted: page.refreshNow()

    Timer {
        id: refreshTimer
        interval: 1000
        repeat: true
        running: page.status === PageStatus.Active && Qt.application.active
        triggeredOnStart: true
        onTriggered: page.refreshNow()
    }

    RemorsePopup {
        id: clearSecretsRemorse
    }

    SilicaFlickable {
        anchors.fill: parent
        anchors.bottomMargin: appWindow.miniPlayerHeight
        clip: true
        contentHeight: column.height + Theme.paddingLarge

        PullDownMenu {
            MenuItem {
                text: qsTr("Clear Stored Secrets")
                onClicked: clearSecretsRemorse.execute(
                               qsTr("Clearing all stored secrets"),
                               function() { appController.clearStoredSecrets() })
            }
            MenuItem {
                text: qsTr("Copy Diagnostics Report")
                onClicked: Clipboard.text = appController.formatDiagnosticsReport()
            }
            MenuItem {
                text: qsTr("Log Snapshot to Journal")
                onClicked: {
                    appController.logDiagnosticsSnapshot()
                    page.recentLogs = appController.recentDebugLogs()
                }
            }
            MenuItem {
                text: qsTr("Refresh")
                onClicked: page.refreshNow()
            }
        }

        Column {
            id: column
            anchors.horizontalCenter: parent.horizontalCenter
            width: Screen.sizeCategory >= Screen.Large
                   ? Math.min(page.width, Theme.itemSizeHuge * 6)
                   : page.width
            spacing: Theme.paddingMedium

            PageHeader {
                title: qsTr("Diagnostics")
            }

            SectionHeader {
                text: qsTr("Health & Live Debug")
            }

            DetailItem {
                label: qsTr("Connection Quality")
                value: {
                    var st = page.diag.healthStatus || qsTr("Unknown")
                    var sum = page.diag.healthSummary || ""
                    return sum.length > 0 ? (st + " — " + sum) : st
                }
            }

            TextSwitch {
                text: qsTr("Log Debug Events to Journal")
                description: qsTr("Stream spinfish.* debug categories live to systemd-journald")
                checked: appController.journalLoggingEnabled
                onClicked: {
                    appController.journalLoggingEnabled = checked
                    page.refreshNow()
                }
            }

            ButtonLayout {
                Button {
                    text: qsTr("Log Snapshot")
                    onClicked: {
                        appController.logDiagnosticsSnapshot()
                        page.recentLogs = appController.recentDebugLogs()
                    }
                }
                Button {
                    text: qsTr("Copy Report")
                    onClicked: Clipboard.text = appController.formatDiagnosticsReport()
                }
            }

            ButtonLayout {
                Button {
                    text: qsTr("Reconnect Sendspin")
                    enabled: appController.connected && appController.sendspinPlayer.enabled
                    onClicked: appController.sendspinPlayer.reconnect()
                }
                Button {
                    text: qsTr("Clear Stored Secrets")
                    onClicked: clearSecretsRemorse.execute(
                                   qsTr("Clearing all stored secrets"),
                                   function() { appController.clearStoredSecrets() })
                }
            }

            SectionHeader {
                text: qsTr("Connection & API")
            }

            DetailItem {
                label: qsTr("Network")
                value: page.diag.online ? qsTr("Online") : qsTr("Offline")
            }

            DetailItem {
                label: qsTr("Transport")
                value: page.diag.transportType || "-"
            }

            DetailItem {
                label: qsTr("MA API State")
                value: page.diag.apiState || "-"
            }

            DetailItem {
                label: qsTr("Server")
                value: (page.diag.serverUrl || "").length > 0
                       ? page.diag.serverUrl
                       : qsTr("Not configured")
            }

            DetailItem {
                label: qsTr("Server Version")
                value: (page.diag.serverVersion || "").length > 0
                       ? qsTr("%1 (schema v%2)").arg(page.diag.serverVersion).arg(page.diag.schemaVersion || 0)
                       : "-"
            }

            DetailItem {
                label: qsTr("RPC Latency")
                value: qsTr("Last %1 • Avg %2")
                       .arg(page.formatMs(page.diag.lastRpcLatencyMs))
                       .arg(page.formatMs(page.diag.avgRpcLatencyMs))
            }

            DetailItem {
                label: qsTr("RPC Counters")
                value: qsTr("%1 sent • %2 pending • %3 err • %4 timeout")
                       .arg(page.diag.totalRpcCalls || 0)
                       .arg(page.diag.pendingRpcCalls || 0)
                       .arg(page.diag.rpcErrors || 0)
                       .arg(page.diag.rpcTimeouts || 0)
            }

            DetailItem {
                label: qsTr("WS Reconnects")
                value: String(page.diag.wsReconnects || 0)
            }

            DetailItem {
                visible: (page.diag.lastError || "").length > 0
                label: qsTr("Last Error")
                value: page.diag.lastError || ""
            }

            SectionHeader {
                visible: !!page.diag.webrtcActive || appController.isWebRtcUrl(appController.serverUrl)
                text: qsTr("WebRTC Remote Access")
            }

            DetailItem {
                visible: !!page.diag.webrtcActive || appController.isWebRtcUrl(appController.serverUrl)
                label: qsTr("Signaling")
                value: page.diag.signalingState || "-"
            }

            DetailItem {
                visible: !!page.diag.webrtcActive || appController.isWebRtcUrl(appController.serverUrl)
                label: qsTr("Peer / ICE State")
                value: qsTr("%1 / %2 (gather: %3)")
                       .arg(page.diag.peerState || "-")
                       .arg(page.diag.iceState || "-")
                       .arg(page.diag.gatheringState || "-")
            }

            DetailItem {
                visible: !!page.diag.webrtcActive || appController.isWebRtcUrl(appController.serverUrl)
                label: qsTr("Selected ICE Pair")
                value: (page.diag.candidatePair || "").length > 0 ? page.diag.candidatePair : "-"
            }

            DetailItem {
                visible: !!page.diag.webrtcActive || appController.isWebRtcUrl(appController.serverUrl)
                label: qsTr("WebRTC RTT / Traffic")
                value: qsTr("%1 • TX %2 • RX %3")
                       .arg(page.formatMs(page.diag.webrtcRttMs))
                       .arg(page.formatBytes(page.diag.webrtcBytesSent))
                       .arg(page.formatBytes(page.diag.webrtcBytesReceived))
            }

            DetailItem {
                visible: !!page.diag.webrtcActive || appController.isWebRtcUrl(appController.serverUrl)
                label: qsTr("DataChannels")
                value: qsTr("ma-api: %1 • http_proxy: %2 • sendspin: %3")
                       .arg(page.diag.apiChannelOpen ? qsTr("open") : qsTr("closed"))
                       .arg(page.diag.httpProxyChannelOpen ? qsTr("open") : qsTr("closed"))
                       .arg(page.diag.sendspinChannelOpen ? qsTr("open") : qsTr("closed"))
            }

            SectionHeader {
                text: qsTr("Sendspin & Clock Sync")
            }

            DetailItem {
                label: qsTr("Sendspin State")
                value: qsTr("%1 (%2)")
                       .arg(page.diag.sendspinStatus || "-")
                       .arg(page.diag.sendspinMode || "-")
            }

            DetailItem {
                label: qsTr("Clock Sync")
                value: page.diag.clockSynchronized
                       ? qsTr("Synced (%1)").arg(page.diag.clockSource || "-")
                       : qsTr("Not synchronized")
            }

            DetailItem {
                label: qsTr("Clock RTT")
                value: qsTr("%1 ms (min %2 • med %3)")
                       .arg(page.diag.clockRttMs || 0)
                       .arg(page.diag.clockMinRttMs || 0)
                       .arg(page.diag.clockMedianRttMs || 0)
            }

            DetailItem {
                label: qsTr("Offset / Drift")
                value: qsTr("%1 ms • %2 ppm")
                       .arg(page.diag.clockOffsetMs || 0)
                       .arg(Number(page.diag.clockDriftPpm || 0).toFixed(2))
            }

            DetailItem {
                label: qsTr("Clock Samples")
                value: qsTr("%1 accepted • %2 rejected")
                       .arg(page.diag.clockSamples || 0)
                       .arg(page.diag.clockRejectedSamples || 0)
            }

            DetailItem {
                label: qsTr("Sendspin Reconnects")
                value: qsTr("%1 reconnects • %2 unanswered pings")
                       .arg(page.diag.sendspinReconnects || 0)
                       .arg(page.diag.unansweredPings || 0)
            }

            SectionHeader {
                text: qsTr("Buffer Health & Audio Pipeline")
            }

            ProgressBar {
                width: parent.width
                minimumValue: 0
                maximumValue: Math.max(1, Number(page.diag.targetBufferMs || 250))
                value: Math.min(maximumValue, Number(page.diag.bufferedMs || 0))
                label: qsTr("Jitter Buffer (%1 / %2 ms)")
                       .arg(page.diag.bufferedMs || 0)
                       .arg(page.diag.targetBufferMs || 250)
                valueText: qsTr("%1%").arg(page.diag.bufferFillPercent || 0)
            }

            DetailItem {
                label: qsTr("Active Stream")
                value: (page.diag.codecBadge || "").length > 0
                       ? qsTr("%1 (%2 hdr)").arg(page.diag.codecBadge).arg(page.diag.headerFormat || "-")
                       : qsTr("Idle")
            }

            DetailItem {
                label: qsTr("Ring Occupancy")
                value: qsTr("%1 / %2")
                       .arg(page.formatBytes(page.diag.bufferedBytes))
                       .arg(page.formatBytes(page.diag.bufferCapacityBytes))
            }

            DetailItem {
                label: qsTr("Playout Delay")
                value: qsTr("%1 ms (buf %2 + BT %3)")
                       .arg(page.diag.totalPlayoutDelayMs || 0)
                       .arg(page.diag.targetBufferMs || 0)
                       .arg(page.diag.btSyncOffsetMs || 0)
            }

            DetailItem {
                label: qsTr("Playout Drift")
                value: qsTr("%1 ms").arg(Number(page.diag.jitterDriftMs || 0).toFixed(1))
            }

            DetailItem {
                label: qsTr("Buffer Events")
                value: qsTr("%1 underruns • %2 slips • %3 resyncs")
                       .arg(page.diag.underruns || 0)
                       .arg(page.diag.slipCorrections || 0)
                       .arg(page.diag.hardResyncs || 0)
            }

            DetailItem {
                label: qsTr("Decoder Queue")
                value: qsTr("%1 / %2 (%3 drops • %4 err)")
                       .arg(page.diag.decoderQueueDepth || 0)
                       .arg(page.diag.decoderQueueMax || 64)
                       .arg(page.diag.droppedDecoderFrames || 0)
                       .arg(page.diag.decoderErrors || 0)
            }

            DetailItem {
                label: qsTr("Audio Sink")
                value: qsTr("%1 (%2-bit, lat %3 ms, 32-bit cap: %4)")
                       .arg(page.diag.audioSinkState || "Stopped")
                       .arg(page.diag.audioOutputBits || 0)
                       .arg(page.diag.audioSinkLatencyMs || 0)
                       .arg(page.diag.supports32Bit ? qsTr("yes") : qsTr("no"))
            }

            DetailItem {
                label: qsTr("Audio Device Buffer")
                value: qsTr("%1 (period %2)")
                       .arg(page.formatBytes(page.diag.audioDeviceBufferBytes))
                       .arg(page.formatBytes(page.diag.audioDevicePeriodBytes))
            }

            DetailItem {
                label: qsTr("Bluetooth / KeepAlive")
                value: qsTr("BT: %1 • KeepAlive: %2")
                       .arg(page.diag.btAvailable ? (page.diag.btAddress || qsTr("connected")) : qsTr("none"))
                       .arg(page.diag.keepAliveActive ? qsTr("active") : qsTr("idle"))
            }

            SectionHeader {
                text: qsTr("Recent Journal Log")
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                wrapMode: Text.WrapAnywhere
                font.pixelSize: Theme.fontSizeTiny
                font.family: "monospace"
                color: Theme.secondaryColor
                text: page.recentLogs.length > 0
                      ? page.recentLogs
                      : qsTr("No recent spinfish log lines captured yet. Enable 'Log Debug Events to Journal' or tap 'Log Snapshot'.")
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: page.recentLogs.length > 0
                text: qsTr("Clear Log View")
                onClicked: {
                    appController.clearDebugLogBuffer()
                    page.recentLogs = ""
                }
            }
        }

        VerticalScrollDecorator { }
    }
}
