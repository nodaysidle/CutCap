pragma ComponentBehavior: Bound

import QtQuick
import CutCap
import "Transitions.js" as Transitions
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Rectangle {
    id: root

    signal srtImportRequested()
    signal srtExportRequested()
    color: Design.surfacePanel
    clip: true

    readonly property var selClip: Backend.selectedClip
    readonly property var selText: Backend.selectedText
    readonly property bool hasClip: Backend.selectedClipId.length > 0 && root.selClip.id !== undefined
    readonly property bool hasText: Backend.selectedTextId.length > 0 && root.selText.id !== undefined
    readonly property bool visual: hasClip && selClip.kind !== "audio" && selClip.track !== 2
    readonly property bool photo: visual && selClip.kind === "image"
    readonly property var selXf: Backend.selectedClipTransform

    // Section label: small, secondary, sentence case, above a hairline rule. No shouting.
    component SectionLabel: Text {
        color: Design.textSecondary
        font.family: Design.fontUi
        font.pixelSize: Design.tCaption
        font.weight: Design.wMedium
        font.letterSpacing: 0.2
    }

    // One property, editable two ways: type an exact number or drag. Reset returns the default.
    component ValueRow: ColumnLayout {
        id: row
        property string label: ""
        property real value: 0
        property real from: 0
        property real to: 1
        property real step: 0.01
        property real defaultValue: 0
        property int decimals: 2
        signal edited(real value)

        Layout.fillWidth: true
        spacing: Design.s1

        RowLayout {
            Layout.fillWidth: true
            spacing: Design.s2
            SectionLabel { text: row.label; Layout.fillWidth: true; elide: Text.ElideRight }
            TextField {
                id: entry
                Layout.preferredWidth: 58
                implicitHeight: Design.hCompact
                horizontalAlignment: TextInput.AlignRight
                verticalAlignment: TextInput.AlignVCenter
                color: Design.textPrimary
                font.family: Design.fontMono
                font.pixelSize: Design.tCaption
                Accessible.name: row.label
                text: Number(row.value).toLocaleString(Qt.locale(), "f", row.decimals)
                selectByMouse: true
                leftPadding: Design.s2
                rightPadding: Design.s2
                topPadding: 0
                bottomPadding: 0
                topInset: 0
                bottomInset: 0
                background: Rectangle {
                    color: Design.surfaceSunken
                    radius: Design.rXs
                    border.width: 1
                    border.color: entry.activeFocus ? Design.focusRing : Design.borderHairline
                }
                validator: DoubleValidator { bottom: row.from; top: row.to; decimals: 4 }
                onEditingFinished: {
                    if (acceptableInput)
                        row.edited(Math.max(row.from, Math.min(row.to, Number.fromLocaleString(text))))
                    text = Number(row.value).toLocaleString(Qt.locale(), "f", row.decimals)
                }
                Connections {
                    target: row
                    function onValueChanged() {
                        if (!entry.activeFocus)
                            entry.text = Number(row.value).toLocaleString(Qt.locale(), "f", row.decimals)
                    }
                }
            }
            ActionButton {
                text: "↺"
                flat: true
                implicitWidth: Design.hCompact
                horizontalPadding: Design.s2
                verticalPadding: 0
                Accessible.name: "Reset " + row.label
                toolTipText: "Reset to " + Number(row.defaultValue).toFixed(row.decimals)
                onClicked: row.edited(row.defaultValue)
            }
        }
        CompactSlider {
            Layout.fillWidth: true
            from: row.from
            to: row.to
            stepSize: row.step
            value: row.value
            onMoved: row.edited(value)
        }
    }

    component Divider: Rectangle {
        Layout.fillWidth: true
        height: 1
        color: Design.borderHairline
    }

    // Material's touch-sized controls (48-56px) spread the inspector out; desktop-dense versions.
    component CompactSlider: Slider {
        id: slider
        implicitHeight: Design.hSmall
        // Arrow keys adjust a slider the keyboard moved focus to; the application-level Left/Right
        // playhead shortcuts must not fire on top of them. Focus from a click keeps the arrow keys
        // global, the same rule Space follows on the other controls.
        property bool focusFromMouse: false
        onFocusChanged: if (!focus) focusFromMouse = false
        Keys.onShortcutOverride: (event) => {
            if (!slider.focusFromMouse && (event.key === Qt.Key_Left || event.key === Qt.Key_Right ||
                                           event.key === Qt.Key_Up || event.key === Qt.Key_Down))
                event.accepted = true
        }
        // Observes presses without taking them, so the slider still handles the drag itself.
        MouseArea {
            anchors.fill: parent
            hoverEnabled: false
            onPressed: (mouse) => {
                slider.focusFromMouse = true
                mouse.accepted = false
            }
        }
    }

    component CompactComboBox: ComboBox {
        implicitHeight: Design.hStd
        topInset: 0
        bottomInset: 0
        font.family: Design.fontUi
        font.pixelSize: Design.tBody
    }

    component ColorSwatch: Item {
        id: swatch
        property string value: ""
        property string label: ""
        property bool selected: false
        signal picked()
        // Space is play/pause everywhere, except on a control the keyboard moved focus to.
        property bool focusFromMouse: false
        onFocusChanged: if (!focus) focusFromMouse = false
        Keys.onShortcutOverride: (event) => {
            if (event.key === Qt.Key_Space && !swatch.focusFromMouse)
                event.accepted = true
        }

        width: Design.hCompact
        height: Design.hCompact
        activeFocusOnTab: true
        Accessible.role: Accessible.RadioButton
        Accessible.name: swatch.label
        Accessible.checked: swatch.selected
        Accessible.onPressAction: swatch.picked()

        Rectangle {
            anchors.centerIn: parent
            width: Design.hCompact - Design.s2
            height: Design.hCompact - Design.s2
            radius: Design.rXs
            color: swatch.value
            border.color: swatch.selected ? Design.textPrimary : Design.borderHairline
            border.width: 2
        }
        Rectangle {
            anchors.fill: parent
            radius: Design.rSm
            color: "transparent"
            border.width: swatch.activeFocus ? 2 : 0
            border.color: Design.focusRing
        }
        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: {
                swatch.focusFromMouse = true
                swatch.forceActiveFocus()
                swatch.picked()
            }
        }
        Keys.onSpacePressed: swatch.picked()
        Keys.onReturnPressed: swatch.picked()
        HoverHandler { id: hoverHandler }
        ToolTip.visible: hoverHandler.hovered
        ToolTip.text: swatch.label
        ToolTip.delay: 400
    }

    component CollapsibleSection: Item {
        id: section
        property string title: ""
        property bool expanded: true
        default property alias content: bodyColumn.data
        property alias headerActions: actionsSlot.data

        width: parent ? parent.width : 0
        implicitHeight: sectionLayout.implicitHeight

        ColumnLayout {
            id: sectionLayout
            anchors.left: parent.left
            anchors.right: parent.right
            spacing: Design.s2

            Rectangle {
                id: headerBar
                Layout.fillWidth: true
                implicitHeight: Design.hSmall
                radius: Design.rXs
                color: headerMouse.containsMouse ? Design.surfaceRaised : Design.mix(Design.surfacePanel, Design.textPrimary, 0.035)
                border.width: activeFocus ? 1 : 0
                border.color: Design.focusRing
                activeFocusOnTab: true

                Rectangle {
                    anchors.left: parent.left
                    anchors.leftMargin: Design.s2
                    anchors.verticalCenter: parent.verticalCenter
                    width: 2
                    height: Design.s4 + Design.s2
                    color: section.expanded ? Design.textPrimary : Design.borderStrong
                }

                // Space is play/pause everywhere, except on a control the keyboard moved focus to.
                property bool focusFromMouse: false
                onFocusChanged: if (!focus) focusFromMouse = false
                Keys.onShortcutOverride: (event) => {
                    if (event.key === Qt.Key_Space && !headerBar.focusFromMouse)
                        event.accepted = true
                }
                Keys.onSpacePressed: section.expanded = !section.expanded
                Keys.onReturnPressed: section.expanded = !section.expanded

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Design.s5
                    anchors.rightMargin: Design.s2
                    spacing: Design.s2

                    MouseArea {
                        id: headerMouse
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            headerBar.focusFromMouse = true
                            headerBar.forceActiveFocus()
                            section.expanded = !section.expanded
                        }

                        RowLayout {
                            anchors.fill: parent
                            spacing: Design.s2
                            Text {
                                text: section.expanded ? "▾" : "▸"
                                color: Design.textSecondary
                                font.pixelSize: Design.tCaption
                            }
                            SectionLabel {
                                text: section.title
                                color: section.expanded ? Design.textPrimary : Design.textSecondary
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                            }
                        }
                    }

                    RowLayout {
                        id: actionsSlot
                        spacing: Design.s1
                    }
                }
            }

            ColumnLayout {
                id: bodyColumn
                Layout.fillWidth: true
                visible: section.expanded
                spacing: Design.s3
            }

            Divider {}
        }
    }

    component InspectorScrollBar: ScrollBar {
        id: sb
        policy: ScrollBar.AsNeeded
        width: 8
        contentItem: Rectangle {
            implicitWidth: 6
            radius: width / 2
            color: sb.pressed ? Design.accent : Design.borderStrong
            opacity: sb.active || sb.hovered || sb.size < 1.0 ? 0.85 : 0.0
        }
        background: Rectangle {
            color: "transparent"
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 0
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Design.topBarH
            color: "transparent"
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Design.s5
                anchors.rightMargin: Design.s3
                spacing: Design.s2
                Text {
                    text: root.hasText ? "Text" : (root.hasClip ? root.selClip.name : "Inspector")
                    color: Design.textPrimary
                    font.weight: Design.wSemibold
                    font.pixelSize: Design.tBodyLg
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                Text {
                    visible: Backend.selectedClipCount > 1
                    text: Backend.selectedClipCount + " selected"
                    color: Design.textSecondary
                    font.pixelSize: Design.tCaption
                }
                ActionButton {
                    text: "Delete"
                    visible: root.hasClip || root.hasText
                    flat: true
                    textColor: Design.danger
                    onClicked: Backend.deleteSelected(false)
                }
            }
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Design.borderHairline }
        }

        // Empty state
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !root.hasClip && !root.hasText
            Column {
                anchors.centerIn: parent
                width: parent.width - Design.s6 * 2
                spacing: Design.s3
                Text {
                    width: parent.width
                    text: "Clip controls"
                    color: Design.textPrimary
                    font.pixelSize: Design.tTitle
                    font.weight: Design.wSemibold
                    horizontalAlignment: Text.AlignHCenter
                }
                Text {
                    width: parent.width
                    text: "Select a timeline clip to adjust it. Click + between two shots to add a transition."
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    color: Design.textSecondary
                    font.pixelSize: Design.tBody
                }
            }
        }

        // Text / Caption Inspector
        ScrollView {
            id: textScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: root.hasText
            clip: true
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ScrollBar.vertical: InspectorScrollBar { objectName: "textInspectorScrollBar" }

            ColumnLayout {
                x: Design.s4
                width: Math.max(100, textScroll.availableWidth - Design.s4 * 2)
                spacing: Design.s3

                Item { implicitHeight: Design.s1 }

                SectionLabel { text: "Content" }
                TextArea {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 80
                    text: root.hasText ? root.selText.text : ""
                    wrapMode: Text.WordWrap
                    font.pixelSize: Design.tBody
                    color: Design.textPrimary
                    background: Rectangle {
                        color: Design.surfaceOverlay
                        radius: Design.rMd
                        border.color: Design.borderHairline
                    }
                    onTextChanged: {
                        if (root.hasText && activeFocus && text !== root.selText.text)
                            Backend.updateTextProperty(root.selText.id, "text", text)
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Text { text: "Font Size: " + (root.hasText ? root.selText.fontSize : 44); color: Design.textSecondary; font.pixelSize: Design.tCaption }
                    Item { Layout.fillWidth: true }
                    CheckBox {
                        text: "Bold"
                        checked: root.hasText ? root.selText.bold : true
                        font.pixelSize: Design.tCaption
                        onToggled: Backend.updateTextProperty(root.selText.id, "bold", checked)
                    }
                }
                CompactSlider {
                    Layout.fillWidth: true
                    from: 18; to: 110; stepSize: 2
                    value: root.hasText ? root.selText.fontSize : 44
                    onMoved: Backend.updateTextProperty(root.selText.id, "fontSize", Math.round(value))
                }

                ValueRow {
                    label: "Duration (s)"
                    value: root.hasText ? root.selText.durationSec : 3.0
                    from: 0.5; to: 20.0; step: 0.1; defaultValue: 3.0; decimals: 1
                    onEdited: (v) => Backend.updateTextProperty(root.selText.id, "durationSec", v)
                }

                ValueRow {
                    label: "Box Opacity"
                    value: root.hasText ? root.selText.bgOpacity : 0.65
                    from: 0.0; to: 1.0; step: 0.05; defaultValue: 0.65; decimals: 2
                    onEdited: (v) => Backend.updateTextProperty(root.selText.id, "bgOpacity", v)
                }

                Text { text: "Text Color"; color: Design.textSecondary; font.pixelSize: Design.tCaption }
                RowLayout {
                    spacing: Design.s3
                    Repeater {
                        model: ["#eceff4", Design.warning, Design.info, Design.success, Design.danger, Design.laneV2]
                        delegate: ColorSwatch {
                            id: textSwatchDelegate
                            required property var modelData
                            value: textSwatchDelegate.modelData
                            label: "Text colour " + textSwatchDelegate.modelData
                            selected: root.hasText && root.selText.color === textSwatchDelegate.modelData
                            onPicked: Backend.updateTextProperty(root.selText.id, "color", textSwatchDelegate.modelData)
                        }
                    }
                }

                Item { implicitHeight: Design.s3 }
            }
        }

        // One scrolling panel; collapsible sections keep the workspace scannable at small heights.
        ScrollView {
            id: clipScroll
            objectName: "clipInspectorScroll"
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: root.hasClip
            clip: true
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ScrollBar.vertical: InspectorScrollBar {
                id: clipScrollBar
                objectName: "clipInspectorScrollBar"
            }

            // A ScrollView positions one child; the clip sections must stack in a single column
            // or every section draws on top of the others.
            Column {
                id: clipColumn
                objectName: "clipInspectorColumn"
                x: Design.s4
                y: Design.s2
                width: Math.max(100, clipScroll.availableWidth - Design.s4 * 2)
                bottomPadding: Design.s4
                spacing: Design.s3

                CollapsibleSection {
                    objectName: "sectionTiming"
                    title: "Clip & Timing"
                    expanded: true

                    RowLayout {
                        Layout.fillWidth: true
                        visible: root.visual
                        Text { text: "Track"; color: Design.textSecondary; font.pixelSize: Design.tCaption }
                        Item { Layout.fillWidth: true }
                        ActionButton {
                            text: root.selClip.track === 0 ? "Move to V2" : "Move to V1"
                            toolTipText: "Move this clip to the other video track"
                            onClicked: Backend.moveClip(root.selClip.id, root.selClip.timelineStartSec, root.selClip.track === 0 ? 1 : 0)
                        }
                    }

                    ActionButton {
                        objectName: "trimToPicture"
                        Layout.fillWidth: true
                        visible: root.hasClip && root.selClip.trimToPictureSec !== undefined
                        text: "Trim audio to picture"
                        toolTipText: "End this audio clip at the last frame on V1 or V2"
                        onClicked: Backend.trimClip(root.selClip.id, root.selClip.timelineStartSec,
                                                   root.selClip.trimToPictureSec, root.selClip.sourceInSec)
                    }

                    ValueRow {
                        objectName: "photoDuration"
                        visible: root.photo
                        label: "Photo duration (s)"
                        value: root.photo ? root.selClip.durationSec : 5
                        from: 0.2; to: 60; step: 0.1; defaultValue: 5; decimals: 1
                        onEdited: (v) => Backend.updateClipProperty(root.selClip.id, "photoDuration", v)
                    }
                    Text {
                        visible: root.photo
                        text: "Changing duration shifts later clips on this track."
                        font.pixelSize: Design.tCaption
                        color: Design.textSecondary
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                    }
                    ValueRow {
                        visible: !root.photo
                        label: "Speed ×"
                        value: root.hasClip ? root.selClip.speed : 1.0
                        from: 0.25; to: 4.0; step: 0.05; defaultValue: 1.0; decimals: 2
                        onEdited: (v) => Backend.updateClipProperty(root.selClip.id, "speed", v)
                    }

                    SectionLabel {
                        visible: root.visual
                        text: root.selClip.hasJoin ? "Transition from previous clip" : "Entrance"
                    }
                    CompactComboBox {
                        id: transitionPicker
                        objectName: "transitionPicker"
                        visible: root.visual
                        Layout.fillWidth: true
                        textRole: "text"
                        valueRole: "value"
                        model: root.selClip.hasJoin ? Transitions.options : Transitions.options.slice(0, 2)
                        currentIndex: root.visual && !root.selClip.hasJoin && root.selClip.transitionIn !== "none"
                                      ? 1 : Transitions.indexOf(root.selClip.transitionIn)
                        onActivated: Backend.updateClipProperty(root.selClip.id, "transitionIn", currentValue)
                    }
                    ValueRow {
                        objectName: "transitionDuration"
                        visible: root.visual && root.selClip.transitionIn !== "none"
                        label: "Transition (s)"
                        value: root.visual ? root.selClip.transitionDurationSec : 0.5
                        from: 0.1; to: root.visual ? root.selClip.transitionLimit : 3
                        step: 0.05; defaultValue: Math.min(0.5, to); decimals: 2
                        onEdited: (v) => Backend.updateClipProperty(root.selClip.id, "transitionDurationSec", v)
                    }
                }

                CollapsibleSection {
                    objectName: "sectionLook"
                    visible: root.visual
                    title: "Color & Effects"
                    expanded: true
                    headerActions: ActionButton {
                        objectName: "resetLooksButton"
                        text: "Reset"
                        flat: true
                        horizontalPadding: Design.s2
                        toolTipText: "Reset brightness, contrast, saturation, blur and vignette"
                        onClicked: Backend.applyLookPreset(root.selClip.id, "neutral")
                    }

                    Flow {
                        Layout.fillWidth: true
                        spacing: Design.s1
                        Repeater {
                            model: ["Neutral", "Punch", "Mono", "Warm", "Soft"]
                            delegate: ActionButton {
                                id: delegateRoot2
                                required property var modelData
                                text: delegateRoot2.modelData
                                flat: true
                                horizontalPadding: Design.s2
                                toolTipText: "Apply the " + delegateRoot2.modelData + " look"
                                onClicked: Backend.applyLookPreset(root.selClip.id, delegateRoot2.modelData.toLowerCase())
                            }
                        }
                    }

                    ValueRow {
                        label: "Brightness"
                        value: root.hasClip ? root.selClip.brightness : 0.0
                        from: -0.5; to: 0.5; step: 0.02; defaultValue: 0.0; decimals: 2
                        onEdited: (v) => Backend.updateClipProperty(root.selClip.id, "brightness", v)
                    }

                    ValueRow {
                        label: "Contrast"
                        value: root.hasClip ? root.selClip.contrast : 1.0
                        from: 0.5; to: 2.0; step: 0.05; defaultValue: 1.0; decimals: 2
                        onEdited: (v) => Backend.updateClipProperty(root.selClip.id, "contrast", v)
                    }

                    ValueRow {
                        label: "Saturation"
                        value: root.hasClip ? root.selClip.saturation : 1.0
                        from: 0.0; to: 2.0; step: 0.05; defaultValue: 1.0; decimals: 2
                        onEdited: (v) => Backend.updateClipProperty(root.selClip.id, "saturation", v)
                    }

                    ValueRow {
                        label: "Blur"
                        value: root.hasClip ? root.selClip.blur : 0.0
                        from: 0.0; to: 20.0; step: 0.5; defaultValue: 0.0; decimals: 1
                        onEdited: (v) => Backend.updateClipProperty(root.selClip.id, "blur", v)
                    }

                    CheckBox {
                        text: "Vignette"
                        checked: root.hasClip ? root.selClip.vignette : false
                        font.pixelSize: Design.tBody
                        onToggled: Backend.updateClipProperty(root.selClip.id, "vignette", checked)
                    }
                }

                CollapsibleSection {
                    objectName: "sectionTransform"
                    visible: root.visual
                    title: "Transform & Keyframes"
                    expanded: true
                    headerActions: ActionButton {
                        text: "+ Keyframe"
                        flat: true
                        horizontalPadding: Design.s2
                        onClicked: Backend.addKeyframeAtPlayhead(root.selClip.id)
                    }

                    ValueRow {
                        label: "Position X"
                        value: root.selXf.x
                        from: 0.0; to: 1.0; step: 0.01; defaultValue: 0.5; decimals: 2
                        onEdited: (v) => Backend.updateTransformAtPlayhead(root.selClip.id, v, root.selXf.y, root.selXf.scale, root.selXf.opacity, root.selXf.rotation)
                    }

                    ValueRow {
                        label: "Position Y"
                        value: root.selXf.y
                        from: 0.0; to: 1.0; step: 0.01; defaultValue: 0.5; decimals: 2
                        onEdited: (v) => Backend.updateTransformAtPlayhead(root.selClip.id, root.selXf.x, v, root.selXf.scale, root.selXf.opacity, root.selXf.rotation)
                    }

                    ValueRow {
                        label: "Scale"
                        value: root.selXf.scale
                        from: 0.2; to: 2.5; step: 0.05; defaultValue: 1.0; decimals: 2
                        onEdited: (v) => Backend.updateTransformAtPlayhead(root.selClip.id, root.selXf.x, root.selXf.y, v, root.selXf.opacity, root.selXf.rotation)
                    }

                    ValueRow {
                        label: "Opacity"
                        value: root.selXf.opacity
                        from: 0.0; to: 1.0; step: 0.05; defaultValue: 1.0; decimals: 2
                        onEdited: (v) => Backend.updateTransformAtPlayhead(root.selClip.id, root.selXf.x, root.selXf.y, root.selXf.scale, v, root.selXf.rotation)
                    }

                    ValueRow {
                        label: "Rotation (°)"
                        value: root.selXf.rotation
                        from: -180; to: 180; step: 1; defaultValue: 0.0; decimals: 0
                        onEdited: (v) => Backend.updateTransformAtPlayhead(root.selClip.id, root.selXf.x, root.selXf.y, root.selXf.scale, root.selXf.opacity, v)
                    }

                    Repeater {
                        model: root.hasClip ? root.selClip.keyframes : []
                        delegate: RowLayout {
                            id: delegateRoot3
                            required property var modelData
                            Layout.fillWidth: true
                            Text {
                                text: "◆ " + Number(delegateRoot3.modelData.timeSec).toFixed(2) + "s  scale=" + Number(delegateRoot3.modelData.scale).toFixed(2)
                                color: Design.warning
                                font.pixelSize: Design.tCaption
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                            }
                            ActionButton {
                                text: "×"
                                flat: true
                                implicitWidth: 26
                                fontPixelSize: Design.tBodyLg
                                textColor: Design.danger
                                toolTipText: "Remove keyframe"
                                onClicked: Backend.removeKeyframe(root.selClip.id, delegateRoot3.modelData.timeSec)
                            }
                        }
                    }
                }

                CollapsibleSection {
                    objectName: "sectionAudio"
                    visible: root.hasClip && root.selClip.hasAudio === true
                    title: "Audio & Cleanup"
                    expanded: root.hasClip && root.selClip.kind === "audio"

                    ValueRow {
                        label: "Volume"
                        value: root.hasClip ? root.selClip.volume : 1.0
                        from: 0.0; to: 2.0; step: 0.05; defaultValue: 1.0; decimals: 2
                        onEdited: (v) => Backend.updateClipProperty(root.selClip.id, "volume", v)
                    }

                    CheckBox {
                        text: "Mute Clip Audio"
                        checked: root.hasClip ? root.selClip.muted : false
                        font.pixelSize: Design.tBody
                        onToggled: Backend.updateClipProperty(root.selClip.id, "muted", checked)
                    }

                    ValueRow {
                        objectName: "audioFadeIn"
                        label: "Fade in (s)"
                        value: root.hasClip ? root.selClip.fadeInSec : 0
                        to: root.hasClip ? Math.min(10, root.selClip.durationSec / 2) : 10
                        step: 0.05
                        onEdited: (v) => Backend.updateClipProperty(root.selClip.id, "fadeInSec", v)
                    }
                    ValueRow {
                        objectName: "audioFadeOut"
                        label: "Fade out (s)"
                        value: root.hasClip ? root.selClip.fadeOutSec : 0
                        to: root.hasClip ? Math.min(10, root.selClip.durationSec / 2) : 10
                        step: 0.05
                        onEdited: (v) => Backend.updateClipProperty(root.selClip.id, "fadeOutSec", v)
                    }
                    SectionLabel { text: "Audio cleanup on export" }

                    CheckBox {
                        text: "Denoise (afftdn)"
                        checked: root.hasClip ? root.selClip.audioDenoise : false
                        font.pixelSize: Design.tBody
                        onToggled: Backend.updateClipProperty(root.selClip.id, "audioDenoise", checked)
                    }
                    CheckBox {
                        text: "Voice Clarity (High-pass + EQ)"
                        checked: root.hasClip ? root.selClip.audioVoiceClarity : false
                        font.pixelSize: Design.tBody
                        onToggled: Backend.updateClipProperty(root.selClip.id, "audioVoiceClarity", checked)
                    }
                    CheckBox {
                        text: "Compressor (Even Speech)"
                        checked: root.hasClip ? root.selClip.audioCompress : false
                        font.pixelSize: Design.tBody
                        onToggled: Backend.updateClipProperty(root.selClip.id, "audioCompress", checked)
                    }
                    CheckBox {
                        text: "Loudness Normalize (-14 LUFS)"
                        checked: root.hasClip ? root.selClip.audioNormalize : false
                        font.pixelSize: Design.tBody
                        onToggled: Backend.updateClipProperty(root.selClip.id, "audioNormalize", checked)
                    }
                }

                CollapsibleSection {
                    objectName: "sectionBackground"
                    visible: root.visual
                    title: "Background & AI"
                    expanded: false

                    SectionLabel { text: "Removal Mode" }
                    CompactComboBox {
                        Layout.fillWidth: true
                        textRole: "text"
                        valueRole: "value"
                        model: [
                            { text: "None", value: "none" },
                            { text: "Chroma key", value: "chromakey" },
                            { text: "AI cutout (rembg)", value: "ai_rembg" }
                        ]
                        currentIndex: root.hasClip ? Math.max(0, indexOfValue(root.selClip.bgRemovalMode)) : 0
                        onActivated: Backend.updateClipProperty(root.selClip.id, "bgRemovalMode", currentValue)
                    }

                    ValueRow {
                        label: "Chroma Similarity"
                        value: root.hasClip ? root.selClip.chromaSimilarity : 0.18
                        from: 0.02; to: 0.5; step: 0.01; defaultValue: 0.18; decimals: 2
                        onEdited: (v) => Backend.updateClipProperty(root.selClip.id, "chromaSimilarity", v)
                    }

                    ValueRow {
                        label: "Chroma Blend"
                        value: root.hasClip ? root.selClip.chromaBlend : 0.08
                        from: 0.0; to: 0.4; step: 0.01; defaultValue: 0.08; decimals: 2
                        onEdited: (v) => Backend.updateClipProperty(root.selClip.id, "chromaBlend", v)
                    }

                    RowLayout {
                        spacing: Design.s3
                        Text { text: "Key Color:"; color: Design.textSecondary; font.pixelSize: Design.tCaption }
                        Repeater {
                            model: [
                                { value: "#00ff00", name: "Green" },
                                { value: "#0000ff", name: "Blue" },
                                { value: "#14161a", name: "Graphite" },
                                { value: "#eceff4", name: "White" }
                            ]
                            delegate: ColorSwatch {
                                id: keySwatchDelegate
                                required property var modelData
                                value: keySwatchDelegate.modelData.value
                                label: keySwatchDelegate.modelData.name + " key colour"
                                selected: root.hasClip && root.selClip.chromaColor === keySwatchDelegate.modelData.value
                                onPicked: Backend.updateClipProperty(root.selClip.id, "chromaColor", keySwatchDelegate.modelData.value)
                            }
                        }
                    }

                    ActionButton {
                        text: "Run Local AI Remove BG (rembg)"
                        Layout.fillWidth: true
                        fontPixelSize: Design.tBody
                        enabled: Backend.capabilities.rembg !== "" && root.selClip.kind === "image" && !Backend.busy
                        toolTipText: Backend.capabilities.rembg === ""
                                     ? "Install rembg (uv tool install rembg[cli]) for local AI cutout; Chroma Key works without it"
                                     : (root.selClip.kind !== "image"
                                        ? "AI cutout works on image clips; Chroma Key removes a colour from video"
                                        : "Remove this image's background locally")
                        onClicked: Backend.applyAiBackgroundRemoval(root.selClip.id)
                    }
                    Text {
                        visible: Backend.busy
                        text: Backend.statusMessage
                        color: Design.textSecondary
                        font.pixelSize: Design.tCaption
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    Text {
                        text: Backend.capabilities.rembg
                              ? "rembg detected locally"
                              : "Chroma Key works built-in; install rembg for AI cutout"
                        color: Backend.capabilities.rembg ? Design.success : Design.textSecondary
                        font.pixelSize: Design.tCaption
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }

                CollapsibleSection {
                    objectName: "sectionCaptionsVoice"
                    title: "Captions & Voice"
                    expanded: false

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Design.s1
                        TextField {
                            id: captionLang
                            Accessible.name: "Caption language"
                            text: "en"
                            Layout.preferredWidth: 52
                            implicitHeight: Design.hSmall
                            color: Design.textPrimary
                            font.pixelSize: Design.tCaption
                            leftPadding: Design.s2
                            rightPadding: Design.s2
                            topPadding: 0
                            bottomPadding: 0
                            topInset: 0
                            bottomInset: 0
                            verticalAlignment: TextInput.AlignVCenter
                            background: Rectangle {
                                color: Design.surfaceSunken
                                radius: Design.rXs
                                border.width: 1
                                border.color: captionLang.activeFocus ? Design.focusRing : Design.borderHairline
                            }
                        }
                        ActionButton {
                            text: "Auto captions"
                            Layout.fillWidth: true
                            enabled: root.selClip.hasAudio === true && Backend.capabilities.whisper !== "" && !Backend.busy
                            toolTipText: Backend.capabilities.whisper !== ""
                                         ? "Transcribe this clip offline with " + Backend.capabilities.whisper
                                         : "Install whisper.cpp or faster-whisper for offline captions"
                            onClicked: Backend.generateAutoCaptions(root.selClip.id, captionLang.text)
                        }
                    }
                    Text {
                        visible: Backend.busy
                        text: Backend.statusMessage
                        color: Design.textSecondary
                        font.pixelSize: Design.tCaption
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Design.s1
                        ActionButton { text: "Import .srt"; Layout.fillWidth: true; onClicked: root.srtImportRequested() }
                        ActionButton { text: "Export .srt"; Layout.fillWidth: true; onClicked: root.srtExportRequested() }
                    }

                    ActionButton {
                        text: Backend.recordingVoiceover ? "Stop recording" : "Record voiceover"
                        Layout.fillWidth: true
                        fillColor: Backend.recordingVoiceover ? Design.danger : Design.surfaceRaised
                        textColor: Backend.recordingVoiceover ? Design.onAccent : Design.textPrimary
                        enabled: Backend.recordingVoiceover || Backend.capabilities.pwRecord
                        toolTipText: Backend.recordingVoiceover || Backend.capabilities.pwRecord
                                     ? "Record a voiceover onto the audio lane"
                                     : "Install pipewire (pw-record) or pulseaudio-utils (parec) to record"
                        onClicked: Backend.toggleVoiceoverRecording()
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Design.s1
                        TextField {
                            id: ttsField
                            Accessible.name: "Text to speak"
                            placeholderText: "Text to speak locally"
                            Layout.fillWidth: true
                            implicitHeight: Design.hSmall
                            color: Design.textPrimary
                            font.pixelSize: Design.tCaption
                            leftPadding: Design.s2
                            rightPadding: Design.s2
                            topPadding: 0
                            bottomPadding: 0
                            topInset: 0
                            bottomInset: 0
                            verticalAlignment: TextInput.AlignVCenter
                            background: Rectangle {
                                color: Design.surfaceSunken
                                radius: Design.rXs
                                border.width: 1
                                border.color: ttsField.activeFocus ? Design.focusRing : Design.borderHairline
                            }
                        }
                        ActionButton {
                            text: "Speak"
                            enabled: ttsField.text.length > 0 && Backend.capabilities.tts !== "" && !Backend.busy
                            toolTipText: Backend.capabilities.tts === ""
                                         ? "Install piper-tts or espeak-ng for offline speech"
                                         : "Generate a voice clip with the local TTS engine"
                            onClicked: Backend.generateLocalTts(ttsField.text)
                        }
                    }
                }
            }
        }
    }
}
