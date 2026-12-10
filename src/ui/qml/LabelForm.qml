import QtQuick
import QtQuick.Controls.Material
import QtQuick.Layouts

import MyMoney.UI

// The label form (ADR-0024): a new label (a name) or an existing one (name,
// archived); a label that no operation has can be deleted. The state lives in
// the LabelEditor singleton.
Page {
    id: page

    // -1: a new label; otherwise the id of the label to edit. Set by the page
    // that pushes this one.
    property double labelId: -1

    title: LabelEditor.isNew ? qsTr("New label") : qsTr("Label")

    Component.onCompleted: {
        if (page.labelId < 0) {
            LabelEditor.startNew();
            nameField.forceActiveFocus();
        } else {
            LabelEditor.load(page.labelId);
        }
    }

    header: ToolBar {
        RowLayout {
            anchors.fill: parent

            ToolButton {
                text: "‹"
                font.pixelSize: 24
                onClicked: page.StackView.view.pop()
            }
            Label {
                text: page.title
                font.pixelSize: 20
                elide: Label.ElideRight
                Layout.fillWidth: true
            }
            ToolButton {
                text: qsTr("Save")
                enabled: LabelEditor.valid
                onClicked: {
                    if (LabelEditor.save())
                        page.StackView.view.pop();
                }
            }
        }
    }

    ColumnLayout {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 16
        spacing: 12

        TextField {
            id: nameField

            Layout.fillWidth: true
            placeholderText: qsTr("Name")
            text: LabelEditor.name
            onTextEdited: LabelEditor.name = text
        }

        Label {
            visible: LabelEditor.countText !== ""
            color: Material.secondaryTextColor
            text: LabelEditor.countText
        }

        // An archived label stays on its operations; new ones cannot get it.
        Switch {
            visible: !LabelEditor.isNew
            text: qsTr("Archived")
            checked: LabelEditor.archived
            onToggled: LabelEditor.archived = checked
        }

        Label {
            visible: LabelEditor.errorText !== ""
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Material.color(Material.Red)
            text: LabelEditor.errorText
        }

        // Only while no operation has the label; asks first.
        Button {
            visible: LabelEditor.canDelete
            Layout.topMargin: 16
            flat: true
            Material.foreground: Material.Red
            text: qsTr("Delete label")
            onClicked: confirmDelete.open()
        }
    }

    Dialog {
        id: confirmDelete

        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        // With the focus, Back closes the dialog instead of leaving the form;
        // "release" outside, so a back gesture's first touch does not close
        // it (see JournalFilter.qml).
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnReleaseOutside
        title: qsTr("Delete this label?")
        standardButtons: Dialog.Ok | Dialog.Cancel

        onAccepted: {
            if (LabelEditor.deleteLabel())
                page.StackView.view.pop();
        }
    }
}
