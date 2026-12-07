import QtQuick
import QtQuick.Controls.Material
import QtQuick.Layouts

import MyMoney.UI

// A currency's page (ADR-0020): where its rates come from, a manual rate for
// today ("1 USDT = 0.9995 USD") and its recent rates. The state lives in the
// RateEditor singleton.
Page {
    id: page

    // Set by the page that pushes this one.
    required property string code

    title: page.code

    Component.onCompleted: RateEditor.open(page.code)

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
        }
    }

    ColumnLayout {
        id: form

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 16
        spacing: 12

        Label {
            visible: RateEditor.root
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: qsTr("%1 is the root of all exchange rates: every other rate leads to it, so it has none itself.").arg(page.code)
        }

        RowLayout {
            visible: !RateEditor.root
            Layout.fillWidth: true

            Label {
                text: qsTr("Rates from")
                Layout.fillWidth: true
            }
            ComboBox {
                id: sourceBox

                model: RateEditor.rateSourceNames
                currentIndex: RateEditor.rateSource
                onActivated: index => {
                    RateEditor.rateSource = index;
                    // A refused change keeps the old source.
                    sourceBox.currentIndex = RateEditor.rateSource;
                }
            }
        }

        Label {
            visible: !RateEditor.root
            text: qsTr("A rate for today")
            font.bold: true
        }

        RowLayout {
            visible: !RateEditor.root
            Layout.fillWidth: true

            TextField {
                Layout.preferredWidth: 64
                inputMethodHints: Qt.ImhDigitsOnly
                text: RateEditor.units
                onTextEdited: RateEditor.units = text
            }
            Label {
                text: qsTr("%1 =").arg(page.code)
            }
            TextField {
                Layout.fillWidth: true
                placeholderText: qsTr("Rate")
                inputMethodHints: Qt.ImhFormattedNumbersOnly
                text: RateEditor.value
                onTextEdited: RateEditor.value = text
            }
            ComboBox {
                id: quoteBox

                Layout.preferredWidth: 104
                model: RateEditor.quoteChoices
                currentIndex: RateEditor.quoteChoices.indexOf(RateEditor.quote)
                onActivated: RateEditor.quote = quoteBox.currentText
            }
        }

        Button {
            visible: !RateEditor.root
            Layout.alignment: Qt.AlignRight
            text: qsTr("Add rate")
            enabled: RateEditor.valid
            onClicked: RateEditor.addRate()
        }

        Label {
            visible: RateEditor.errorText !== ""
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Material.color(Material.Red)
            text: RateEditor.errorText
        }

        Label {
            visible: RateEditor.history.length > 0
            text: qsTr("Recent rates")
            font.bold: true
        }
    }

    ListView {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: form.bottom
        anchors.bottom: parent.bottom
        anchors.topMargin: 4
        clip: true
        model: RateEditor.history

        delegate: RowLayout {
            id: rate

            // {dateText, rateText, originText} (RateEditor::history).
            required property var modelData

            width: ListView.view.width
            height: 40

            Label {
                text: rate.modelData.dateText
                Layout.leftMargin: 16
                Layout.preferredWidth: 104
            }
            Label {
                text: rate.modelData.rateText
                elide: Label.ElideRight
                Layout.fillWidth: true
            }
            Label {
                text: rate.modelData.originText
                color: Material.secondaryTextColor
                Layout.rightMargin: 16
            }
        }
    }
}
