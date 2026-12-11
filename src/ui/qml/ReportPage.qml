// The delegates below use ids of this file: "Bound" ties every inline
// component to the scope it is declared in.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Material
import QtQuick.Layouts

import MyMoney.UI

// The Report tab (ADR-0025): income and expenses by category for a month, a
// year or a custom range, one currency at a time. In month mode a tap on a
// category or group opens its operations in the journal.
Page {
    id: page

    // A category or group was tapped (month mode): show its operations.
    signal categoryChosen(double categoryId)

    title: qsTr("Report")

    Component.onCompleted: ReportModel.reload()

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
                text: qsTr("Filter")
                onClicked: filterDialog.open()
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // The period; hidden while a custom range is set (its chip below).
        RowLayout {
            visible: !ReportModel.rangeSet
            Layout.fillWidth: true

            ToolButton {
                text: "‹"
                font.pixelSize: 24
                onClicked: ReportModel.previous()
            }
            Label {
                text: ReportModel.periodTitle
                font.bold: true
                horizontalAlignment: Text.AlignHCenter
                Layout.fillWidth: true
            }
            ToolButton {
                text: "›"
                font.pixelSize: 24
                onClicked: ReportModel.next()
            }
        }

        // Month or year on the left, the currency on the right (only when
        // the period has more than one).
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            spacing: 8

            Button {
                visible: !ReportModel.rangeSet
                text: qsTr("Month")
                highlighted: !ReportModel.yearMode
                onClicked: ReportModel.yearMode = false
            }
            Button {
                visible: !ReportModel.rangeSet
                text: qsTr("Year")
                highlighted: ReportModel.yearMode
                onClicked: ReportModel.yearMode = true
            }
            Item {
                Layout.fillWidth: true
            }
            Repeater {
                model: ReportModel.currencies.length > 1 ? ReportModel.currencies : []

                Button {
                    required property string modelData

                    text: modelData
                    highlighted: modelData === ReportModel.currency
                    onClicked: ReportModel.currency = modelData
                }
            }
        }

        // The active filters; a tap removes one.
        Flow {
            visible: ReportModel.rangeSet || ReportModel.accountId >= 0 || ReportModel.categoryId >= 0 || ReportModel.labelId >= 0
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            spacing: 8

            Button {
                visible: ReportModel.rangeSet
                text: ReportModel.periodTitle + "  ×"
                onClicked: ReportModel.clearRange()
            }
            Button {
                visible: ReportModel.accountId >= 0
                text: ReportModel.accountName + "  ×"
                onClicked: ReportModel.accountId = -1
            }
            Button {
                visible: ReportModel.categoryId >= 0
                text: ReportModel.categoryName + "  ×"
                onClicked: ReportModel.categoryId = -1
            }
            Button {
                visible: ReportModel.labelId >= 0
                text: ReportModel.labelName + "  ×"
                onClicked: ReportModel.labelId = -1
            }
        }

        ListView {
            id: list

            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: ReportModel

            delegate: ItemDelegate {
                id: row

                // Filled from the model's roles (ReportModel).
                required property string section
                required property int depth
                required property bool isGroup
                required property double categoryId
                required property string name
                required property string amountText

                readonly property bool header: row.depth === 0

                width: ListView.view.width
                // Only categories and groups of a month open the journal.
                enabled: !row.header && ReportModel.canOpenJournal
                topPadding: row.header ? 16 : 8
                bottomPadding: 8
                leftPadding: 16 + (row.depth === 2 ? 24 : 0)

                // Explicit colours: a disabled delegate would grey them.
                contentItem: RowLayout {
                    Label {
                        text: row.name
                        font.bold: row.header || row.isGroup
                        color: row.header ? Material.accent : Material.foreground
                        elide: Label.ElideRight
                        Layout.fillWidth: true
                    }
                    Label {
                        text: row.amountText
                        font.bold: row.header || row.isGroup
                        color: row.header ? Material.accent : Material.foreground
                    }
                }

                onClicked: page.categoryChosen(row.categoryId)
            }

            footer: ItemDelegate {
                width: ListView.view.width
                height: visible ? implicitHeight : 0
                visible: list.count > 0
                enabled: false
                topPadding: 16
                leftPadding: 16

                contentItem: RowLayout {
                    Label {
                        text: qsTr("Net")
                        font.bold: true
                        color: Material.foreground
                        Layout.fillWidth: true
                    }
                    Label {
                        text: ReportModel.netText
                        font.bold: true
                        color: ReportModel.netSign > 0 ? Material.color(Material.Green) : ReportModel.netSign < 0 ? Material.color(Material.Red) : Material.foreground
                    }
                }
            }
        }
    }

    Label {
        anchors.centerIn: parent
        width: parent.width - 32
        visible: list.count === 0
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        text: ReportModel.errorText !== "" ? ReportModel.errorText : qsTr("No income or expenses in this period.")
    }

    ReportFilter {
        id: filterDialog
    }
}
