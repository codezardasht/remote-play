import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import QtQuick.Controls.Material

import org.streetpea.chiaking

import "controls" as C

DialogView {
    // -1 adds a console; otherwise the console list index of the manually added console to change
    property int editIndex: -1
    property string initialAddress: ""
    property string initialMac: ""

    title: editIndex >= 0 ? qsTr("Edit Manual Console") : qsTr("Add Manual Console")
    buttonText: editIndex >= 0 ? qsTr("Save") : qsTr("Add")
    buttonEnabled: hostField.text.trim() && (consoleCombo.model[consoleCombo.currentIndex].index != -1)
    onAccepted: {
        if (editIndex >= 0)
            Chiaki.editManualHost(editIndex, consoleCombo.model[consoleCombo.currentIndex].index, hostField.text.trim());
        else
            Chiaki.addManualHost(consoleCombo.model[consoleCombo.currentIndex].index, hostField.text.trim());
        close();
    }

    Component.onCompleted: {
        if (editIndex < 0)
            return;
        hostField.text = initialAddress;
        // Preselect the registered console this one belongs to (or "Register on first Connection")
        const hosts = Chiaki.settings.registeredHosts;
        let pick = consoleCombo.model.length - 1;
        for (let i = 0; i < consoleCombo.model.length; ++i) {
            const r = consoleCombo.model[i].index;
            if (r >= 0 && r < hosts.length && initialMac && hosts[r].mac.replace(/:/g, "").toLowerCase() === initialMac.replace(/:/g, "").toLowerCase())
                pick = i;
        }
        consoleCombo.currentIndex = pick;
    }

    Item {
        GridLayout {
            anchors {
                top: parent.top
                horizontalCenter: parent.horizontalCenter
                topMargin: 20
            }
            columns: 2
            rowSpacing: 20
            columnSpacing: 20

            Label {
                Layout.alignment: Qt.AlignRight
                text: qsTr("Host:")
            }

            C.TextField {
                id: hostField
                echoMode: Chiaki.settings.streamerMode ? TextInput.Password : TextInput.Normal
                Layout.preferredWidth: 400
                firstInFocusChain: true
            }

            Label {
                Layout.alignment: Qt.AlignRight
                text: qsTr("Registered Consoles:")
            }

            C.ComboBox {
                id: consoleCombo
                Layout.preferredWidth: 400
                lastInFocusChain: true
                textRole: "name"
                model: {
                    let m = [];
                    if(Chiaki.settings.registeredHosts.length > 0)
                    {
                        m.push({
                            name: qsTr("Select an Option"),
                            index: -1,
                        });
                    }
                    let i = 0;
                    for (; i < Chiaki.settings.registeredHosts.length; ++i) {
                        let host = Chiaki.settings.registeredHosts[i];
                        m.push({
                            name: "%1 (%2)".arg(Chiaki.settings.streamerMode ? "hidden" : host.mac).arg(host.name),
                            index: i,
                        });
                    }
                    m.push({
                        name: qsTr("Register on first Connection"),
                        index: i,
                    });
                    return m;
                }
            }
        }
    }
}
