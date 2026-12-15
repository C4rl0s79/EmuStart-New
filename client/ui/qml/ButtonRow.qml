import QtQuick

// Rząd przycisków klienta i panelu: przy braku miejsca przyciski schodzą do następnej linii, nigdy nie są ucinane
// ani nie wychodzą za okno. Jedyny kontener rzędu przycisków — nie używać do tego `Row`.
Flow {
    width: parent ? parent.width : 0
    spacing: 10
}
