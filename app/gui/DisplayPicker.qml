import QtQuick 2.9
import QtQuick.Controls 2.2

NavigableDialog {
    id: dialog
    property var devices: []
    property var selection: []
    property int defaultWidth
    property int defaultHeight
    property int defaultFps
    property int budgetKbps
    readonly property int totalKbps: {
        var total = 0
        for (var i = 0; i < choices.count; i++) {
            var row = choices.itemAt(i)
            if (row && row.selected)
                total += row.requestedKbps
        }
        return total
    }
    property var targets: []
    readonly property real columnWidth: Math.floor((contentWidth - 152) / 4)
    readonly property bool valid: {
        if (!selection.length || choices.count !== devices.length)
            return false
        for (var i = 0; i < choices.count; i++) {
            var row = choices.itemAt(i)
            if (!row || (row.selected && !row.valid))
                return false
        }
        return true
    }

    signal picked(var devices, var settings)
    title: qsTr("Choose displays")
    contentWidth: Math.min(600, Math.max(360, stackView.width - 64))
    standardButtons: Dialog.Ok | Dialog.Cancel

    function choose(available, settings, screens) {
        var saved = settings || {}
        var options = [{key: "", label: qsTr("Automatic")}]
        for (var j = 0; screens && j < screens.length; j++)
            options.push(screens[j])
        targets = options
        list.contentY = 0
        devices = available
        selection = available.length ? [available[0]] : []
        for (var i = 0; i < choices.count; i++)
            choices.itemAt(i).load(saved[devices[i]] || {})
        open()
    }

    function toggleDevice(device) {
        var next = selection.slice()
        var position = next.indexOf(device)
        if (position < 0)
            next.push(device)
        else
            next.splice(position, 1)
        selection = next
    }

    onOpened: {
        if (choices.count)
            choices.itemAt(0).focusDevice()
    }
    onAccepted: {
        if (!valid)
            return
        var settings = {}
        for (var i = 0; i < choices.count; i++) {
            var row = choices.itemAt(i)
            if (row.selected)
                settings[devices[i]] = row.values()
        }
        picked(selection.slice(), settings)
    }

    footer: DialogButtonBox {
        standardButtons: dialog.standardButtons
        Component.onCompleted: standardButton(Dialog.Ok).enabled = Qt.binding(function() {
            return dialog.valid
        })
    }

    contentItem: Column {
        spacing: 6
        Row {
            spacing: 4
            Label { width: 124; text: qsTr("Display") }
            Repeater {
                model: [qsTr("Width"), qsTr("Height"), qsTr("FPS"), qsTr("Kbps")]
                Label { width: dialog.columnWidth; text: modelData; elide: Text.ElideRight }
            }
        }
        Flickable {
            id: list
            width: parent.width
            height: Math.min(rows.height, Math.max(60, stackView.height - 300))
            contentWidth: width
            contentHeight: rows.height
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}

            Column {
                id: rows
                width: list.width
                Repeater {
                    id: choices
                    model: dialog.devices
                    Column {
                        id: row
                        spacing: 4
                        readonly property int requestedKbps: {
                            var field = inputs.count === 4 ? inputs.itemAt(3) : null
                            return field && field.text.length ? Number(field.text) : dialog.budgetKbps
                        }
                        readonly property int device: modelData
                        readonly property bool selected: check.order > 0
                        readonly property bool valid: {
                            for (var i = 0; i < inputs.count; i++) {
                                var field = inputs.itemAt(i)
                                if (!field || !field.valid)
                                    return false
                            }
                            return inputs.count === 4
                        }
                        function focusDevice() { check.forceActiveFocus() }
                        function reveal() {
                            if (y < list.contentY)
                                list.contentY = y
                            else if (y + height > list.contentY + list.height)
                                list.contentY = y + height - list.height
                        }
                        function load(profile) {
                            var options = dialog.targets.slice()
                            var target = 0
                            if (profile.localDisplay) {
                                for (var j = 1; j < options.length; j++) {
                                    if (options[j].key === profile.localDisplay)
                                        target = j
                                }
                                if (!target) {
                                    target = options.length
                                    options.push({key: profile.localDisplay, label: qsTr("Disconnected (use automatic placement)")})
                                }
                            }
                            destination.model = options
                            destination.currentIndex = target
                            for (var i = 0; i < inputs.count; i++) {
                                var field = inputs.itemAt(i)
                                field.text = profile[field.key] || ""
                            }
                        }
                        function values() {
                            var profile = {}
                            for (var i = 0; i < inputs.count; i++) {
                                var field = inputs.itemAt(i)
                                profile[field.key] = Number(field.text)
                            }
                            if (destination.currentIndex > 0)
                                profile.localDisplay = destination.model[destination.currentIndex].key
                            return profile
                        }
                        Row {
                            spacing: 4
                            CheckBox {
                                id: check
                                objectName: "display" + row.device
                                width: 124
                                property int order: dialog.selection.indexOf(row.device) + 1
                                text: order ? qsTr("%1 (stream %2)").arg(row.device + 1).arg(order)
                                            : String(row.device + 1)
                                checked: order > 0
                                onClicked: dialog.toggleDevice(row.device)
                                onActiveFocusChanged: if (activeFocus) row.reveal()
                                Keys.onDownPressed: {
                                    if (index + 1 < choices.count)
                                        choices.itemAt(index + 1).focusDevice()
                                    else
                                        dialog.standardButton(Dialog.Ok).forceActiveFocus()
                                }
                                Keys.onUpPressed: {
                                    if (index)
                                        choices.itemAt(index - 1).focusDevice()
                                }
                            }
                            Repeater {
                                id: inputs
                                model: ["width", "height", "fps", "bitrateKbps"]
                                TextField {
                                    readonly property string key: modelData
                                    readonly property bool valid: !text.length ||
                                        (/^[0-9]+$/.test(text) && acceptableInput && (index > 1 || Number(text) % 2 === 0))
                                    objectName: key + row.device
                                    width: dialog.columnWidth
                                    enabled: row.selected
                                    placeholderText: String([dialog.defaultWidth, dialog.defaultHeight,
                                                             dialog.defaultFps, dialog.budgetKbps][index])
                                    inputMethodHints: Qt.ImhDigitsOnly
                                    validator: IntValidator {
                                        bottom: [256, 256, 10, 500][index]
                                        top: [8192, 8192, 9999, 500000][index]
                                    }
                                    color: valid ? palette.text : "#e64b45"
                                    onActiveFocusChanged: if (activeFocus) row.reveal()
                                }
                            }
                        }
                        Row {
                            visible: row.selected && destination.count > 1
                            spacing: 4
                            Label {
                                width: 124
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Local screen")
                            }
                            ComboBox {
                                id: destination
                                objectName: "localDisplay" + row.device
                                width: dialog.contentWidth - 144
                                textRole: "label"
                                onActiveFocusChanged: if (activeFocus) row.reveal()
                            }
                        }
                    }
                }
            }
        }
        Label {
            width: parent.width
            wrapMode: Text.Wrap
            text: dialog.selection.length && !dialog.valid
                  ? qsTr("Use even dimensions from 256 to 8192, 10–9999 FPS and 500–500000 Kbps.")
                  : qsTr("Each display has its own budget. Blank fields use global settings. Total: %1 Mbps.").arg(dialog.totalKbps / 1000) +
                    (dialog.totalKbps > 800000 ? " " + qsTr("Above the 800 Mbps video pacing limit.") : "")
        }
        Label {
            width: parent.width
            wrapMode: Text.Wrap
            text: dialog.selection.length > 1
                  ? qsTr("Each display opens in its own window. Closing any window ends the session.")
                  : qsTr("Select one or more displays in streaming order.")
        }
    }
}
