import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic
import QStringClassV2

ApplicationWindow {
    id: window
    width: 640
    height: 480
    minimumWidth: 200
    minimumHeight: 250
    visible: true
    title: qsTr("QString Practice Project: Editor")

    Backend{id: backend}

    Label{
        id: lebel
        anchors.centerIn: parent
        text: backend.text
        font.pixelSize: 22
        font.bold: true
    }
}
