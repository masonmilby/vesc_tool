import QtQuick 2.7
import QtQuick.Controls 2.2
import QtQuick.Layouts 1.3
import Qt.labs.settings 1.0 as QSettings
import Qt.labs.platform 1.1

import Vedder.vesc.vescinterface 1.0
import Vedder.vesc.utility 1.0

Item {
    implicitHeight: grid.implicitHeight

    GridLayout {
        id: grid
        anchors.fill: parent
        columns: 2
        columnSpacing: 5

        CheckBox {
            id: enBox
            focusPolicy: Qt.NoFocus
            text: "Activate"
            Layout.fillWidth: true
            Layout.columnSpan: 2
            onClicked: {
                if (checked) {
                    VescIf.statsServerStart(portBox.value)
                } else {
                    VescIf.statsServerStop()
                }
            }
        }

        Text {
            text: "Port"
            color: Utility.getAppHexColor("lightText")
            Layout.fillWidth: true
        }

        // 65103 sits just past VESC Tool's own ports (65101 TCP hub, 65102 bridge, 65109 UDP
        // broadcast). onewheel's pebble_vesc retypes it in src/pkjs/index.js and its justfile.
        SpinBox {
            id: portBox
            from: 0
            to: 65535
            value: 65103
            enabled: !enBox.checked
            editable: true
            Layout.fillWidth: true
        }

        Text {
            text: "Rate (Hz)"
            color: Utility.getAppHexColor("lightText")
            Layout.fillWidth: true
        }

        SpinBox {
            id: rateBox
            from: 1
            to: 100
            value: 10
            editable: true
            Layout.fillWidth: true

            // Applies while streaming or recording: the poll watchdog re-reads the rate
            // every tick, so a change takes effect within one sample period.
            onValueChanged: VescIf.setStatsRtRateHz(value)

            QSettings.Settings {
                property alias stats_rt_rate_hz: rateBox.value
            }
        }

        Text {
            text: "Log dir"
            color: Utility.getAppHexColor("lightText")
            Layout.fillWidth: true
        }

        Rectangle {
            Layout.fillWidth: true
            height: recDirText.implicitHeight + 14
            border.width: 2
            border.color: Utility.getAppHexColor("disabledText")
            color: Utility.getAppHexColor("normalBackground")
            radius: 3

            TextInput {
                id: recDirText
                anchors.fill: parent
                anchors.margins: 7
                color: Utility.getAppHexColor("lightText")
                font.pointSize: 12
                clip: true
                text: StandardPaths.writableLocation(StandardPaths.DocumentsLocation) + "/logs"

                QSettings.Settings {
                    property alias path_stats_ndjson: recDirText.text
                }
            }
        }

        CheckBox {
            id: recBox
            focusPolicy: Qt.NoFocus
            text: "Record Telemetry (NDJSON)"
            Layout.fillWidth: true
            Layout.columnSpan: 2

            onClicked: {
                if (checked) {
                    if (VescIf.openStatsRecordFile(recDirText.text)) {
                        VescIf.emitStatusMessage("Telemetry Recording Started", true)
                    } else {
                        checked = false
                    }
                } else {
                    VescIf.closeStatsRecordFile()
                    VescIf.emitStatusMessage("Telemetry Saved", true)
                }
            }
        }

        Text {
            id: recStatusText
            Layout.fillWidth: true
            Layout.columnSpan: 2
            wrapMode: Text.WrapAnywhere
            color: Utility.getAppHexColor("lightText")
            font.pointSize: 10
            text: "Not recording"
        }

        Timer {
            repeat: true
            running: true
            interval: 500
            onTriggered: {
                enBox.checked = VescIf.statsServerIsRunning()
                recBox.checked = VescIf.isStatsRecordOpen()
                if (recBox.checked) {
                    recStatusText.text = VescIf.statsRecordFilePath() +
                                         "\n" + VescIf.statsRecordLineCount() + " lines, " +
                                         Math.round(VescIf.statsRecordByteCount() / 1024) + " kB"
                } else {
                    recStatusText.text = "Not recording"
                }
            }
        }
    }
}
