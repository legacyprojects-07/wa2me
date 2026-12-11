import QtQuick 1.1
import com.nokia.symbian 1.1

// SymbiLink Direct - Qt Quick 1 UI (Chat list / Chat / More).
// Device-proven structure: PageStackWindow whose initialPage is a Page
// (never a nested PageStack). Page has NO title property in QQC 1.1 -
// titles are drawn as Text inside the page content. Navigation goes
// through app.pageStack with Component factories.
PageStackWindow {
    id: app
    platformSoftwareInputPanelEnabled: true // S^3 split-screen keyboard enabled as requested
    property bool inChat: false
    property string currentLog: ""

    // Helper to append to symbilinklog.txt on device (C++ writes the file)
    function logLine(msg) {
        bridge.writeLogToFile("[direct] " + msg)
        currentLog = currentLog + "[direct] " + msg + "\n"
    }

    // Open a chat: set the current jid in C++ first, then push the chat page
    function openChat(jid, name) {
        if (!bridge.openChat(jid)) return
        inChat = true
        app.pageStack.push(chatPageTemplate, { jid: jid, name: name })
    }

    // ------------------------------------------------------------------
    // CHAT LIST SCREEN (initial page)
    // ------------------------------------------------------------------
    initialPage: Page {
        id: chatListPage
        anchors.fill: parent

        // QR pairing overlay (shown when linking a device)
        Column {
            visible: bridge.qrVisible
            anchors.centerIn: parent
            width: parent.width
            spacing: 8
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                color: "white"
                text: "Scan with WhatsApp Linked devices"
            }
            Image {
                anchors.horizontalCenter: parent.horizontalCenter
                sourceSize.width: Math.max(1, Math.min(chatListPage.width - 20, chatListPage.height - 140))
                width: implicitWidth
                height: implicitHeight
                smooth: false
                cache: false
                source: bridge.qrVisible ? "image://pairing/" + bridge.qrRevision : ""
            }
            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "Close"
                onClicked: bridge.hideQr()
            }
        }

        // Header: "More" button (stats/settings live on a separate screen) + title
        Column {
            id: top
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 6 }
            spacing: 3
            Row {
                spacing: 4
                Button {
                    text: "More"
                    onClicked: app.pageStack.push(settingsPageTemplate)
                }
                Text {
                    width: parent.width - 100
                    text: "SymbiLink · Direct (experimental)"
                    color: "white"
                    font.bold: true
                    font.pixelSize: 19
                    horizontalAlignment: Text.AlignHCenter
                }
            }
            Text {
                width: parent.width
                text: bridge.status
                color: "white"
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
            }
        }

        // Native Symbian chat list
        ListView {
            id: chatList
            visible: !bridge.qrVisible
            anchors { left: parent.left; right: parent.right; top: top.bottom; bottom: composer.top; margins: 6 }
            model: bridge.chats
            clip: true
            delegate: ListItem {
                id: chatItem
                width: chatList.width
                subItemIndicator: true
                Column {
                    anchors.fill: chatItem.paddingItem
                    ListItemText {
                        width: parent.width
                        mode: chatItem.mode
                        role: "Title"
                        text: modelData.title
                        elide: Text.ElideRight
                    }
                    ListItemText {
                        width: parent.width
                        mode: chatItem.mode
                        role: "Subtitle"
                        text: modelData.preview || modelData.jid
                        elide: Text.ElideRight
                    }
                }
                onClicked: app.openChat(modelData.jid, modelData.title)
            }
        }
        ScrollDecorator { flickableItem: chatList; visible: chatList.visible }

        Text {
            visible: chatList.visible && chatList.count === 0
            anchors { left: chatList.left; right: chatList.right; top: chatList.top; bottom: chatList.bottom; margins: 8 }
            color: "white"
            wrapMode: Text.Wrap
            text: "No cached chats yet. Waiting for WhatsApp to send history or new messages."
        }

        // Bottom row: open a chat by JID (list screen only, no typing bar in chat)
        Row {
            id: composer
            visible: !bridge.qrVisible
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: 6 }
            spacing: 4
            TextField {
                id: address
                width: Math.max(120, parent.width - 160)
                placeholderText: "Chat JID (e.g. number@s.whatsapp.net)"
            }
            Button {
                text: "Open"
                onClicked: {
                    var jid = address.text.replace(/^\s+|\s+$/g, "")
                    if (jid !== "") app.openChat(jid, jid)
                }
            }
            Button {
                text: "Clear"
                onClicked: address.text = ""
            }
        }
    }

    // ------------------------------------------------------------------
    // CHAT SCREEN: bubbles, name on top, back button, date/time only,
    // no JIDs, no typing bar
    // ------------------------------------------------------------------
    Component {
        id: chatPageTemplate
        Page {
            id: chatPage
            property string jid: ""
            property string name: ""
            anchors.fill: parent

            Row {
                id: chatTop
                anchors { left: parent.left; right: parent.right; top: parent.top; margins: 6 }
                spacing: 4
                Button {
                    text: "< Back"
                    onClicked: { app.inChat = false; app.pageStack.pop() }
                }
                Text {
                    width: parent.width - 110
                    text: name !== "" ? name : jid
                    color: "white"
                    font.bold: true
                    font.pixelSize: 19
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                }
            }

            ListView {
                id: messageList
                anchors { left: parent.left; right: parent.right; top: chatTop.bottom; bottom: parent.bottom; margins: 6 }
                model: bridge.messages // current chat, refreshed via messagesChanged
                clip: true
                onCountChanged: positionViewAtEnd()
                delegate: Column {
                    width: messageList.width
                    spacing: 2
                    Rectangle {
                        width: parent.width
                        height: bubbleCol.height + 16
                        radius: 8
                        color: modelData.fromMe ? "#4CAF50" : "#2196F3"
                        border.color: "white"
                        border.width: 1
                        Column {
                            id: bubbleCol
                            x: 8
                            y: 8
                            width: parent.width - 16
                            height: childrenRect.height
                            spacing: 2
                            // Date/time only (no sender JIDs in bubbles)
                            Text {
                                width: parent.width
                                color: "white"
                                font.pixelSize: 12
                                text: modelData.time
                                elide: Text.ElideRight
                            }
                            Text {
                                width: parent.width
                                color: "white"
                                text: modelData.body
                                wrapMode: Text.Wrap
                                textFormat: Text.PlainText
                            }
                            // Save button downloads media (path logic lives in C++)
                            Button {
                                visible: modelData.hasMedia
                                width: parent.width
                                text: "Save " + modelData.media + (modelData.filename ? ": " + modelData.filename : "")
                                onClicked: {
                                    bridge.downloadMedia(modelData.msgId, modelData.filename || ("media_" + modelData.msgId))
                                    app.logLine("requested download for " + modelData.msgId)
                                }
                            }
                        }
                    }
                    Item { width: 1; height: 6 }
                }
            }
        }
    }

    // ------------------------------------------------------------------
    // MORE / SETTINGS SCREEN: stats + log access
    // ------------------------------------------------------------------
    Component {
        id: settingsPageTemplate
        Page {
            anchors.fill: parent
            Column {
                anchors { left: parent.left; right: parent.right; top: parent.top; margins: 6 }
                spacing: 6
                Text { text: "More / Settings"; color: "white"; font.bold: true; font.pixelSize: 19 }
                Text { width: parent.width; text: "Status: " + bridge.status; color: "white"; wrapMode: Text.Wrap }
                Text { text: "Chats: " + bridge.chats.length + "  ·  Messages here: " + bridge.messages.length; color: "white" }
                Button { text: "Connect"; onClicked: bridge.connectDirect() }
                Button {
                    text: "Link (QR)"
                    onClicked: { app.pageStack.pop(); bridge.showQr() }
                }
                Button {
                    text: "Log marker -> symbilinklog.txt"
                    onClicked: app.logLine("log marker from settings")
                }
                Text {
                    width: parent.width
                    text: app.currentLog
                    color: "#aaaaaa"
                    wrapMode: Text.Wrap
                    font.pixelSize: 12
                }
                Button { text: "Close"; onClicked: app.pageStack.pop() }
            }
        }
    }
}
