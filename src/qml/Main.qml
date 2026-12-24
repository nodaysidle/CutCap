pragma ComponentBehavior: Bound

import QtQuick
import CutCap
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Dialogs
import QtQuick.Layouts

ApplicationWindow {
    id: win
    visible: true
    width: 1440
    height: 900
    minimumWidth: 800
    minimumHeight: 500
    title: Backend.projectTitle + (Backend.dirty ? " *" : "") + " — CutCap"
    color: Design.surfaceSunken

    Material.theme: Theme.darkMode ? Material.Dark : Material.Light
    Material.accent: Design.accent
    Material.background: Design.surfacePanel
    Material.foreground: Design.textPrimary
    Material.roundedScale: Design.rLg

    readonly property int panelRadius: Design.rLg
    readonly property int controlRadius: Design.rMd
    readonly property bool isTyping: activeFocusItem !== null &&
        (activeFocusItem.toString().indexOf("TextInput") !== -1 ||
         activeFocusItem.toString().indexOf("TextEdit") !== -1 ||
         activeFocusItem.toString().indexOf("TextArea") !== -1 ||
         activeFocusItem.toString().indexOf("TextField") !== -1)

    // Qt does not block application shortcuts while a modal popup or a native file dialog is
    // open, so the editing shortcuts check for one themselves.
    readonly property bool modalOpen: exportDialog.opened || shortcutsDialog.opened || discardDialog.opened || busyCloseDialog.opened ||
        importDialog.visible || saveProjectDialog.visible || openProjectDialog.visible ||
        importSrtDialog.visible || exportSrtDialog.visible
    readonly property bool keysFree: !isTyping && !modalOpen

    // Quit, Open, Import and a dropped .cutcap all replace the timeline, so each asks first when
    // the project has unsaved edits.
    property var pendingDiscard: null
    property var pendingSave: null
    property bool allowClose: false
    // Closing mid-export kills ffmpeg, and a recording or job in flight is lost, so those ask too.
    property bool allowBusyClose: false
    readonly property bool workRunning: Backend.exporting || Backend.recordingVoiceover || Backend.busy

    // A tiled window can be narrower than minimumWidth: the compositor ignores that hint. The
    // viewer and timeline are the editor; the side panels step aside when they do not fit.
    readonly property bool showInspector: width >= 800
    readonly property bool showMediaBin: width >= 560

    function urlsReplaceProject(urls) {
        for (let i = 0; i < urls.length; ++i) {
            if (String(urls[i]).toLowerCase().endsWith(".cutcap"))
                return true
        }
        return false
    }

    function runUnlessDirty(action) {
        if (!Backend.dirty) {
            action()
            return
        }
        pendingDiscard = action
        discardDialog.open()
    }

    function saveThenRun(action) {
        if (Backend.projectPath.length > 0) {
            if (Backend.saveProject() && action)
                action()
            return
        }
        pendingSave = action
        saveProjectDialog.open()
    }

    onClosing: (close) => {
        if (workRunning && !allowBusyClose) {
            close.accepted = false
            busyCloseDialog.open()
            return
        }
        if (allowClose || !Backend.dirty)
            return
        close.accepted = false
        pendingDiscard = () => {
            win.allowClose = true
            win.close()
        }
        discardDialog.open()
    }

    // Files dropped from outside the app: onto a timeline lane they land at the pointer, elsewhere
    // they are imported like the Import button. Internal media-bin drags are a different key so
    // this area does not swallow them.
    DropArea {
        anchors.fill: parent
        z: 100
        keys: ["text/uri-list"]
        onDropped: (drop) => {
            if (!drop.hasUrls)
                return
            const urls = drop.urls
            const x = drop.x
            const y = drop.y
            if (win.urlsReplaceProject(urls))
                win.runUnlessDirty(() => timelinePanel.dropUrlsAt(x, y, urls))
            else
                timelinePanel.dropUrlsAt(x, y, urls)
        }
    }

    // Dialogs (native xdg-desktop-portal on Wayland)
    FileDialog {
        id: importDialog
        title: "Import Media or Project"
        fileMode: FileDialog.OpenFiles
        nameFilters: [
            "Media & Projects (*.mp4 *.mkv *.mov *.webm *.avi *.mp3 *.m4a *.aac *.wav *.ogg *.opus *.flac *.png *.jpg *.jpeg *.webp *.bmp *.srt *.cutcap)",
            "All files (*)"
        ]
        onAccepted: {
            const files = selectedFiles
            if (win.urlsReplaceProject(files))
                win.runUnlessDirty(() => Backend.importMedia(files))
            else
                Backend.importMedia(files)
        }
    }

    FileDialog {
        id: saveProjectDialog
        title: "Save CutCap Project"
        fileMode: FileDialog.SaveFile
        nameFilters: ["CutCap Project (*.cutcap)"]
        onAccepted: {
            const action = win.pendingSave
            win.pendingSave = null
            if (Backend.saveProject(selectedFile) && action)
                action()
        }
        onRejected: win.pendingSave = null
    }

    FileDialog {
        id: openProjectDialog
        title: "Open CutCap Project"
        fileMode: FileDialog.OpenFile
        nameFilters: ["CutCap Project (*.cutcap)"]
        onAccepted: {
            const file = selectedFile
            win.runUnlessDirty(() => Backend.openProject(file))
        }
    }

    FileDialog {
        id: importSrtDialog
        title: "Import Subtitles (.srt)"
        fileMode: FileDialog.OpenFile
        nameFilters: ["SubRip Subtitles (*.srt)"]
        onAccepted: Backend.importSrtFile(selectedFile)
    }

    FileDialog {
        id: exportSrtDialog
        title: "Export Subtitles (.srt)"
        fileMode: FileDialog.SaveFile
        nameFilters: ["SubRip Subtitles (*.srt)"]
        onAccepted: Backend.exportSrtFile(selectedFile)
    }

    ExportDialog {
        id: exportDialog
    }

    ShortcutsDialog {
        id: shortcutsDialog
    }

    // Keyboard shortcuts
    Shortcut {
        sequence: "Shift+Z"
        enabled: win.keysFree
        onActivated: timelinePanel.fitTimeline()
    }
    Shortcut {
        sequence: "Ctrl+A"
        enabled: win.keysFree
        context: Qt.ApplicationShortcut
        onActivated: Backend.selectAllClips()
    }
    Shortcut {
        sequence: "Escape"
        enabled: win.keysFree
        context: Qt.ApplicationShortcut
        onActivated: Backend.clearClipSelection()
    }
    Shortcut {
        sequence: "Space"
        enabled: win.keysFree
        context: Qt.ApplicationShortcut
        onActivated: Backend.playing = !Backend.playing
    }
    Shortcut {
        sequence: "S"
        enabled: win.keysFree
        context: Qt.ApplicationShortcut
        onActivated: Backend.splitAtPlayhead()
    }
    Shortcut {
        sequence: "Ctrl+B"
        enabled: !win.modalOpen
        context: Qt.ApplicationShortcut
        onActivated: Backend.splitAtPlayhead()
    }
    Shortcut {
        sequence: "Delete"
        enabled: win.keysFree
        context: Qt.ApplicationShortcut
        onActivated: Backend.deleteSelected(false)
    }
    Shortcut {
        sequence: "Backspace"
        enabled: win.keysFree
        context: Qt.ApplicationShortcut
        onActivated: Backend.deleteSelected(false)
    }
    Shortcut {
        sequence: "Shift+Delete"
        enabled: win.keysFree
        context: Qt.ApplicationShortcut
        onActivated: Backend.deleteSelected(true)
    }
    Shortcut {
        sequences: [StandardKey.Undo]
        enabled: !win.modalOpen
        context: Qt.ApplicationShortcut
        onActivated: Backend.undo()
    }
    Shortcut {
        sequences: [StandardKey.Redo]
        enabled: !win.modalOpen
        context: Qt.ApplicationShortcut
        onActivated: Backend.redo()
    }
    Shortcut {
        sequence: "Ctrl+O"
        enabled: !win.modalOpen
        context: Qt.ApplicationShortcut
        onActivated: importDialog.open()
    }
    Shortcut {
        sequence: "Ctrl+S"
        enabled: !win.modalOpen
        context: Qt.ApplicationShortcut
        onActivated: {
            if (Backend.projectPath.length > 0) Backend.saveProject()
            else saveProjectDialog.open()
        }
    }
    Shortcut {
        sequence: "Ctrl+E"
        enabled: !win.modalOpen
        context: Qt.ApplicationShortcut
        onActivated: exportDialog.open()
    }
    Shortcut {
        sequence: "Left"
        enabled: win.keysFree
        context: Qt.ApplicationShortcut
        onActivated: Backend.playheadSec = Math.max(0, Backend.playheadSec - 0.1)
    }
    Shortcut {
        sequence: "Right"
        enabled: win.keysFree
        context: Qt.ApplicationShortcut
        onActivated: Backend.playheadSec = Backend.playheadSec + 0.1
    }
    Shortcut {
        sequence: "?"
        enabled: win.keysFree
        context: Qt.ApplicationShortcut
        onActivated: shortcutsDialog.open()
    }
    Shortcut {
        sequence: "Ctrl+Q"
        context: Qt.ApplicationShortcut
        onActivated: win.close()
    }

    Dialog {
        id: discardDialog
        objectName: "discardDialog"
        title: "Unsaved changes"
        modal: true
        anchors.centerIn: parent
        width: Math.min(420, win.width - Design.s6 * 2)
        padding: Design.s5

        Material.theme: Theme.darkMode ? Material.Dark : Material.Light
        Material.accent: Design.accent
        Material.background: Design.surfaceOverlay
        Material.foreground: Design.textPrimary

        background: Rectangle {
            color: Design.surfaceOverlay
            radius: Design.rLg
            border.color: Design.borderStrong
            border.width: 1
        }

        onClosed: win.pendingDiscard = null

        contentItem: ColumnLayout {
            spacing: Design.s4

            Text {
                Layout.fillWidth: true
                text: "This project has unsaved changes."
                color: Design.textPrimary
                font.pixelSize: Design.tBody
                wrapMode: Text.WordWrap
            }

            Text {
                Layout.fillWidth: true
                text: "Save them before continuing?"
                color: Design.textSecondary
                font.pixelSize: Design.tCaption
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Design.s3

                Item { Layout.fillWidth: true }

                ActionButton {
                    objectName: "discardCancelButton"
                    text: "Cancel"
                    fontPixelSize: Design.tBody
                    horizontalPadding: Design.s5
                    verticalPadding: Design.s2
                    onClicked: discardDialog.close()
                }

                ActionButton {
                    objectName: "discardDiscardButton"
                    text: "Discard"
                    fontPixelSize: Design.tBody
                    horizontalPadding: Design.s5
                    verticalPadding: Design.s2
                    onClicked: {
                        const action = win.pendingDiscard
                        win.pendingDiscard = null
                        discardDialog.close()
                        if (action)
                            action()
                    }
                }

                ActionButton {
                    objectName: "discardSaveButton"
                    text: "Save"
                    highlighted: true
                    fontPixelSize: Design.tBody
                    horizontalPadding: Design.s5
                    verticalPadding: Design.s2
                    onClicked: {
                        const action = win.pendingDiscard
                        win.pendingDiscard = null
                        discardDialog.close()
                        win.saveThenRun(action)
                    }
                }
            }
        }
    }

    Dialog {
        id: busyCloseDialog
        objectName: "busyCloseDialog"
        title: "Still working"
        modal: true
        anchors.centerIn: parent
        width: Math.min(420, win.width - Design.s6 * 2)
        padding: Design.s5

        Material.theme: Theme.darkMode ? Material.Dark : Material.Light
        Material.accent: Design.accent
        Material.background: Design.surfaceOverlay
        Material.foreground: Design.textPrimary

        background: Rectangle {
            color: Design.surfaceOverlay
            radius: Design.rLg
            border.color: Design.borderStrong
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: Design.s4

            Text {
                Layout.fillWidth: true
                text: Backend.exporting ? "An export is still running." : (Backend.recordingVoiceover ? "A voiceover is still recording." : "A background job is still running.")
                color: Design.textPrimary
                font.pixelSize: Design.tBody
                wrapMode: Text.WordWrap
            }

            Text {
                Layout.fillWidth: true
                text: "Quitting now stops it and discards its result."
                color: Design.textSecondary
                font.pixelSize: Design.tCaption
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Design.s3

                Item { Layout.fillWidth: true }

                ActionButton {
                    objectName: "busyQuitButton"
                    text: "Quit anyway"
                    fontPixelSize: Design.tBody
                    horizontalPadding: Design.s5
                    verticalPadding: Design.s2
                    onClicked: {
                        busyCloseDialog.close()
                        win.allowBusyClose = true
                        win.close()
                    }
                }

                ActionButton {
                    objectName: "busyKeepButton"
                    text: "Keep working"
                    highlighted: true
                    fontPixelSize: Design.tBody
                    horizontalPadding: Design.s5
                    verticalPadding: Design.s2
                    onClicked: busyCloseDialog.close()
                }
            }
        }
    }

    // Error toast: stays until dismissed or 6 s pass without the pointer over it, so a long ffmpeg
    // message can be read and copied.
    Rectangle {
        id: errorBanner
        visible: false
        z: 200
        anchors.top: parent.top
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.topMargin: 56
        width: Math.min(620, parent.width - 48)
        height: errText.implicitHeight + 20
        radius: win.controlRadius
        color: Design.surfaceOverlay
        border.color: Design.danger
        border.width: 1

        Accessible.role: Accessible.AlertMessage
        Accessible.name: errText.text

        Text {
            id: errText
            anchors.fill: parent
            anchors.margins: 10
            anchors.rightMargin: 86
            color: Design.textPrimary
            font.pixelSize: Design.tBodyLg
            wrapMode: Text.WordWrap
        }

        ActionButton {
            objectName: "errorDismissButton"
            anchors.right: parent.right
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            text: "Dismiss"
            fontPixelSize: Design.tCaption
            horizontalPadding: Design.s3
            verticalPadding: Design.s2
            onClicked: errorBanner.visible = false
        }

        HoverHandler {
            onHoveredChanged: {
                if (hovered)
                    errTimer.stop()
                else if (errorBanner.visible)
                    errTimer.restart()
            }
        }

        Timer {
            id: errTimer
            interval: 6000
            onTriggered: errorBanner.visible = false
        }
    }

    Connections {
        target: Backend
        function onErrorOccurred(msg) {
            errText.text = msg
            errorBanner.visible = true
            errTimer.restart()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 0
        spacing: 0

        // Top Bar: a quiet document strip. The project identity stays leading, commands group in
        // the middle, and the one primary action remains on the trailing edge.
        Rectangle {
            id: topBar
            objectName: "topBar"
            Layout.fillWidth: true
            Layout.preferredHeight: Design.topBarH
            color: Design.surfacePanel

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Design.s5
                anchors.rightMargin: Design.s5
                spacing: Design.s3

                // The mark is two offset cuts: compact enough for a toolbar, distinctive enough to
                // own the product without spending the theme accent on branding.
                Item {
                    objectName: "brandMark"
                    Layout.alignment: Qt.AlignVCenter
                    implicitWidth: 20
                    implicitHeight: 18
                    Rectangle { x: 0; y: 2; width: 14; height: 6; color: Design.textPrimary }
                    Rectangle { x: 6; y: 10; width: 14; height: 6; color: Design.textPrimary }
                }

                TextMetrics {
                    id: titleMetrics
                    font: titleField.font
                    text: titleField.text.length > 0 ? titleField.text : Backend.projectTitle
                }

                // A bare TextInput, not a Material TextField: the bar owns the look, and the style's
                // insets clipped the glyph tops and pushed the name away from the mark.
                TextInput {
                    id: titleField
                    objectName: "titleField"
                    Accessible.name: "Project title"
                    text: Backend.projectTitle
                    color: Design.textPrimary
                    font.family: Design.fontUi
                    font.pixelSize: Design.tBodyLg
                    font.weight: Design.wSemibold
                    selectByMouse: true
                    Layout.minimumWidth: 136
                    // Follow the name so the unsaved badge sits next to it instead of drifting.
                    Layout.preferredWidth: Math.min(230, Math.max(136, titleMetrics.width + 12))
                    Layout.maximumWidth: 230
                    Layout.preferredHeight: Design.hSmall
                    leftPadding: 0
                    rightPadding: 0
                    topPadding: 0
                    bottomPadding: 0
                    verticalAlignment: TextInput.AlignVCenter
                    onEditingFinished: Backend.setProjectTitle(text)

                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: 1
                        color: titleField.activeFocus ? Design.accent : "transparent"
                    }
                }

                Text {
                    objectName: "dirtyBadge"
                    visible: Backend.dirty
                    text: win.width >= 720 ? "UNSAVED" : "•"
                    color: Design.textSecondary
                    font.family: Design.fontMono
                    font.pixelSize: Design.tMicro
                    font.letterSpacing: 0.5
                }

                Text {
                    objectName: "importingBadge"
                    visible: Backend.importing > 0 && win.width >= 820
                    text: "PREPARING"
                    color: Design.textSecondary
                    font.family: Design.fontMono
                    font.pixelSize: Design.tMicro
                    font.letterSpacing: 0.5
                }

                Rectangle { Layout.preferredWidth: 1; Layout.preferredHeight: 18; color: Design.borderHairline }

                ActionButton { text: "Import"; flat: true; horizontalPadding: Design.s2; onClicked: importDialog.open() }
                ActionButton { text: "Open"; flat: true; horizontalPadding: Design.s2; onClicked: openProjectDialog.open() }
                ActionButton {
                    text: "Save"
                    flat: true
                    horizontalPadding: Design.s2
                    onClicked: {
                        if (Backend.projectPath.length > 0) Backend.saveProject()
                        else saveProjectDialog.open()
                    }
                }
                Rectangle { visible: win.width >= 560; Layout.preferredWidth: 1; Layout.preferredHeight: 18; color: Design.borderHairline }
                ActionButton { visible: win.width >= 560; text: "Undo"; flat: true; horizontalPadding: Design.s2; enabled: Backend.canUndo; onClicked: Backend.undo() }
                ActionButton { visible: win.width >= 560; text: "Redo"; flat: true; horizontalPadding: Design.s2; enabled: Backend.canRedo; onClicked: Backend.redo() }

                Item {
                    Layout.fillWidth: true
                    Layout.minimumWidth: Design.s3
                }

                Text {
                    id: topBarStatus
                    objectName: "topBarStatus"
                    visible: win.width >= 800
                    text: Backend.statusMessage
                    color: Design.textSecondary
                    font.family: Design.fontMono
                    font.pixelSize: Design.tCaption
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignRight
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.maximumWidth: 360

                    MouseArea {
                        id: statusHover
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.NoButton
                    }
                    ToolTip.visible: topBarStatus.truncated && statusHover.containsMouse
                    ToolTip.text: Backend.statusMessage
                    ToolTip.delay: 350
                }

                ActionButton {
                    objectName: "shortcutsButton"
                    text: "?"
                    flat: true
                    horizontalPadding: Design.s2
                    toolTipText: "Shortcuts (?)"
                    Accessible.name: "Keyboard shortcuts"
                    onClicked: shortcutsDialog.open()
                }
                ActionButton {
                    objectName: "exportButton"
                    text: Backend.exporting ? (Math.round(Backend.exportProgress * 100) + "%") : "Export"
                    highlighted: true
                    horizontalPadding: Design.s5
                    toolTipText: "Export video (Ctrl+E)"
                    onClicked: exportDialog.open()
                }
            }

            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: Design.borderHairline
            }
        }

        // Workspace over timeline; the handle between them trades viewer height for timeline height.
        SplitView {
            objectName: "workspaceSplit"
            Layout.fillWidth: true
            Layout.fillHeight: true
            orientation: Qt.Vertical

            // Main Workspace: Media Bin | Preview | Inspector
            SplitView {
                SplitView.fillHeight: true
                SplitView.minimumHeight: 140
                orientation: Qt.Horizontal

                MediaBinPanel {
                    objectName: "mediaBinPanel"
                    visible: win.showMediaBin
                    onImportRequested: importDialog.open()
                    SplitView.preferredWidth: 272
                    SplitView.minimumWidth: 200
                    SplitView.maximumWidth: 400
                }

                // 1px seams are the structure: no cards, no rounded panels.
                Rectangle {
                    visible: win.showMediaBin
                    SplitView.preferredWidth: Design.gutter
                    SplitView.fillHeight: true
                    color: Design.borderHairline
                }

                PreviewPanel {
                    objectName: "previewPanel"
                    onImportRequested: importDialog.open()
                    SplitView.fillWidth: true
                    SplitView.minimumWidth: 340
                }

                Rectangle {
                    visible: win.showInspector
                    SplitView.preferredWidth: Design.gutter
                    SplitView.fillHeight: true
                    color: Design.borderHairline
                }

                InspectorPanel {
                    objectName: "inspectorPanel"
                    visible: win.showInspector
                    onSrtImportRequested: importSrtDialog.open()
                    onSrtExportRequested: exportSrtDialog.open()
                    SplitView.preferredWidth: 320
                    SplitView.minimumWidth: 230
                    SplitView.maximumWidth: 440
                }
            }

            TimelinePanel {
                id: timelinePanel
                objectName: "timelinePanel"
                // Starts at about a third of the window so a short tile still shows the picture.
                SplitView.preferredHeight: Math.max(180, Math.min(300, Math.round(win.height * 0.36)))
                SplitView.minimumHeight: 180
            }
        }
    }
}
