pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QStringClassV2

ApplicationWindow {
    id: window
    width: 640
    height: 480
    minimumWidth: 200
    minimumHeight: 250
    visible: true
    title: qsTr("QString Practice Project: Editor")

    Backend{
        id: backend
        onDocumentChanged: {
            if(!backend.isLargeMode && editor.text !==backend.smallText){
                const pos = editor.cursorPosition
                editor.text=backend.smallText
                editor.cursorPosition=Math.min(pos,editor.length)
            }
        }
    }

    FileDialog{
        id: fileDialog
        title: qsTr("Open Text File")
        onAccepted: backend.openFile(selectedFile)
    }

    Shortcut{
        sequences: [StandardKey.Undo]
        enabled: backend.canUndo
        onActivated: backend.undo()
    }
    Shortcut{
        sequences: [StandardKey.Redo]
        enabled: backend.canRedo
        onActivated: backend.redo()
    }

    ColumnLayout{
        anchors.fill: parent
        anchors.margins: 12
        spacing: 8

        RowLayout{
            Layout.fillWidth: true
            spacing: 8

            Button{
                text: qsTr("Open File...")
                enabled: !backend.busy
                onClicked: fileDialog.open()
            }
            Button{
                text: qsTr("Paste")
                enabled: !backend.busy
                onClicked: backend.pasteFromClipboard()
            }
            Button{
                text: qsTr("Clear")
                enabled: backend.canClear
                onClicked: backend.clear()
            }
            Item{Layout.fillWidth: true}
            Label{
                text: backend.statusText
                color: "#555"
                elide: Text.ElideLeft
                Layout.maximumWidth: 360
            }
        }

        Rectangle{
            Layout.fillWidth: true
            Layout.fillHeight: true
            border.color: "gray"
            clip: true

            ScrollView{
                id: scrollView
                anchors.fill: parent
                visible: !backend.isLargeMode
                padding: 10
                contentWidth: availableWidth
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                TextEdit{
                    id: editor
                    width: scrollView.availableWidth
                    height: Math.max(contentHeight,scrollView.availableHeight)
                    wrapMode: TextEdit.Wrap
                    focus: true
                    selectByMouse: true
                    Keys.priority: Keys.BeforeItem
                    Keys.onPressed: (event)=>{
                                        if(event.matches(StandardKey.Paste) && backend.handlePasteIfLarge())
                                        event.accepted=true
                                    }
                    onTextEdited: backend.smallText=text

                    Text{
                        width: parent.width
                        wrapMode: Text.Wrap
                        text: qsTr("Type or paste text, or click Open File... for multi-GB Files")
                        color: "#999"
                        visible: editor.length===0 && !backend.isLargeMode
                    }
                }

            }
            RowLayout{
                anchors.fill: parent
                anchors.margins: 6
                spacing: 4
                visible: backend.isLargeMode

                ListView{
                    id: virtualView
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    interactive: false
                    model: backend.viewportModel

                    readonly property int lineStepPx: 20
                    onHeightChanged: backend.visibleLines=Math.max(5,Math.floor(height/lineStepPx))

                    delegate: Text{
                        required property string lineText
                        width: virtualView.width
                        height: virtualView.lineStepPx
                        text: lineText
                        font.family: "monospace"
                        font.pixelSize: 13
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideNone
                    }
                    WheelHandler{
                        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                        onWheel: (event)=>{
                                     const lines = event.angleDelta.y>0?-3:3
                                     backend.scrollLines(lines)
                                 }
                    }
                }
                ScrollBar{
                    id: virtualScrollBar
                    Layout.fillHeight: true
                    orientation: Qt.Vertical
                    policy: ScrollBar.AlwaysOn
                    size: backend.viewportFraction
                    onPositionChanged: {
                        if(pressed){
                            const denom = Math.max(0.0001,1.0-size)
                            backend.scrollFraction=position/denom
                        }
                    }

                    Connections{
                        target: backend
                        function onViewportChanged(){
                            if(!virtualScrollBar.pressed)
                                virtualScrollBar.position=backend.scrollFraction*(1.0-virtualScrollBar.size)
                        }
                    }
                }
            }

        }
        RowLayout{
            Layout.fillWidth: true
            visible: backend.busy
            spacing: 8

            ProgressBar{
                Layout.fillWidth: true
                from: 0.0
                to: 1.0
                value: backend.progress
            }
            Button{
                text: qsTr("Cancel")
                onClicked: backend.cancelOperation()
            }
        }
        RowLayout{
            Layout.fillWidth: true
            spacing: 8

            Button{
                text: qsTr("To Upper")
                enabled: !backend.busy && backend.canClear
                onClicked: backend.toUpper()
            }
            Button{
                text: qsTr("To Lower")
                enabled: !backend.busy && backend.canClear
                onClicked: backend.toLower()
            }
            Item{Layout.fillWidth: true}
            Button{
                text: qsTr("Undo")
                enabled: backend.canUndo
                onClicked: backend.undo()
            }
            Button{
                text: qsTr("Redo")
                enabled: backend.canRedo
                onClicked: backend.redo()
            }
            Button{
                text: qsTr("Reset")
                enabled: backend.canReset
                onClicked: backend.reset()
            }
        }
    }

}
