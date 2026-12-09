import QtQuick

Canvas {
    id: glyph
    property string name: "grid"
    property color color: "#16263b"
    property real level: 0.8
    property real strokeWidth: 1.75

    implicitWidth: 20
    implicitHeight: 20
    renderStrategy: Canvas.Cooperative

    onNameChanged: requestPaint()
    onColorChanged: requestPaint()
    onLevelChanged: requestPaint()
    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()

    onPaint: {
        const c = getContext("2d")
        c.reset()
        if (width <= 0 || height <= 0) return
        c.scale(width / 24.0, height / 24.0)
        c.strokeStyle = color
        c.fillStyle = color
        c.lineWidth = strokeWidth
        c.lineCap = "round"
        c.lineJoin = "round"

        function line(x1, y1, x2, y2) {
            c.beginPath()
            c.moveTo(x1, y1)
            c.lineTo(x2, y2)
            c.stroke()
        }
        function roundRectPath(x, y, w, h, r) {
            const rr = Math.min(r, w / 2, h / 2)
            c.beginPath()
            c.moveTo(x + rr, y)
            c.lineTo(x + w - rr, y)
            c.quadraticCurveTo(x + w, y, x + w, y + rr)
            c.lineTo(x + w, y + h - rr)
            c.quadraticCurveTo(x + w, y + h, x + w - rr, y + h)
            c.lineTo(x + rr, y + h)
            c.quadraticCurveTo(x, y + h, x, y + h - rr)
            c.lineTo(x, y + rr)
            c.quadraticCurveTo(x, y, x + rr, y)
            c.closePath()
        }

        if (name === "grid") {
            const s = 6.2
            roundRectPath(4.2, 4.2, s, s, 2); c.stroke()
            roundRectPath(13.6, 4.2, s, s, 2); c.stroke()
            roundRectPath(4.2, 13.6, s, s, 2); c.stroke()
            roundRectPath(13.6, 13.6, s, s, 2); c.stroke()
        } else if (name === "wifi" || name === "wifi-off") {
            c.beginPath(); c.arc(12, 18.6, 1.4, 0, Math.PI * 2); c.fill()
            c.beginPath(); c.arc(12, 18.6, 5.4, Math.PI * 1.24, Math.PI * 1.76); c.stroke()
            c.beginPath(); c.arc(12, 18.6, 9.6, Math.PI * 1.24, Math.PI * 1.76); c.stroke()
            c.beginPath(); c.arc(12, 18.6, 13.8, Math.PI * 1.26, Math.PI * 1.74); c.stroke()
            if (name === "wifi-off") line(4, 4.5, 20, 19.5)
        } else if (name === "bell") {
            c.beginPath()
            c.moveTo(6.2, 16.5)
            c.bezierCurveTo(6.2, 14.5, 7.2, 13.5, 7.2, 10.2)
            c.arc(12, 10.2, 4.8, Math.PI, 0, false)
            c.bezierCurveTo(16.8, 13.5, 17.8, 14.5, 17.8, 16.5)
            c.closePath()
            c.stroke()
            line(4.8, 16.5, 19.2, 16.5)
            c.beginPath(); c.arc(12, 18.4, 2.0, 0, Math.PI); c.stroke()
            line(12, 3.6, 12, 5.2)
        } else if (name === "battery") {
            roundRectPath(2.4, 6.8, 17.2, 10.4, 2.8); c.stroke()
            const fillW = Math.max(0, Math.min(1, level)) * 12.6
            if (fillW > 0.6) {
                roundRectPath(4.7, 9.1, fillW, 5.8, 1.3); c.fill()
            }
            roundRectPath(20.6, 10.0, 1.8, 4.0, 0.9); c.fill()
        } else if (name === "sound" || name === "sound-off") {
            c.beginPath()
            c.moveTo(3.5, 9.4)
            c.lineTo(7.4, 9.4)
            c.lineTo(12.0, 5.6)
            c.lineTo(12.0, 18.4)
            c.lineTo(7.4, 14.6)
            c.lineTo(3.5, 14.6)
            c.closePath()
            c.stroke()
            if (name === "sound") {
                c.beginPath(); c.arc(12.2, 12, 4.8, -0.68, 0.68); c.stroke()
                c.beginPath(); c.arc(12.2, 12, 8.2, -0.72, 0.72); c.stroke()
            } else {
                line(15.5, 9.2, 20.5, 14.8)
                line(20.5, 9.2, 15.5, 14.8)
            }
        } else if (name === "sliders") {
            // macOS Control Center dual-capsule emblem
            roundRectPath(3.5, 5.0, 17.0, 5.6, 2.8); c.stroke()
            c.beginPath(); c.arc(17.5, 7.8, 1.9, 0, Math.PI * 2); c.fill()
            roundRectPath(3.5, 13.4, 17.0, 5.6, 2.8); c.stroke()
            c.beginPath(); c.arc(6.5, 16.2, 1.9, 0, Math.PI * 2); c.fill()
        } else if (name === "keyboard") {
            roundRectPath(2.5, 5.4, 19.0, 13.2, 2.8); c.stroke()
            for (let x = 6.2; x <= 17.8; x += 3.8) {
                c.beginPath(); c.arc(x, 9.5, 0.85, 0, Math.PI * 2); c.fill()
                c.beginPath(); c.arc(x, 12.6, 0.85, 0, Math.PI * 2); c.fill()
            }
            line(7.5, 15.6, 16.5, 15.6)
        } else if (name === "close") {
            line(6.2, 6.2, 17.8, 17.8)
            line(17.8, 6.2, 6.2, 17.8)
        } else if (name === "minus") {
            line(5.5, 12, 18.5, 12)
        } else if (name === "plus") {
            line(12, 5.5, 12, 18.5)
            line(5.5, 12, 18.5, 12)
        } else if (name === "search") {
            c.beginPath(); c.arc(10.6, 10.6, 5.8, 0, Math.PI * 2); c.stroke()
            line(15.0, 15.0, 19.6, 19.6)
        } else if (name === "chevron-left") {
            c.beginPath(); c.moveTo(14.8, 6.0); c.lineTo(8.8, 12.0); c.lineTo(14.8, 18.0); c.stroke()
        } else if (name === "chevron-right") {
            c.beginPath(); c.moveTo(9.2, 6.0); c.lineTo(15.2, 12.0); c.lineTo(9.2, 18.0); c.stroke()
        } else if (name === "arrow-up") {
            line(12, 18.5, 12, 6.0)
            c.beginPath(); c.moveTo(6.8, 10.8); c.lineTo(12, 5.6); c.lineTo(17.2, 10.8); c.stroke()
        } else if (name === "refresh") {
            c.beginPath(); c.arc(12, 12, 6.6, -Math.PI * 0.25, Math.PI * 1.38); c.stroke()
            c.beginPath(); c.moveTo(16.2, 5.4); c.lineTo(17.8, 9.2); c.lineTo(13.8, 9.6); c.stroke()
        } else if (name === "view-grid") {
            roundRectPath(4.2, 4.2, 6.4, 6.4, 1.8); c.stroke()
            roundRectPath(13.4, 4.2, 6.4, 6.4, 1.8); c.stroke()
            roundRectPath(4.2, 13.4, 6.4, 6.4, 1.8); c.stroke()
            roundRectPath(13.4, 13.4, 6.4, 6.4, 1.8); c.stroke()
        } else if (name === "view-list") {
            for (let y of [6.5, 12.0, 17.5]) {
                c.beginPath(); c.arc(5.2, y, 1.1, 0, Math.PI * 2); c.fill()
                line(9.2, y, 19.4, y)
            }
        } else if (name === "sun") {
            c.beginPath(); c.arc(12, 12, 4.0, 0, Math.PI * 2); c.stroke()
            for (let i = 0; i < 8; i++) {
                const a = i * Math.PI / 4
                line(12 + 6.8 * Math.cos(a), 12 + 6.8 * Math.sin(a), 12 + 9.2 * Math.cos(a), 12 + 9.2 * Math.sin(a))
            }
        } else if (name === "folder-plus") {
            c.beginPath()
            c.moveTo(3.5, 7.2)
            c.quadraticCurveTo(3.5, 5.2, 5.5, 5.2)
            c.lineTo(9.4, 5.2)
            c.lineTo(11.2, 7.6)
            c.lineTo(18.5, 7.6)
            c.quadraticCurveTo(20.5, 7.6, 20.5, 9.6)
            c.lineTo(20.5, 17.2)
            c.quadraticCurveTo(20.5, 19.0, 18.5, 19.0)
            c.lineTo(5.5, 19.0)
            c.quadraticCurveTo(3.5, 19.0, 3.5, 17.2)
            c.closePath()
            c.stroke()
            line(12, 10.6, 12, 16.0)
            line(9.3, 13.3, 14.7, 13.3)
        } else if (name === "paste") {
            roundRectPath(5.5, 5.2, 13.0, 15.2, 2.4); c.stroke()
            roundRectPath(9.0, 3.4, 6.0, 3.2, 1.2); c.stroke()
            line(8.8, 11.2, 15.2, 11.2)
            line(8.8, 14.8, 13.5, 14.8)
        } else if (name === "more") {
            for (let x of [6.2, 12.0, 17.8]) {
                c.beginPath(); c.arc(x, 12, 1.45, 0, Math.PI * 2); c.fill()
            }
        } else if (name === "trash") {
            line(4.5, 6.8, 19.5, 6.8)
            roundRectPath(9.2, 4.0, 5.6, 2.8, 1.0); c.stroke()
            c.beginPath()
            c.moveTo(6.4, 6.8); c.lineTo(7.4, 18.4)
            c.quadraticCurveTo(7.6, 19.8, 9.0, 19.8)
            c.lineTo(15.0, 19.8)
            c.quadraticCurveTo(16.4, 19.8, 16.6, 18.4)
            c.lineTo(17.6, 6.8); c.stroke()
            line(10.2, 10.2, 10.2, 16.2)
            line(13.8, 10.2, 13.8, 16.2)
        } else if (name === "eye" || name === "eye-off") {
            c.beginPath()
            c.moveTo(2.8, 12)
            c.quadraticCurveTo(12, 5.2, 21.2, 12)
            c.quadraticCurveTo(12, 18.8, 2.8, 12)
            c.stroke()
            c.beginPath(); c.arc(12, 12, 2.7, 0, Math.PI * 2); c.stroke()
            if (name === "eye-off") line(4.2, 4.2, 19.8, 19.8)
        } else if (name === "windows") {
            roundRectPath(3.5, 7.8, 13.2, 11.6, 2.4); c.stroke()
            c.beginPath()
            c.moveTo(7.8, 7.8); c.lineTo(7.8, 6.4)
            c.quadraticCurveTo(7.8, 4.6, 9.6, 4.6)
            c.lineTo(18.7, 4.6)
            c.quadraticCurveTo(20.5, 4.6, 20.5, 6.4)
            c.lineTo(20.5, 14.2)
            c.quadraticCurveTo(20.5, 16.0, 18.7, 16.0)
            c.lineTo(16.8, 16.0); c.stroke()
        } else if (name === "exit") {
            c.beginPath()
            c.moveTo(13.2, 5.2); c.lineTo(6.4, 5.2)
            c.quadraticCurveTo(4.6, 5.2, 4.6, 7.0)
            c.lineTo(4.6, 17.0)
            c.quadraticCurveTo(4.6, 18.8, 6.4, 18.8)
            c.lineTo(13.2, 18.8); c.stroke()
            line(10.4, 12, 19.6, 12)
            c.beginPath(); c.moveTo(16.0, 8.4); c.lineTo(19.6, 12); c.lineTo(16.0, 15.6); c.stroke()
        } else if (name === "location") {
            c.beginPath()
            c.arc(12, 10.2, 5.5, Math.PI, 0, false)
            c.bezierCurveTo(17.5, 14.0, 13.8, 17.2, 12, 20.0)
            c.bezierCurveTo(10.2, 17.2, 6.5, 14.0, 6.5, 10.2)
            c.stroke()
            c.beginPath(); c.arc(12, 10.2, 2.0, 0, Math.PI * 2); c.fill()
        } else if (name === "home") {
            c.beginPath(); c.moveTo(4.0, 11.4); c.lineTo(12.0, 4.6); c.lineTo(20.0, 11.4); c.stroke()
            c.beginPath(); c.moveTo(6.4, 10.2); c.lineTo(6.4, 19.0); c.lineTo(17.6, 19.0); c.lineTo(17.6, 10.2); c.stroke()
        } else if (name === "info") {
            c.beginPath(); c.arc(12, 12, 8.2, 0, Math.PI * 2); c.stroke()
            line(12, 11.2, 12, 16.0)
            c.beginPath(); c.arc(12, 8.2, 0.9, 0, Math.PI * 2); c.fill()
        }
    }
}
