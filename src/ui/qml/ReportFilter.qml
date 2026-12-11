import QtQuick
import QtQuick.Controls.Material
import QtQuick.Layouts

import MyMoney.UI

// The report's filters (ADR-0025): an own account, a category or group, a
// label and a custom range of days. Each change applies at once.
Dialog {
    id: dialog

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent.width - 32, 400)
    // With the focus, Back closes the dialog (Popup.CloseOnEscape) instead
    // of reaching the page below it. "Release" outside, not "press": the back
    // gesture starts with a touch at the screen edge that Android then takes
    // back - on press it would close the dialog, and the back key would then
    // act on the page as well.
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnReleaseOutside
    modal: true
    title: qsTr("Filter")
    standardButtons: Dialog.Close

    ColumnLayout {
        anchors.fill: parent
        spacing: 8

        Label {
            text: qsTr("Account")
        }
        ComboBox {
            Layout.fillWidth: true
            model: ReportModel.accountChoices
            textRole: "name"
            valueRole: "id"
            currentIndex: indexOfValue(ReportModel.accountId)
            onActivated: ReportModel.accountId = currentValue
        }

        Label {
            text: qsTr("Category or group")
        }
        ComboBox {
            Layout.fillWidth: true
            model: ReportModel.categoryChoices
            textRole: "name"
            valueRole: "id"
            currentIndex: indexOfValue(ReportModel.categoryId)
            onActivated: ReportModel.categoryId = currentValue
        }

        Label {
            text: qsTr("Label")
        }
        ComboBox {
            Layout.fillWidth: true
            model: ReportModel.labelChoices
            textRole: "name"
            valueRole: "id"
            currentIndex: indexOfValue(ReportModel.labelId)
            onActivated: ReportModel.labelId = currentValue
        }

        // Without a range: the period on screen, as a start for one.
        Label {
            text: qsTr("Days")
        }
        RowLayout {
            Layout.fillWidth: true

            Button {
                Layout.fillWidth: true
                text: ReportModel.fromText
                highlighted: ReportModel.rangeSet
                onClicked: fromDialog.open()
            }
            Label {
                text: "–"
            }
            Button {
                Layout.fillWidth: true
                text: ReportModel.toText
                highlighted: ReportModel.rangeSet
                onClicked: toDialog.open()
            }
        }
        Button {
            visible: ReportModel.rangeSet
            flat: true
            text: qsTr("Clear the range")
            onClicked: ReportModel.clearRange()
        }
    }

    DateDialog {
        id: fromDialog

        year: ReportModel.fromParts[0]
        month: ReportModel.fromParts[1]
        day: ReportModel.fromParts[2]
        onPicked: (year, month, day) => ReportModel.setRangeFrom(year, month, day)
    }

    DateDialog {
        id: toDialog

        year: ReportModel.toParts[0]
        month: ReportModel.toParts[1]
        day: ReportModel.toParts[2]
        onPicked: (year, month, day) => ReportModel.setRangeTo(year, month, day)
    }
}
