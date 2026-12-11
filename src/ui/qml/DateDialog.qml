// The delegate below uses ids of this file: "Bound" ties every inline
// component to the scope it is declared in.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Material
import QtQuick.Layouts

// A calendar: the operation form's "Other date" (ADR-0017) and the report's
// range (ADR-0025). Dates go in and out as numbers - never as a JavaScript
// Date, which is a time in a time zone.
Dialog {
    id: dialog

    // The date shown as chosen (month 1..12); the calendar opens at it.
    property int year
    property int month
    property int day

    // The month on screen, as MonthGrid counts it: month 0..11.
    property int shownYear: dialog.year
    property int shownMonth: dialog.month - 1

    // A day was tapped (month 1..12); the dialog closes itself.
    signal picked(int year, int month, int day)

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
    title: qsTr("Date")
    standardButtons: Dialog.Cancel

    // Always start at the month of the chosen date.
    onAboutToShow: {
        shownYear = dialog.year;
        shownMonth = dialog.month - 1;
    }

    ColumnLayout {
        anchors.fill: parent

        RowLayout {
            Layout.fillWidth: true

            ToolButton {
                text: "‹"
                onClicked: {
                    if (dialog.shownMonth === 0) {
                        dialog.shownMonth = 11;
                        dialog.shownYear -= 1;
                    } else {
                        dialog.shownMonth -= 1;
                    }
                }
            }
            Label {
                text: grid.title
                horizontalAlignment: Text.AlignHCenter
                Layout.fillWidth: true
            }
            ToolButton {
                text: "›"
                onClicked: {
                    if (dialog.shownMonth === 11) {
                        dialog.shownMonth = 0;
                        dialog.shownYear += 1;
                    } else {
                        dialog.shownMonth += 1;
                    }
                }
            }
        }

        DayOfWeekRow {
            locale: grid.locale
            Layout.fillWidth: true
        }

        MonthGrid {
            id: grid

            month: dialog.shownMonth
            year: dialog.shownYear
            locale: Qt.locale()
            Layout.fillWidth: true

            delegate: Label {
                id: cell

                // Filled from MonthGrid's model (month 0..11).
                required property int day
                required property int month
                required property int year
                required property bool today

                readonly property bool chosen: cell.year === dialog.year && cell.month + 1 === dialog.month && cell.day === dialog.day

                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                opacity: cell.month === grid.month ? 1 : 0.4
                font.bold: cell.today || cell.chosen
                color: cell.chosen ? Material.accent : Material.foreground
                text: cell.day

                TapHandler {
                    onTapped: {
                        dialog.picked(cell.year, cell.month + 1, cell.day);
                        dialog.close();
                    }
                }
            }
        }
    }
}
