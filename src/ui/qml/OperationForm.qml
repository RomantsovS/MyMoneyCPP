// The delegates below use ids of this file: "Bound" ties every inline
// component to the scope it is declared in.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Material
import QtQuick.Layouts

import MyMoney.UI

// The operation form (ADR-0017): an expense, an income, a transfer or a
// refund (ADR-0022); an expense may be shared with people (ADR-0023); any
// operation may have labels (ADR-0024). The amount has the focus when the page opens, the
// account and the date are pre-filled, a recent category is one tap. The
// state lives in the OperationEditor singleton; this page only binds to it.
Page {
    id: page

    // A row "caption · value ›" that opens a picker.
    component PickerRow: ItemDelegate {
        id: row

        required property string caption
        required property string value

        Layout.fillWidth: true

        contentItem: RowLayout {
            Label {
                text: row.caption
                opacity: 0.7
            }
            Label {
                text: row.value
                elide: Label.ElideRight
                horizontalAlignment: Text.AlignRight
                Layout.fillWidth: true
            }
            Label {
                text: "›"
            }
        }
    }

    // -1: a new operation; otherwise the id of the one to edit (ADR-0019).
    // Set by the page that pushes this one.
    property double operationId: -1

    readonly property bool isTransfer: OperationEditor.type === "transfer"

    title: OperationEditor.isEditing ? qsTr("Edit operation") : qsTr("New operation")

    Component.onCompleted: {
        if (page.operationId >= 0) {
            OperationEditor.load(page.operationId);
            return;  // editing: no keyboard until the user taps a field
        }
        OperationEditor.startNew();
        amountField.forceActiveFocus();
        // Opens the keyboard without a tap. Qt.inputMethod is declared as a
        // plain QObject; at run time it is a QInputMethod, which has show().
        // qmllint disable missing-property
        Qt.inputMethod.show();
        // qmllint enable missing-property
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
                enabled: OperationEditor.valid
                onClicked: {
                    if (OperationEditor.save())
                        page.StackView.view.pop();
                    else if (OperationEditor.warningText !== "")
                        confirmBelowZero.ask(false);
                }
            }
        }
    }

    Flickable {
        id: scroller

        anchors.fill: parent
        // While the label field has the focus, room to scroll it (see
        // labelField).
        contentHeight: form.implicitHeight + 32 + (labelField.activeFocus ? scroller.height : 0)
        clip: true

        ColumnLayout {
            id: form

            x: 16
            y: 16
            width: parent.width - 32
            spacing: 8

            TabBar {
                Layout.fillWidth: true
                // An edited operation keeps its type, a refund of an expense
                // too.
                enabled: !OperationEditor.isEditing && !OperationEditor.isLinkedRefund
                currentIndex: ["expense", "income", "transfer", "refund"].indexOf(OperationEditor.type)

                TabButton {
                    text: qsTr("Expense")
                    onClicked: OperationEditor.type = "expense"
                }
                TabButton {
                    text: qsTr("Income")
                    onClicked: OperationEditor.type = "income"
                }
                TabButton {
                    text: qsTr("Transfer")
                    onClicked: OperationEditor.type = "transfer"
                }
                // A refund without a link: cashback, an expense not in the
                // app. A refund of an expense starts from its Refund button.
                TabButton {
                    text: qsTr("Refund")
                    onClicked: OperationEditor.type = "refund"
                }
            }

            // "Refund of 'Train ticket', 5 Nov 2026, 100.00 EUR".
            Label {
                visible: OperationEditor.refundOfText !== ""
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                opacity: 0.7
                text: OperationEditor.refundOfText
            }

            RowLayout {
                Layout.fillWidth: true

                TextField {
                    id: amountField

                    Layout.fillWidth: true
                    placeholderText: qsTr("Amount")
                    font.pixelSize: 24
                    inputMethodHints: Qt.ImhFormattedNumbersOnly
                    // Calculated from the other two fields (ADR-0021).
                    font.italic: OperationEditor.calculatedField === "amount"
                    text: OperationEditor.amountText
                    onTextEdited: OperationEditor.amountText = text
                }
                Label {
                    text: OperationEditor.currencyCode
                }
            }

            // Only between accounts in different currencies (ADR-0006): the
            // amount received and the rate, linked with the amount (ADR-0021).
            RowLayout {
                visible: OperationEditor.needsAmountIn
                Layout.fillWidth: true

                TextField {
                    Layout.fillWidth: true
                    placeholderText: qsTr("Amount received")
                    inputMethodHints: Qt.ImhFormattedNumbersOnly
                    font.italic: OperationEditor.calculatedField === "amountIn"
                    text: OperationEditor.amountInText
                    onTextEdited: OperationEditor.amountInText = text
                }
                Label {
                    text: OperationEditor.toCurrencyCode
                }
            }

            RowLayout {
                visible: OperationEditor.needsAmountIn
                Layout.fillWidth: true

                // "1 EUR =", or "1 USD =" when flipped.
                Label {
                    text: "1 %1 =".arg(OperationEditor.rateInverted ? OperationEditor.toCurrencyCode : OperationEditor.currencyCode)
                }
                TextField {
                    Layout.fillWidth: true
                    placeholderText: qsTr("Rate")
                    inputMethodHints: Qt.ImhFormattedNumbersOnly
                    font.italic: OperationEditor.calculatedField === "rate" || OperationEditor.isMarketRate
                    text: OperationEditor.rateText
                    onTextEdited: OperationEditor.rateText = text
                }
                Label {
                    text: OperationEditor.rateInverted ? OperationEditor.currencyCode : OperationEditor.toCurrencyCode
                }
                // No focus: the keyboard stays open in the field being typed.
                ToolButton {
                    text: "⇄"
                    focusPolicy: Qt.NoFocus
                    onClicked: OperationEditor.flipRate()
                }
            }

            Label {
                visible: OperationEditor.needsAmountIn && OperationEditor.isMarketRate
                Layout.fillWidth: true
                opacity: 0.7
                font.pixelSize: 12
                text: qsTr("Market rate on this date")
            }

            // A refund of an expense has the expense's category.
            PickerRow {
                visible: !page.isTransfer
                enabled: !OperationEditor.isLinkedRefund
                caption: qsTr("Category")
                value: OperationEditor.categoryName !== "" ? OperationEditor.categoryName : qsTr("Choose")
                onClicked: page.StackView.view.push(categoryPicker)
            }

            // The recent categories: the usual case is one tap here.
            Flow {
                visible: !page.isTransfer && !OperationEditor.isLinkedRefund && OperationEditor.recentCategories.length > 0
                Layout.fillWidth: true
                spacing: 8

                Repeater {
                    model: OperationEditor.recentCategories

                    delegate: Button {
                        // A map {categoryId, name} (OperationEditor).
                        required property var modelData

                        text: modelData.name
                        highlighted: modelData.categoryId === OperationEditor.categoryId
                        onClicked: OperationEditor.chooseCategory(modelData.categoryId)
                    }
                }
            }

            PickerRow {
                caption: page.isTransfer ? qsTr("From") : qsTr("Account")
                value: OperationEditor.accountName !== "" ? OperationEditor.accountName : qsTr("Choose")
                onClicked: page.StackView.view.push(accountPicker, {
                    target: "from"
                })
            }

            PickerRow {
                visible: page.isTransfer
                caption: qsTr("To")
                value: OperationEditor.toAccountName !== "" ? OperationEditor.toAccountName : qsTr("Choose")
                onClicked: page.StackView.view.push(accountPicker, {
                    target: "to"
                })
            }

            // A joint expense (ADR-0023): who shares it and how much each
            // of them owes you.
            Repeater {
                model: OperationEditor.canShare ? OperationEditor.shares : []

                delegate: RowLayout {
                    id: shareRow

                    // A map {personId, name, amountText} (OperationEditor).
                    required property var modelData
                    required property int index

                    Layout.fillWidth: true

                    Label {
                        text: shareRow.modelData.name
                        elide: Label.ElideRight
                        Layout.fillWidth: true
                    }
                    TextField {
                        Layout.preferredWidth: 120
                        horizontalAlignment: Text.AlignRight
                        placeholderText: qsTr("Amount")
                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                        text: shareRow.modelData.amountText
                        onTextEdited: OperationEditor.setShareAmount(shareRow.index, text)
                    }
                    ToolButton {
                        // "×", not "✕": Android's font has no dingbats.
                        text: "×"
                        focusPolicy: Qt.NoFocus
                        onClicked: OperationEditor.removeShare(shareRow.index)
                    }
                }
            }

            RowLayout {
                visible: OperationEditor.canShare
                Layout.fillWidth: true

                Button {
                    text: qsTr("Split with…")
                    flat: true
                    enabled: OperationEditor.peopleToShare.length > 0
                    onClicked: sharePicker.open()
                }
                Button {
                    visible: OperationEditor.shares.length > 0
                    text: qsTr("Split equally")
                    flat: true
                    onClicked: OperationEditor.splitEqually()
                }
            }

            Label {
                visible: OperationEditor.canShare && OperationEditor.yourShareText !== ""
                Layout.fillWidth: true
                color: OperationEditor.sharesTooLarge ? Material.color(Material.Red) : Material.foreground
                wrapMode: Text.Wrap
                text: OperationEditor.sharesTooLarge ? qsTr("The shares are more than the amount.") : qsTr("Your share: %1").arg(OperationEditor.yourShareText)
            }

            RowLayout {
                Layout.fillWidth: true

                Button {
                    text: qsTr("Today")
                    highlighted: OperationEditor.isToday
                    onClicked: OperationEditor.setToday()
                }
                Button {
                    text: qsTr("Yesterday")
                    highlighted: OperationEditor.isYesterday
                    onClicked: OperationEditor.setYesterday()
                }
                Button {
                    readonly property bool otherDay: !OperationEditor.isToday && !OperationEditor.isYesterday

                    text: otherDay ? OperationEditor.dateText : qsTr("Other date")
                    highlighted: otherDay
                    onClicked: dateDialog.open()
                }
            }

            TextField {
                Layout.fillWidth: true
                placeholderText: qsTr("Comment")
                text: OperationEditor.comment
                onTextEdited: OperationEditor.comment = text
            }

            // The labels (ADR-0024): chips with ×, then what can be added -
            // the recent labels, or while typing the suggestions - and the
            // field last. Android moves the window only as far as needed to
            // show the field above the keyboard: anything below the field
            // would be hidden while typing.
            Flow {
                visible: OperationEditor.labels.length > 0
                Layout.fillWidth: true
                spacing: 8

                Repeater {
                    model: OperationEditor.labels

                    delegate: Button {
                        // A map {labelId, name, archived} (OperationEditor).
                        required property var modelData
                        required property int index

                        text: modelData.name + "  ×"
                        highlighted: true
                        opacity: modelData.archived ? 0.6 : 1
                        // The label field keeps the focus (and the
                        // keyboard stays open).
                        focusPolicy: Qt.NoFocus
                        onClicked: OperationEditor.removeLabel(index)
                    }
                }
            }

            Flow {
                visible: OperationEditor.labelText.trim() === "" && OperationEditor.recentLabels.length > 0
                Layout.fillWidth: true
                spacing: 8

                Repeater {
                    model: OperationEditor.recentLabels

                    delegate: Button {
                        // A map {labelId, name} (OperationEditor).
                        required property var modelData

                        // Like the recent categories.
                        text: modelData.name
                        focusPolicy: Qt.NoFocus
                        onClicked: OperationEditor.addLabel(modelData.labelId)
                    }
                }
            }

            Repeater {
                model: OperationEditor.labelSuggestions

                delegate: ItemDelegate {
                    // A map {labelId, name}; labelId -1: a new label.
                    required property var modelData

                    Layout.fillWidth: true
                    text: modelData.labelId < 0 ? qsTr("Create \"%1\"").arg(modelData.name) : modelData.name
                    focusPolicy: Qt.NoFocus
                    onClicked: {
                        if (modelData.labelId < 0)
                            OperationEditor.acceptLabelText();
                        else
                            OperationEditor.addLabel(modelData.labelId);
                    }
                }
            }

            Label {
                visible: OperationEditor.labelNote !== ""
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: Material.secondaryTextColor
                text: OperationEditor.labelNote
            }

            TextField {
                id: labelField

                // The field's last y, to scroll by its moves.
                property real shownY: 0

                Layout.fillWidth: true
                placeholderText: qsTr("Add label")
                // Every letter at once, not a word at the end: the
                // suggestions follow the typing.
                inputMethodHints: Qt.ImhNoPredictiveText
                text: OperationEditor.labelText
                onTextEdited: OperationEditor.labelText = text
                onAccepted: OperationEditor.acceptLabelText()
                // Android pans the window once, when the keyboard opens, and
                // does not follow a field that moves: the rows above this one
                // change while typing, and would push it under the keyboard.
                // So the form scrolls by each move, and the field stays put.
                onYChanged: {
                    if (labelField.activeFocus)
                        scroller.contentY += labelField.y - labelField.shownY;
                    labelField.shownY = labelField.y;
                }
                onActiveFocusChanged: {
                    if (!labelField.activeFocus)
                        scroller.returnToBounds();
                }
            }

            Label {
                visible: OperationEditor.errorText !== ""
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: Material.color(Material.Red)
                text: OperationEditor.errorText
            }

            // A stored expense: a new refund of it (ADR-0022), in this form.
            Button {
                visible: OperationEditor.canRefund
                Layout.topMargin: 16
                text: qsTr("Refund")
                onClicked: OperationEditor.startRefund()
            }

            // Only for an existing operation; asks first (ADR-0019).
            Button {
                visible: OperationEditor.isEditing
                Layout.topMargin: OperationEditor.canRefund ? 0 : 16
                flat: true
                Material.foreground: Material.Red
                text: qsTr("Delete operation")
                onClicked: confirmDelete.open()
            }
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
        title: qsTr("Delete this operation?")
        standardButtons: Dialog.Ok | Dialog.Cancel

        onAccepted: {
            if (OperationEditor.deleteOperation())
                page.StackView.view.pop();
            else if (OperationEditor.warningText !== "")
                confirmBelowZero.ask(true);
        }
    }

    // An account would go below zero (ADR-0021), refunds would be more than
    // their expense (ADR-0022): warnings, not errors.
    Dialog {
        id: confirmBelowZero

        // Asked before deleting, not saving.
        property bool deleting: false

        function ask(deleting: bool) {
            confirmBelowZero.deleting = deleting;
            open();
        }

        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(page.width - 32, 400)
        modal: true
        // The Android back rules as for confirmDelete.
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnReleaseOutside
        title: deleting ? qsTr("Delete anyway?") : qsTr("Save anyway?")
        standardButtons: Dialog.Yes | Dialog.No

        Label {
            width: confirmBelowZero.availableWidth
            wrapMode: Text.Wrap
            text: OperationEditor.warningText
        }

        onAccepted: {
            const done = deleting ? OperationEditor.deleteOperation(true) : OperationEditor.save(true);
            if (done)
                page.StackView.view.pop();
        }
    }

    // "Split with…": the active people who do not share the expense yet.
    Dialog {
        id: sharePicker

        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(page.width - 32, 400)
        modal: true
        // The Android back rules as for confirmDelete.
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnReleaseOutside
        title: qsTr("Split with")
        standardButtons: Dialog.Cancel

        ColumnLayout {
            width: sharePicker.availableWidth

            Repeater {
                model: OperationEditor.peopleToShare

                delegate: ItemDelegate {
                    // A map {personId, name} (OperationEditor).
                    required property var modelData

                    Layout.fillWidth: true
                    text: modelData.name
                    onClicked: {
                        OperationEditor.addShare(modelData.personId);
                        sharePicker.close();
                    }
                }
            }
        }
    }

    DateDialog {
        id: dateDialog

        year: OperationEditor.year
        month: OperationEditor.month
        day: OperationEditor.day
        onPicked: (year, month, day) => OperationEditor.setDate(year, month, day)
    }

    Component {
        id: categoryPicker

        CategoryPicker {}
    }

    Component {
        id: accountPicker

        AccountPicker {}
    }
}
