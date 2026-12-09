// The delegate below uses ids of this file (page, personForm): "Bound" ties
// every inline component to the scope it is declared in.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Material
import QtQuick.Layouts

import MyMoney.UI

// The People tab (ADR-0023): each person with what they owe you or you owe
// them, per currency, and both totals in the display currency below. Tap a
// person for their operations in the journal, Edit to rename or archive them;
// new people are added from the menu.
Page {
    id: page

    // A tap on a person; Main.qml shows the journal filtered to them.
    signal personChosen(personId: double)

    title: qsTr("People")

    Component.onCompleted: PeopleModel.reload()

    header: ToolBar {
        RowLayout {
            anchors.fill: parent

            Label {
                text: page.title
                font.pixelSize: 20
                elide: Label.ElideRight
                Layout.leftMargin: 16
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
                        text: qsTr("New person")
                        onTriggered: page.StackView.view.push(personForm, {
                            personId: -1
                        })
                    }
                    MenuItem {
                        text: qsTr("Show archived")
                        checkable: true
                        checked: PeopleModel.showArchived
                        onToggled: PeopleModel.showArchived = checked
                    }
                }
            }
        }
    }

    ListView {
        id: list

        anchors.fill: parent
        clip: true
        model: PeopleModel

        delegate: ItemDelegate {
            id: row

            // Filled from the model's roles (PeopleModel::roleNames).
            required property double personId
            required property string name
            required property list<string> debts
            required property bool archived
            required property bool owesYou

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
                        visible: text !== ""
                        text: row.debts.join(", ")
                        color: row.owesYou ? Material.color(Material.Green) : Material.secondaryTextColor
                        elide: Label.ElideRight
                        Layout.fillWidth: true
                    }
                }
                // A word, not "✎": Android's font has no dingbats.
                ToolButton {
                    text: qsTr("Edit")
                    // The pages keep the focus, where the back key is handled.
                    focusPolicy: Qt.NoFocus
                    onClicked: page.StackView.view.push(personForm, {
                        personId: row.personId
                    })
                }
            }

            onClicked: page.personChosen(row.personId)
        }
    }

    Label {
        anchors.centerIn: parent
        width: parent.width - 32
        visible: list.count === 0
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        color: PeopleModel.errorText !== "" ? Material.color(Material.Red) : Material.foreground
        text: PeopleModel.errorText !== "" ? PeopleModel.errorText : qsTr("No people yet. Add one from the ⋮ menu.")
    }

    // What you are owed and what you owe, in the display currency.
    footer: Pane {
        visible: PeopleModel.owedToYou !== "" || PeopleModel.youOwe !== ""

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            Label {
                visible: PeopleModel.owedToYou !== ""
                Layout.alignment: Qt.AlignRight
                font.bold: true
                text: qsTr("Owed to you: %1").arg(PeopleModel.owedToYou)
            }
            Label {
                visible: PeopleModel.youOwe !== ""
                Layout.alignment: Qt.AlignRight
                font.bold: true
                text: qsTr("You owe: %1").arg(PeopleModel.youOwe)
            }
            Label {
                visible: PeopleModel.totalsNote !== ""
                Layout.alignment: Qt.AlignRight
                font.pixelSize: 12
                color: Material.secondaryTextColor
                text: PeopleModel.totalsNote
            }
        }
    }

    Component {
        id: personForm

        PersonForm {}
    }
}
