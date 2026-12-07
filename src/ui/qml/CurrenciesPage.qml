// The delegate below uses ids of this file (page, currencyPage): "Bound" ties
// every inline component to the scope it is declared in.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Material
import QtQuick.Layouts

import MyMoney.UI

// The Currencies page (ADR-0020): every currency with its latest rate as
// published, its date and origin, and the currency's rate source; a rate older
// than a week is marked. Update downloads the rates now; + adds a currency;
// a tap opens the currency's page.
Page {
    id: page

    title: qsTr("Currencies")

    Component.onCompleted: RateDownloader.refreshStatus()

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
                text: qsTr("Update")
                enabled: !RateDownloader.busy
                onClicked: RateDownloader.update()
            }
            ToolButton {
                text: "+"
                font.pixelSize: 24
                onClicked: page.StackView.view.push(currencyForm)
            }
        }
    }

    ListView {
        id: list

        anchors.fill: parent
        clip: true
        model: CurrencyRatesModel

        delegate: ItemDelegate {
            id: row

            // Filled from the model's roles (CurrencyRatesModel::roleNames).
            required property string code
            required property bool root
            required property string rateText
            required property string rateInfo
            required property bool old
            required property string source

            width: ListView.view.width

            contentItem: ColumnLayout {
                spacing: 2

                RowLayout {
                    Label {
                        text: row.code
                        font.bold: true
                        Layout.preferredWidth: 56
                    }
                    Label {
                        text: row.root ? qsTr("Root of all rates") : row.rateText !== "" ? row.rateText : qsTr("No rate")
                        elide: Label.ElideRight
                        Layout.fillWidth: true
                    }
                }
                Label {
                    visible: !row.root
                    Layout.leftMargin: 62
                    Layout.fillWidth: true
                    elide: Label.ElideRight
                    font.pixelSize: 12
                    color: row.old ? Material.color(Material.Orange) : Material.secondaryTextColor
                    text: {
                        const source = qsTr("source: %1").arg(row.source);
                        if (row.rateInfo === "")
                            return source;
                        const info = row.old ? qsTr("%1, old").arg(row.rateInfo) : row.rateInfo;
                        return info + " · " + source;
                    }
                }
            }

            onClicked: page.StackView.view.push(currencyPage, {
                code: row.code
            })
        }
    }

    Label {
        anchors.centerIn: parent
        width: parent.width - 32
        visible: CurrencyRatesModel.errorText !== ""
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        color: Material.color(Material.Red)
        text: CurrencyRatesModel.errorText
    }

    // What the last download did and when each feed last worked.
    footer: Pane {
        ColumnLayout {
            anchors.fill: parent

            RowLayout {
                Layout.fillWidth: true

                BusyIndicator {
                    running: RateDownloader.busy
                    visible: running
                    implicitWidth: 32
                    implicitHeight: 32
                }
                Label {
                    visible: text !== ""
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: RateDownloader.busy ? qsTr("Downloading rates…") : RateDownloader.resultText
                }
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.pixelSize: 12
                color: Material.secondaryTextColor
                text: RateDownloader.statusText
            }
        }
    }

    Component {
        id: currencyForm

        CurrencyForm {}
    }

    Component {
        id: currencyPage

        CurrencyPage {}
    }
}
