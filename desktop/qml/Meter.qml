import QtQuick

Column {
    id: meter
    property string label: ""
    property real value: 0
    property string detail: ""
    property color ringColor: "#26b4eb"
    property color ringEndColor: "#508ef7"
    property color trackColor: "#58ffffff"
    property color inkColor: "#16263b"
    property color mutedColor: "#546b86"
    property string fontFamily: "WenQuanYi Zen Hei"
    property real ringSize: 70

    property real displayValue: Math.max(0, Math.min(100, value))
    Behavior on displayValue {
        NumberAnimation { duration: 420; easing.type: Easing.OutCubic }
    }

    spacing: 5
    width: Math.max(82, ringSize + 12)

    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        text: meter.label
        color: meter.inkColor
        font.family: meter.fontFamily
        font.pixelSize: 12
        font.weight: Font.Medium
        textFormat: Text.PlainText
    }

    Item {
        anchors.horizontalCenter: parent.horizontalCenter
        width: meter.ringSize
        height: meter.ringSize

        Canvas {
            id: ring
            anchors.fill: parent
            renderStrategy: Canvas.Cooperative
            property real pct: meter.displayValue
            onPctChanged: requestPaint()
            onWidthChanged: requestPaint()

            onPaint: {
                const c = getContext("2d")
                c.reset()
                const cx = width / 2
                const cy = height / 2
                const lineW = 6.2
                const r = Math.min(width, height) / 2 - lineW / 2 - 1.5

                // Subtle frosted track ring
                c.beginPath()
                c.arc(cx, cy, r, 0, Math.PI * 2)
                c.strokeStyle = meter.trackColor
                c.lineWidth = lineW
                c.stroke()

                // Progress arc starting from 12 o'clock
                const clamped = Math.max(0, Math.min(100, pct))
                if (clamped > 0.2) {
                    const startAngle = -Math.PI / 2
                    const endAngle = startAngle + (Math.PI * 2) * (clamped / 100.0)
                    const grad = c.createLinearGradient(0, 0, width, height)
                    grad.addColorStop(0, meter.ringColor)
                    grad.addColorStop(1, meter.ringEndColor)
                    c.beginPath()
                    c.arc(cx, cy, r, startAngle, endAngle, false)
                    c.strokeStyle = grad
                    c.lineWidth = lineW
                    c.lineCap = "round"
                    c.stroke()
                }
            }
        }

        Text {
            anchors.centerIn: parent
            text: Math.round(meter.displayValue) + "%"
            color: meter.inkColor
            font.family: meter.fontFamily
            font.pixelSize: 17
            font.weight: Font.DemiBold
            textFormat: Text.PlainText
        }
    }

    Text {
        width: parent.width
        text: meter.detail
        color: meter.mutedColor
        font.family: meter.fontFamily
        font.pixelSize: 10
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
        textFormat: Text.PlainText
    }
}
