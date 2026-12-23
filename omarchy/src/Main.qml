import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import DnsScout

ApplicationWindow {
    id: win
    width: 860
    height: 760
    minimumWidth: 640
    minimumHeight: 730
    visible: true
    title: qsTr("DNS Scout")
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft

    readonly property var languages: [
        { code: "zh-CN", name: "中文" },
        { code: "en", name: "English" },
        { code: "es", name: "Español" }
    ]
    // Regional variants (zh-TW, es-MX) count as their language, and one the app
    // has no translation for shows in English.
    function isCurrent(code) {
        const base = translator.language.split("-")[0];
        const shown = base === "zh" || base === "es" ? base : "en";
        return code.split("-")[0] === shown;
    }
    function nextLanguage() {
        const at = languages.findIndex(language => isCurrent(language.code));
        translator.choose(languages[(at + 1) % languages.length].code);
    }

    readonly property string status: {
        translator.language;
        switch (backend.stage) {
        case Backend.Locating: return qsTr("Finding your country…");
        case Backend.Listing: return qsTr("Updating your country's DNS list…");
        case Backend.Testing: return qsTr("Testing the servers from this computer…");
        case Backend.Applying: return qsTr("Applying the fastest DNS…");
        case Backend.Applied: return qsTr("Applied. This computer now uses the DNS above.");
        case Backend.Restoring: return qsTr("Restoring the previous DNS…");
        case Backend.Restored: return qsTr("The previous DNS is back.");
        case Backend.Failed: return failure;
        }
        return "";
    }
    readonly property string failure: {
        switch (backend.error) {
        case Backend.NoCountry: return qsTr("Couldn't find your country. Check the network, then try again.");
        case Backend.NoServers: return qsTr("Fewer than two servers passed the test, so nothing was changed.");
        case Backend.NotAuthorized: return qsTr("Permission wasn't given, so the DNS is unchanged.");
        case Backend.ApplyFailed: return qsTr("Couldn't change the DNS: %1").arg(backend.errorDetail);
        }
        return "";
    }
    readonly property string note: {
        translator.language;
        if (backend.stage !== Backend.Applied)
            return "";
        const lines = [qsTr("%1 servers tested, %2 answered.").arg(backend.tested.toLocaleString(Qt.locale(), "f", 0))
                                                         .arg(backend.responding.toLocaleString(Qt.locale(), "f", 0))];
        if (backend.added > 0)
            lines.push(qsTr("%1 new addresses were added to the list.").arg(backend.added.toLocaleString(Qt.locale(), "f", 0)));
        if (backend.listMissing)
            lines.push(qsTr("No servers are listed for this country, so well-known global servers were compared."));
        if (backend.intercepted)
            lines.push(qsTr("This network answers DNS queries itself, so the times are for the network, not the servers."));
        return lines.join(" ");
    }

    Shortcut { sequence: "?"; onActivated: help.opened ? help.close() : help.open() }
    // Closing rather than quitting lets a DNS change in progress finish.
    Shortcut { sequence: "Q"; onActivated: win.close() }
    Shortcut { sequence: "Space"; onActivated: backend.optimize() }
    Shortcut { sequence: "R"; onActivated: backend.restore() }
    Shortcut { sequence: "L"; onActivated: win.nextLanguage() }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors { fill: parent; margins: 28 }
            spacing: 12

            RowLayout {
                Layout.fillWidth: true
                Layout.bottomMargin: 8
                spacing: 16

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2

                    Label {
                        objectName: "country"
                        Layout.fillWidth: true
                        text: backend.countryCode ? backend.countryName(backend.countryCode, translator.language) : "…"
                        font.pixelSize: 32
                        font.bold: true
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.fillWidth: true
                        // Keeps its line while empty, so nothing below jumps.
                        text: backend.address !== "" ? qsTr("Your IP: %1").arg("\u2066" + backend.address + "\u2069") : " "
                        font.pixelSize: 16
                        opacity: 0.8
                        elide: Text.ElideRight
                    }
                }

                // Each language under its own name, readable to whoever wants it.
                Row {
                    Layout.alignment: Qt.AlignTop
                    spacing: 4

                    Repeater {
                        model: win.languages
                        delegate: Button {
                            id: languageButton
                            required property var modelData
                            readonly property bool current: win.isCurrent(modelData.code)
                            objectName: "language-" + modelData.code
                            text: modelData.name
                            font.pixelSize: 16
                            flat: !current
                            highlighted: current
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: translator.choose(modelData.code)
                            contentItem: Label {
                                text: languageButton.text
                                font: languageButton.font
                                color: languageButton.current ? theme.accentForeground : theme.foreground
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }
                }
            }

            ServerCard {
                objectName: "first"
                Layout.fillWidth: true
                role: qsTr("IPv4 preferred")
                server: backend.ipv4[0]
            }
            ServerCard {
                objectName: "second"
                Layout.fillWidth: true
                role: qsTr("IPv4 alternate")
                server: backend.ipv4[1]
            }
            ServerCard {
                objectName: "third"
                Layout.fillWidth: true
                role: qsTr("IPv6 preferred")
                server: backend.ipv6[0]
            }
            ServerCard {
                Layout.fillWidth: true
                role: qsTr("IPv6 alternate")
                server: backend.ipv6[1]
            }

            Label {
                objectName: "status"
                Layout.fillWidth: true
                Layout.topMargin: 8
                text: win.status
                textFormat: Text.PlainText
                font.pixelSize: 18
                font.bold: true
                wrapMode: Text.WordWrap
            }
            ProgressBar {
                Layout.fillWidth: true
                visible: backend.busy
                indeterminate: backend.stage !== Backend.Testing
                value: backend.progress
            }
            Label {
                Layout.fillWidth: true
                visible: text !== ""
                text: win.note
                font.pixelSize: 15
                opacity: 0.75
                wrapMode: Text.WordWrap
            }

            Item { Layout.fillHeight: true }

            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                Button {
                    id: optimizeButton
                    objectName: "optimizeButton"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 60
                    text: qsTr("Optimize again")
                    font.pixelSize: 20
                    highlighted: true
                    enabled: !backend.busy
                    Material.roundedScale: theme.radius
                    focusPolicy: Qt.NoFocus
                    onClicked: backend.optimize()
                    // A highlighted button colors its caption by Material's own
                    // rule, not Material.foreground, so it can't read on every accent.
                    contentItem: Label {
                        text: optimizeButton.text
                        font: optimizeButton.font
                        color: optimizeButton.enabled ? theme.accentForeground : theme.foreground
                        opacity: optimizeButton.enabled ? 1 : 0.5
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                Button {
                    objectName: "restoreButton"
                    Layout.preferredHeight: 60
                    text: qsTr("Restore previous DNS")
                    font.pixelSize: 16
                    flat: true
                    enabled: !backend.busy && backend.restorable
                    Material.roundedScale: theme.radius
                    focusPolicy: Qt.NoFocus
                    onClicked: backend.restore()
                }
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            // A popup is not an Item and doesn't inherit the window's
            // mirroring, so its content opts in.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Repeater {
                model: [
                    { keys: "Space", action: qsTr("Optimize again") },
                    { keys: "R", action: qsTr("Restore previous DNS") },
                    { keys: "L", action: qsTr("Switch language") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 64
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                        font.pixelSize: 17
                    }
                    Label { text: modelData.action; font.pixelSize: 17 }
                }
            }
        }
    }
}
