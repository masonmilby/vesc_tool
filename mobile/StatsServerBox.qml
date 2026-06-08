import QtQuick 2.7
import QtQuick.Controls 2.2
import QtQuick.Layouts 1.3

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

        SpinBox {
            id: portBox
            from: 0
            to: 65535
            value: 65103
            enabled: !enBox.checked
            editable: true
            Layout.fillWidth: true
        }

        Timer {
            repeat: true
            running: true
            interval: 500
            onTriggered: enBox.checked = VescIf.statsServerIsRunning()
        }
    }
}
