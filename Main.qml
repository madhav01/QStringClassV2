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

    Timer{
        id: busyDelayTimer
        interval: 250
        onTriggered: progressOverlay.showProgress = backend.busy
    }

    Connections{
        target: backend
        function onJobStateChanged(){
            if(backend.busy){
                if(!progressOverlay.showProgress && !busyDelayTimer.running)
                    busyDelayTimer.start()
            }else{
                busyDelayTimer.stop()
                progressOverlay.showProgress=false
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

        Flow{
            id: topFlow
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
        }

        Label{
            text: backend.statusText
            color: "#555"
            font.pixelSize: 12
            elide: Text.ElideMiddle
            Layout.fillWidth: true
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

            Rectangle{
                id: progressOverlay
                property bool showProgress: false
                visible: showProgress
                z: 2
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: 10
                height: overLayRow.implicitHeight+ 12
                radius: 8
                color: "#F5F5F5"
                border.color: "#CCC"

                RowLayout{
                    id: overLayRow
                    anchors.fill: parent
                    anchors.margins: 6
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
                    property real scrollRemainderPx: 0

                    function scrollByPixels(deltaPx: real){
                        scrollRemainderPx += deltaPx
                        const lines = Math.trunc(scrollRemainderPx / lineStepPx)
                        if(lines !== 0){
                            backend.scrollLines(lines)
                            scrollRemainderPx -= lines * lineStepPx
                        }
                    }
                    TextMetrics {
                        id: charMetrics
                        font.family: "monospace"
                        font.pixelSize: 13
                        text: "M"
                        onMetricsChanged: virtualView.updateMaxCols()
                    }

                    function updateMaxCols() {
                        if (width > 0 && charMetrics.advanceWidth > 0)
                            backend.maxVisualCols = Math.max(20, Math.floor((width - 8) / charMetrics.advanceWidth))
                    }

                    onWidthChanged: updateMaxCols()
                    onHeightChanged: backend.visibleLines = Math.max(5, Math.floor(height / lineStepPx))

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
                    DragHandler{
                        id: touchScroll
                        target: null
                        xAxis.enabled: false
                        property real lastY: 0
                        property real trackedVelY: 0
                        property double lastMs: 0
                        onActiveChanged: if(active){
                                             lastY=0
                                             trackedVelY=0
                                             lastMs=Date.now()
                                             momentum.velY=0
                                         }else if(Date.now()-lastMs < 100 && Math.abs(trackedVelY)>60){
                                             momentum.velY = Math.max(-8000, Math.min(8000, trackedVelY * 1.35))
                                         }

                        onTranslationChanged: {
                            const dy=translation.y-lastY
                            lastY = translation.y
                            virtualView.scrollByPixels(-dy)

                            const now = Date.now()
                            const dtMs = Math.max(4,now - lastMs)
                            const instVel = (dy * 1000.0) / dtMs
                            trackedVelY = dtMs > 80 ? instVel : (trackedVelY * 0.4 + instVel * 0.6)
                            lastMs = now
                        }
                    }
                    FrameAnimation{
                        id: momentum
                        property real velY: 0
                        running: !touchScroll.active && Math.abs(velY) > 25
                        onTriggered: {
                            virtualView.scrollByPixels(-velY*frameTime)
                            velY *= Math.pow(0.08,frameTime)
                        }
                    }
                }
                ScrollBar{
                    id: virtualScrollBar
                    Layout.fillHeight: true
                    Layout.preferredWidth: 20
                    orientation: Qt.Vertical
                    policy: ScrollBar.AlwaysOn
                    size: backend.viewportFraction
                    onPositionChanged: {
                        if(pressed){
                            momentum.velY=0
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

        Flow{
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
