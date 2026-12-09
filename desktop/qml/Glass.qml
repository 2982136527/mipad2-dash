import QtQuick
import QtQuick.Effects

Item {
    id: glass
    property real radius: 22
    property color tint: "#88f4f8ff"
    property color tintBottom: tint
    property color borderColor: "#c8ffffff"
    property real borderWidth: 1
    property bool shadow: true
    property real shadowOpacity: 0.16
    property real shadowOffset: 6
    property bool specularTop: true

    Rectangle {
        id: surface
        anchors.fill: parent
        radius: glass.radius
        gradient: Gradient {
            GradientStop { position: 0.0; color: glass.tint }
            GradientStop { position: 1.0; color: glass.tintBottom }
        }
        border.color: glass.borderColor
        border.width: glass.borderWidth

        layer.enabled: glass.shadow
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowColor: "#261b3458"
            shadowOpacity: glass.shadowOpacity
            shadowBlur: 0.48
            shadowVerticalOffset: glass.shadowOffset
            blurMax: 20
        }
    }

    // Crisp luminous top edge specular reflection
    Rectangle {
        visible: glass.specularTop && glass.width > glass.radius * 2 + 4
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.leftMargin: Math.max(8, glass.radius * 0.72)
        anchors.rightMargin: Math.max(8, glass.radius * 0.72)
        anchors.topMargin: 1
        height: 1
        color: "#c8ffffff"
    }
}
