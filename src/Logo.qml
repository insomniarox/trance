pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Shapes

// The wordmark with the app icon's five bars behind it, as the website and
// the README have it. The bars move to the sound the way the website's do:
// all of them jump on the kick, and each also follows one range, low on the
// left to high on the right, the last taking the air too.
Item {
    id: logo
    // The beat, which jumps to 1 and falls away, and the six ranges' _att.
    property real kick: 0
    property var bands: []

    // Tall enough for the tallest bar at its tallest.
    implicitWidth: 840
    implicitHeight: 560
    // Drawn once at its own size and scaled, smoothed by drawing it several
    // times over: a Shape's curves have rough edges otherwise.
    layer.enabled: true
    layer.samples: 4

    Item {
        // The README's banner is 1600 by 560; what is drawn of it is this.
        x: -380 * logo.width / logo.implicitWidth
        transform: Scale { xScale: logo.width / logo.implicitWidth; yScale: logo.height / logo.implicitHeight }

        Repeater {
            model: [127.27, 290.91, 400, 236.36, 90.91]
            Rectangle {
                required property int index
                required property real modelData
                readonly property real heard: index === 4 ? Math.max(logo.bands[4] || 0, logo.bands[5] || 0)
                                                          : (logo.bands[index] || 0)
                x: 609.09 + 81.82 * index
                y: 280 - height / 2
                width: 54.55
                height: modelData * (1 + 0.2 * logo.kick + 0.2 * Math.max(0, Math.min(1, (heard - 0.8) / 2.5)))
                // The levels come twenty times a second, and are gone
                // between rather than stepped to.
                Behavior on height { NumberAnimation { duration: 50 } }
                radius: width / 2
                color: "#ffd60a"
                opacity: 0.45 + 0.3 * logo.kick
            }
        }

        Shape {
            ShapePath {
                fillColor: "#ecebf3"
                strokeColor: "transparent"
                // As SVG fills: the letters' outlines overlap where they
                // touch, which the even-odd rule would cut holes in.
                fillRule: ShapePath.WindingFill
                PathSvg {
                    path: "M457.54 337.20Q473.24 337.20 487.54 334.00L487.54 308.40Q479.14 311.40 470.74 311.40Q462.54 311.40 457.84 308.35Q453.14 305.30 453.14 295.40L453.14 244.00L495.24 244.00L495.24 217.30L453.14 217.30L453.14 189.50L413.64 189.50L413.64 217.30L382.14 217.30L382.14 244.00L413.64 244.00L413.64 304.20Q413.64 322.60 426.59 329.90Q439.54 337.20 457.54 337.20ZM594.52 276.50L634.02 276.50Q634.02 245.20 623.52 230.70Q613.02 216.20 586.52 216.20Q561.42 216.20 546.07 229.00Q530.72 241.80 530.72 258.40L545.82 268.10Q545.82 258.10 553.12 250.55Q560.42 243.00 572.12 243.00Q582.42 243.00 588.47 249.55Q594.52 256.10 594.52 276.50ZM506.52 335.50L546.02 335.50L546.02 238.10L537.22 217.30L506.52 217.30ZM698.52 336.80Q706.92 336.80 714.37 335.45Q721.82 334.10 727.87 331.90Q733.92 329.70 738.17 326.85Q742.42 324.00 744.42 321.10L747.62 335.50L781.12 335.50L781.12 263.00Q781.12 246.40 773.37 236.05Q765.62 225.70 750.62 220.90Q735.62 216.10 713.62 216.10Q702.52 216.10 691.82 217.80Q681.12 219.50 672.02 222.95Q662.92 226.40 656.42 232.05Q649.92 237.70 647.12 245.60L685.32 258.20Q687.22 252.30 691.52 248.65Q695.82 245.00 701.62 243.45Q707.42 241.90 713.82 241.90Q722.42 241.90 728.57 243.80Q734.72 245.70 738.07 249.70Q741.42 253.70 741.42 260.40L741.42 263.80L699.32 263.80Q686.02 263.80 675.97 265.85Q665.92 267.90 659.12 272.15Q652.32 276.40 648.87 283.20Q645.42 290.00 645.42 299.80Q645.42 310.10 648.97 317.20Q652.52 324.30 659.42 328.65Q666.32 333.00 676.07 334.90Q685.82 336.80 698.52 336.80ZM706.72 312.30Q702.02 312.30 698.02 311.65Q694.02 311.00 691.17 309.50Q688.32 308.00 686.82 305.30Q685.32 302.60 685.32 298.50Q685.32 294.10 686.77 291.40Q688.22 288.70 690.97 287.30Q693.72 285.90 697.77 285.25Q701.82 284.60 706.72 284.60L740.72 284.60L740.72 300.00Q738.32 303.20 733.22 306.10Q728.12 309.00 721.22 310.65Q714.32 312.30 706.72 312.30ZM796.81 335.50L836.31 335.50L836.31 237.30L827.51 217.30L796.81 217.30ZM885.91 335.50L925.41 335.50L925.41 274.30Q925.41 247.30 914.36 231.75Q903.31 216.20 878.31 216.20Q850.11 216.20 832.91 233.40Q815.71 250.60 815.71 266.10L834.81 275.60Q834.81 261.10 843.36 252.00Q851.91 242.90 863.81 242.90Q874.91 242.90 880.41 249.70Q885.91 256.50 885.91 275.50ZM1006.65 336.60Q1037.25 336.60 1051.90 325.15Q1066.55 313.70 1069.05 302.30L1034.85 287.20Q1033.85 297.90 1026.25 304.00Q1018.65 310.10 1006.65 310.10Q994.85 310.10 986.30 303.05Q977.75 296.00 977.75 276.60Q977.75 256.90 986.20 249.95Q994.65 243.00 1006.65 243.00Q1018.75 243.00 1026.30 248.95Q1033.85 254.90 1034.85 266.20L1069.05 251.80Q1066.55 239.70 1051.90 227.90Q1037.25 216.10 1006.65 216.10Q970.85 216.10 954.15 231.65Q937.45 247.20 937.45 276.60Q937.45 306.00 954.15 321.30Q970.85 336.60 1006.65 336.60ZM1148.74 336.60L1148.74 311.90Q1134.04 311.90 1125.14 304.70Q1115.94 297.60 1115.94 276.60Q1115.94 255.40 1125.04 248.00Q1134.04 240.70 1148.04 240.70Q1162.24 240.70 1170.14 247.20Q1175.84 252.30 1177.34 264.40L1112.44 264.40L1112.44 287.70L1216.54 287.70Q1217.34 282.70 1217.34 276.50Q1217.34 248.60 1201.04 232.30Q1184.44 216.00 1147.84 216.00Q1112.54 216.00 1095.34 231.90Q1078.04 247.80 1078.04 276.50Q1078.04 304.90 1095.34 320.90Q1112.34 336.60 1148.74 336.60ZM1148.74 311.90L1148.74 336.60Q1168.44 336.60 1179.94 333.60Q1191.54 330.60 1200.54 324.00Q1209.54 317.80 1212.34 307.80L1177.94 296.00Q1175.24 301.20 1171.94 305.00Q1168.44 308.60 1162.94 310.30Q1157.44 311.90 1148.74 311.90Z"
                }
            }
        }
    }
}
