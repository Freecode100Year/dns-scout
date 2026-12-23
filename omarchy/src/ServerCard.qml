import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// One chosen server: its role, address, owner, and how fast it answered.
Rectangle {
    id: card

    required property string role
    // { ip, provider, ms }, or undefined while there is nothing to show.
    property var server

    implicitHeight: 92
    color: Qt.alpha(theme.foreground, 0.06)
    radius: theme.radius

    Rectangle {
        anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
        width: 4
        color: card.server ? theme.accent : Qt.alpha(theme.foreground, 0.2)
    }

    RowLayout {
        anchors { fill: parent; leftMargin: 24; rightMargin: 24 }
        spacing: 20

        Label {
            Layout.preferredWidth: 130
            text: card.role
            font.pixelSize: 17
            wrapMode: Text.WordWrap
            opacity: 0.8
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2

            Label {
                objectName: "ip"
                Layout.fillWidth: true
                // An address reads left to right in every language.
                text: card.server ? "\u2066" + card.server.ip + "\u2069" : "—"
                font.pixelSize: 23
                font.bold: true
                elide: Text.ElideRight
            }
            Label {
                Layout.fillWidth: true
                visible: text !== ""
                text: card.server ? card.server.provider : ""
                textFormat: Text.PlainText
                font.pixelSize: 15
                opacity: 0.75
                elide: Text.ElideRight
            }
        }
        Label {
            objectName: "ms"
            text: {
                translator.language; // Digits follow the language.
                if (!card.server)
                    return "";
                return card.server.ms < 0 ? qsTr("No reply")
                                          : qsTr("%1 ms").arg(card.server.ms.toLocaleString(Qt.locale(), "f", 1));
            }
            font.pixelSize: card.server && card.server.ms < 0 ? 18 : 28
            font.bold: true
            color: card.server && card.server.ms < 0 ? theme.foreground : theme.accent
        }
    }
}
