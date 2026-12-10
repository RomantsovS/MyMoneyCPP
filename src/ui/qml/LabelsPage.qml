// The delegate below uses ids of this file (page, labelForm): "Bound" ties
// every inline component to the scope it is declared in.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Material
import QtQuick.Layouts

import MyMoney.UI

// The Labels page (ADR-0024), from the Accounts page's menu: each label with
// its number of operations. Tap a label for its operations in the journal,
// Edit to rename, archive or delete it; new labels are added from the menu.
Page {
    id: page

    // A tap on a label; Main.qml shows the journal filtered by it.
    signal labelChosen(labelId: double)

    title: qsTr("Labels")

    Component.onCompleted: LabelsModel.reload()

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
                id: menuButton

                text: "⋮"
                onClicked: menu.open()

                Menu {
                    id: menu

                    // See AccountsPage.qml.
                    closePolicy: Popup.CloseOnEscape | Popup.CloseOnReleaseOutside
                    y: menuButton.height

                    MenuItem {
                        text: qsTr("New label")
                        onTriggered: page.StackView.view.push(labelForm, {
                            labelId: -1
                        })
                    }
                    MenuItem {
                        text: qsTr("Show archived")
                        checkable: true
                        checked: LabelsModel.showArchived
                        onToggled: LabelsModel.showArchived = checked
                    }
                }
            }
        }
    }

    ListView {
        id: list

        anchors.fill: parent
        clip: true
        model: LabelsModel

        delegate: ItemDelegate {
            id: row

            // Filled from the model's roles (LabelsModel::roleNames).
            required property double labelId
            required property string name
            required property string countText
            required property bool archived

            width: ListView.view.width
            opacity: row.archived ? 0.5 : 1

            contentItem: RowLayout {
                ColumnLayout {
                    spacing: 2
                    Layout.fillWidth: true

                    Label {
                        text: row.name
                        elide: Label.ElideRight
                        Layout.fillWidth: true
                    }
                    Label {
                        text: row.countText
                        color: Material.secondaryTextColor
                        elide: Label.ElideRight
                        Layout.fillWidth: true
                    }
                }
                // A word, not "✎": Android's font has no dingbats.
                ToolButton {
                    text: qsTr("Edit")
                    // The pages keep the focus, where the back key is handled.
                    focusPolicy: Qt.NoFocus
                    onClicked: page.StackView.view.push(labelForm, {
                        labelId: row.labelId
                    })
                }
            }

            onClicked: page.labelChosen(row.labelId)
        }
    }

    Label {
        anchors.centerIn: parent
        width: parent.width - 32
        visible: list.count === 0
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        color: LabelsModel.errorText !== "" ? Material.color(Material.Red) : Material.foreground
        text: LabelsModel.errorText !== "" ? LabelsModel.errorText : qsTr("No labels yet. Add one from the ⋮ menu or in an operation.")
    }

    Component {
        id: labelForm

        LabelForm {}
    }
}
