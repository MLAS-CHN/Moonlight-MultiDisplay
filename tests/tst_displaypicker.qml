import QtQuick 2.9
import QtQuick.Controls 2.2
import QtTest 1.2
import "../app/gui"

Item {
    id: stackView
    width: 640
    height: 480

    DisplayPicker {
        id: dialog
        defaultWidth: 2560
        defaultHeight: 1440
        defaultFps: 144
        budgetKbps: 500000
    }
    SignalSpy { id: selection; target: dialog; signalName: "picked" }

    TestCase {
        name: "DisplayPicker"
        when: windowShown

        function init() {
            selection.clear()
        }

        function cleanup() {
            dialog.reject()
            tryCompare(dialog, "visible", false)
        }

        function test_eightDisplays() {
            dialog.choose([0, 1, 2, 3, 4, 5, 6, 7], {})
            tryCompare(dialog, "opened", true)
            verify(dialog.height <= stackView.height)
            for (var i = 1; i < 8; i++) {
                keyClick(Qt.Key_Down)
                keyClick(Qt.Key_Space)
            }
            compare(dialog.selection.length, 8)
            var last = findChild(dialog.contentItem, "bitrateKbps7")
            verify(last.enabled)
            last.forceActiveFocus()
            keyClick(Qt.Key_1)
            keyClick(Qt.Key_0)
            keyClick(Qt.Key_0)
            verify(!dialog.valid)
            keyClick(Qt.Key_0)
            verify(dialog.valid)
            dialog.accept()
            compare(selection.signalArguments[0][1][7].bitrateKbps, 1000)
        }

        function test_localDisplays() {
            var screens = [{key: "left", label: "Left"}, {key: "right", label: "Right"}]
            dialog.choose([0, 2], {0: {localDisplay: "right"}, 2: {localDisplay: "gone"}}, screens)
            tryCompare(dialog, "opened", true)
            dialog.toggleDevice(2)
            var first = findChild(dialog.contentItem, "localDisplay0")
            var second = findChild(dialog.contentItem, "localDisplay2")
            compare(first.currentIndex, 2)
            compare(second.currentIndex, 3)
            second.currentIndex = 1
            dialog.accept()
            tryCompare(dialog, "visible", false)
            var profiles = selection.signalArguments[0][1]
            compare(profiles[0].localDisplay, "right")
            compare(profiles[2].localDisplay, "left")
            dialog.choose([0, 2], profiles, screens.reverse())
            tryCompare(dialog, "opened", true)
            compare(findChild(dialog.contentItem, "localDisplay0").currentIndex, 1)
            compare(findChild(dialog.contentItem, "localDisplay2").currentIndex, 2)
        }

        function test_disconnectedScreen() {
            dialog.choose([0], {0: {localDisplay: "gone"}}, [{key: "right", label: "Right"}])
            tryCompare(dialog, "opened", true)
            dialog.accept()
            tryCompare(dialog, "visible", false)
            compare(selection.signalArguments[0][1][0].localDisplay, "gone")
            dialog.choose([0], selection.signalArguments[0][1], [{key: "gone", label: "Reconnected"}])
            tryCompare(dialog, "opened", true)
            var target = findChild(dialog.contentItem, "localDisplay0")
            compare(target.currentText, "Reconnected")
            target.currentIndex = 0
            dialog.accept()
            verify(!selection.signalArguments[1][1][0].localDisplay)
        }

        function test_profiles() {
            dialog.choose([0, 2], {2: {width: 1400, height: 1050, fps: 60, bitrateKbps: 40000}})
            tryCompare(dialog, "opened", true)
            var first = findChild(dialog.contentItem, "display0")
            var second = findChild(dialog.contentItem, "display2")
            var width = findChild(dialog.contentItem, "width2")
            var fps = findChild(dialog.contentItem, "fps2")
            var cap = findChild(dialog.contentItem, "bitrateKbps0")
            compare(width.text, "1400")
            compare(fps.text, "60")
            compare(cap.placeholderText, "500000")
            verify(!width.enabled)
            dialog.toggleDevice(0)
            dialog.toggleDevice(2)
            dialog.toggleDevice(0)
            compare(dialog.totalKbps, 540000)
            verify(width.enabled)
            compare(first.order, 2)
            compare(second.order, 1)
            width.text = "1401"
            verify(!dialog.standardButton(Dialog.Ok).enabled)
            width.text = "1400"
            fps.text = "0"
            verify(!dialog.valid)
            fps.text = "60"
            cap.text = "500001"
            verify(!dialog.valid)
            cap.text = "350000"
            compare(dialog.totalKbps, 390000)
            verify(dialog.valid)
            dialog.accept()
            tryCompare(dialog, "visible", false)
            compare(selection.count, 1)
            compare(selection.signalArguments[0][0], [2, 0])
            var settings = selection.signalArguments[0][1]
            compare(settings[2], {width: 1400, height: 1050, fps: 60, bitrateKbps: 40000})
            compare(settings[0], {width: 0, height: 0, fps: 0, bitrateKbps: 350000})

            dialog.choose([0, 2], {})
            tryCompare(dialog, "opened", true)
            compare(findChild(dialog.contentItem, "width2").text, "")
            compare(findChild(dialog.contentItem, "bitrateKbps0").text, "")
        }

        function test_deviceIds() {
            dialog.choose([0, 2, 7])
            tryCompare(dialog, "opened", true)
            var first = findChild(dialog.contentItem, "display0")
            var third = findChild(dialog.contentItem, "display2")
            verify(first.checked && !third.checked)
            keyClick(Qt.Key_Space)
            compare(dialog.selection.length, 0)
            verify(!dialog.standardButton(Dialog.Ok).enabled)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Space)
            verify(third.checked)
            waitForRendering(first)
            mouseClick(first)
            compare(first.order, 2)
            compare(third.order, 1)
            dialog.accept()
            tryCompare(dialog, "visible", false)
            compare(selection.signalArguments[0][0], [2, 0])

            dialog.choose([7])
            tryCompare(dialog, "opened", true)
            verify(findChild(dialog.contentItem, "display7").checked)
            compare(dialog.selection, [7])
            dialog.reject()
            tryCompare(dialog, "visible", false)
            compare(selection.count, 1)
        }
    }
}
