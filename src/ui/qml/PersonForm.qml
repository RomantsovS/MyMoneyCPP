import QtQuick
import QtQuick.Controls.Material
import QtQuick.Layouts

import MyMoney.UI

// The person form (ADR-0023): a new person (a name) or an existing one
// (name, archived). Archiving needs their debts settled; the core says so on
// save. The state lives in the PersonEditor singleton.
Page {
    id: page

    // -1: a new person; otherwise the id of the person to edit. Set by the
    // page that pushes this one.
    property double personId: -1

    title: PersonEditor.isNew ? qsTr("New person") : qsTr("Person")

    Component.onCompleted: {
        if (page.personId < 0) {
            PersonEditor.startNew();
            nameField.forceActiveFocus();
        } else {
            PersonEditor.load(page.personId);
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
                enabled: PersonEditor.valid
                onClicked: {
                    if (PersonEditor.save())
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
            text: PersonEditor.name
            onTextEdited: PersonEditor.name = text
        }

        Switch {
            visible: !PersonEditor.isNew
            text: qsTr("Archived")
            checked: PersonEditor.archived
            onToggled: PersonEditor.archived = checked
        }

        Label {
            visible: PersonEditor.errorText !== ""
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Material.color(Material.Red)
            text: PersonEditor.errorText
        }
    }
}
