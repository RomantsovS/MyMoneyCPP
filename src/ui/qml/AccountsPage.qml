// The delegate below uses ids of this file (page, accountForm): "Bound" ties
// every inline component to the scope it is declared in.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Material
import QtQuick.Layouts

import MyMoney.UI

// The Accounts tab (ADR-0016): every account with its balance and the totals
// per currency below, then all of them in the display currency (ADR-0020) -
// a tap on that line chooses the currency. Tap an account to edit it, + to
// enter an operation; new accounts, categories, currencies and labels are
// reached from the menu.
Page {
    id: page

    // A tap on a label of the Labels page; Main.qml shows the journal
    // filtered by it.
    signal labelChosen(labelId: double)

    title: qsTr("Accounts")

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

                    // A back gesture's first touch must not close the menu
                    // (see JournalFilter.qml); back itself closes it.
                    closePolicy: Popup.CloseOnEscape | Popup.CloseOnReleaseOutside
                    y: menuButton.height

                    MenuItem {
                        text: qsTr("New account")
                        onTriggered: page.StackView.view.push(accountForm, {
                            accountId: -1
                        })
                    }
                    MenuItem {
                        text: qsTr("Categories")
                        onTriggered: page.StackView.view.push(categoriesPage)
                    }
                    MenuItem {
                        text: qsTr("Currencies")
                        onTriggered: page.StackView.view.push(currenciesPage)
                    }
                    MenuItem {
                        text: qsTr("Labels")
                        onTriggered: page.StackView.view.push(labelsPage)
                    }
                    MenuItem {
                        text: qsTr("Show archived")
                        checkable: true
                        checked: AccountListModel.showArchived
                        onToggled: AccountListModel.showArchived = checked
                    }
                }
            }
        }
    }

    ListView {
        id: list

        anchors.fill: parent
        clip: true
        model: AccountListModel

        delegate: ItemDelegate {
            id: row

            // Filled from the model's roles (AccountListModel::roleNames).
            required property double accountId
            required property string name
            required property string balanceText
            required property bool archived

            width: ListView.view.width
            opacity: row.archived ? 0.5 : 1

            contentItem: RowLayout {
                Label {
                    text: row.name
                    elide: Label.ElideRight
                    Layout.fillWidth: true
                }
                Label {
                    text: row.balanceText
                }
            }

            onClicked: page.StackView.view.push(accountForm, {
                accountId: row.accountId
            })
        }
    }

    Label {
        anchors.centerIn: parent
        width: parent.width - 32
        visible: list.count === 0 && AccountListModel.errorText === ""
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        text: qsTr("No accounts yet. Tap + to add one.")
    }

    Label {
        anchors.centerIn: parent
        width: parent.width - 32
        visible: AccountListModel.errorText !== ""
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        color: Material.color(Material.Red)
        text: AccountListModel.errorText
    }

    RoundButton {
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 16
        width: 56
        height: 56
        highlighted: true
        font.pixelSize: 24
        text: "+"
        // The most frequent action: a new operation (ADR-0017).
        onClicked: page.StackView.view.push(operationForm)
    }

    // One line per currency, then the converted total if some account is in
    // another currency than the display currency; hidden while there are no
    // accounts.
    footer: Pane {
        visible: AccountListModel.totals.length > 0

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            Repeater {
                model: AccountListModel.totals

                delegate: Label {
                    required property string modelData

                    Layout.alignment: Qt.AlignRight
                    font.bold: true
                    text: qsTr("Total %1").arg(modelData)
                }
            }

            ItemDelegate {
                visible: AccountListModel.convertedTotal !== ""
                Layout.alignment: Qt.AlignRight
                // The pages keep the focus, where the back key is handled.
                focusPolicy: Qt.NoFocus
                font.bold: true
                text: qsTr("≈ Total %1").arg(AccountListModel.convertedTotal)
                onClicked: displayDialog.open()
            }

            Label {
                visible: AccountListModel.convertedNote !== ""
                Layout.alignment: Qt.AlignRight
                Layout.maximumWidth: page.width - 32
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignRight
                font.pixelSize: 12
                color: Material.secondaryTextColor
                text: AccountListModel.convertedNote
            }
        }
    }

    // Chooses the display currency; stored in the database (ADR-0020).
    Dialog {
        id: displayDialog

        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(parent.width - 32, 320)
        modal: true
        title: qsTr("Total in")
        // See JournalFilter.qml: back closes the dialog, and a back gesture's
        // first touch must not.
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnReleaseOutside

        contentItem: ListView {
            implicitHeight: Math.min(contentHeight, page.height / 2)
            clip: true
            model: CurrencyListModel

            delegate: ItemDelegate {
                id: choice

                required property string code

                width: ListView.view.width
                text: choice.code
                highlighted: choice.code === AccountListModel.displayCurrency
                onClicked: {
                    AccountListModel.setDisplayCurrency(choice.code);
                    displayDialog.close();
                }
            }
        }
    }

    Component {
        id: accountForm

        AccountForm {}
    }

    Component {
        id: operationForm

        OperationForm {}
    }

    Component {
        id: categoriesPage

        CategoriesPage {}
    }

    Component {
        id: currenciesPage

        CurrenciesPage {}
    }

    Component {
        id: labelsPage

        LabelsPage {
            onLabelChosen: labelId => page.labelChosen(labelId)
        }
    }
}
