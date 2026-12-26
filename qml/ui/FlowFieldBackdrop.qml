import QtQuick 2.15
import LiteMark
// 流场星尘（对应 qml_particle/Demo_FlowField）：
// 预计算角度场 + 双线性采样，粒子沿流场拖出渐隐轨迹。
// 背景层不接鼠标，所以这里使用 Demo 的自动漫游路径作为涡旋中心。
Item {
    id: root

    property var parts: []
    property int count: 1600
    property bool inited: false
    property bool needClear: true
    property var dustPalette: ["#6FE3FF", "#4D7FD6", "#B08CFF", "#EAF9FF"]

    property real fieldSpacing: 24
    property var fieldCos: new Float32Array(0)
    property var fieldSin: new Float32Array(0)
    property int fieldCols: 0
    property int fieldRows: 0
    property real fieldAt: -100000
    property real fieldW: 0
    property real fieldH: 0
    property real clock: 0

    function hash2(ix, iy) {
        var h = (Math.imul(ix, 374761393) + Math.imul(iy, 668265263)) | 0;
        h = Math.imul(h ^ (h >>> 13), 1274126177);
        h ^= h >>> 16;
        return (h >>> 0) / 4294967296;
    }

    function noise2(x, y) {
        var ix = Math.floor(x);
        var iy = Math.floor(y);
        var fx = x - ix;
        var fy = y - iy;
        var sx = fx * fx * (3 - 2 * fx);
        var sy = fy * fy * (3 - 2 * fy);
        var a = hash2(ix, iy);
        var b = hash2(ix + 1, iy);
        var c = hash2(ix, iy + 1);
        var d = hash2(ix + 1, iy + 1);
        return a + (b - a) * sx + (c - a) * sy + (a - b - c + d) * sx * sy;
    }

    function fieldAngle(x, y, t) {
        var n1 = noise2(x * 0.0035 + t * 0.00006, y * 0.0035 - t * 0.00004);
        var n2 = noise2(x * 0.009 - t * 0.00005, y * 0.009 + t * 0.00003);
        return (n1 * 2 + n2) * Math.PI * 2;
    }

    function buildField(t) {
        var sp = fieldSpacing;
        var cols = Math.ceil(width / sp) + 2;
        var rows = Math.ceil(height / sp) + 2;
        var cs = new Float32Array(cols * rows);
        var sn = new Float32Array(cols * rows);
        var k = 0;
        for (var j = 0; j < rows; ++j) {
            var y = (j - 1) * sp;
            for (var i = 0; i < cols; ++i) {
                var a = fieldAngle((i - 1) * sp, y, t);
                cs[k] = Math.cos(a);
                sn[k] = Math.sin(a);
                ++k;
            }
        }
        fieldCols = cols;
        fieldRows = rows;
        fieldCos = cs;
        fieldSin = sn;
        fieldAt = t;
        fieldW = width;
        fieldH = height;
    }

    function initParts() {
        var arr = [];
        for (var i = 0; i < count; ++i) {
            var x = Math.random() * width;
            var y = Math.random() * height;
            var ja = (Math.random() - 0.5) * 0.7;
            arr.push({
                x: x, y: y, px: x, py: y,
                spd: 0.9 + Math.random() * 1.6,
                cja: Math.cos(ja),
                sja: Math.sin(ja),
                life: 200 + Math.random() * 300,
                age: Math.random() * 200,
                col: dustPalette[i % 4],
                a: 0.35 + Math.random() * 0.30,
                star: (i % 37 === 0)
            });
        }
        parts = arr;
        needClear = true;
    }

    function respawn(p) {
        p.x = Math.random() * width;
        p.y = Math.random() * height;
        p.px = p.x;
        p.py = p.y;
        p.age = 0;
        p.life = 200 + Math.random() * 300;
    }

    function autoCursor(now) {
        return {
            x: width * 0.5 + Math.sin(now * 0.00041) * width * 0.30
               + Math.sin(now * 0.00097 + 1.7) * width * 0.10,
            y: height * 0.5 + Math.sin(now * 0.00053 + 0.5) * height * 0.28
               + Math.cos(now * 0.00031) * height * 0.10
        };
    }

    function tick() {
        if (!inited) {
            if (width < 40 || height < 40)
                return;
            initParts();
            inited = true;
        }
        var now = Date.now();
        var w = width;
        var h = height;
        clock += 0.016;

        if (fieldCols === 0 || w !== fieldW || h !== fieldH || now - fieldAt > 250)
            buildField(now);

        var fsp = fieldSpacing;
        var fcols = fieldCols;
        var frows = fieldRows;
        var fcos = fieldCos;
        var fsin = fieldSin;
        var cursor = autoCursor(now);
        var R = 150;
        var swirl = 2.2;

        for (var i = 0; i < parts.length; ++i) {
            var p = parts[i];
            p.px = p.x;
            p.py = p.y;

            var gx = p.x / fsp + 1;
            var gy = p.y / fsp + 1;
            var ix = Math.min(fcols - 2, Math.max(0, Math.floor(gx)));
            var iy = Math.min(frows - 2, Math.max(0, Math.floor(gy)));
            var fx = Math.min(1, Math.max(0, gx - ix));
            var fy = Math.min(1, Math.max(0, gy - iy));
            var i0 = iy * fcols + ix;
            var i1 = i0 + fcols;
            var c0 = fcos[i0] + (fcos[i0 + 1] - fcos[i0]) * fx;
            var c1 = fcos[i1] + (fcos[i1 + 1] - fcos[i1]) * fx;
            var s0 = fsin[i0] + (fsin[i0 + 1] - fsin[i0]) * fx;
            var s1 = fsin[i1] + (fsin[i1 + 1] - fsin[i1]) * fx;
            var cx = c0 + (c1 - c0) * fy;
            var cy = s0 + (s1 - s0) * fy;
            var ux = cx * p.cja - cy * p.sja;
            var uy = cx * p.sja + cy * p.cja;
            var ul = Math.sqrt(ux * ux + uy * uy);
            if (ul > 0.0001) {
                ux /= ul;
                uy /= ul;
            }
            p.x += ux * p.spd;
            p.y += uy * p.spd;

            var dx = p.x - cursor.x;
            var dy = p.y - cursor.y;
            var d = Math.sqrt(dx * dx + dy * dy);
            if (d < R && d > 1) {
                var fall = 1 - d / R;
                p.x += (-dy / d) * fall * swirl;
                p.y += (dx / d) * fall * swirl;
            }

            ++p.age;
            if (p.age > p.life || p.x < -4 || p.x > w + 4 || p.y < -4 || p.y > h + 4)
                respawn(p);
        }
        trailCanvas.requestPaint();
    }

    Rectangle {
        anchors.fill: parent
        color: "#04060C"
    }

    Canvas {
        id: trailCanvas
        anchors.fill: parent

        onWidthChanged: {
            root.needClear = true;
            root.inited = false;
        }
        onHeightChanged: {
            root.needClear = true;
            root.inited = false;
        }

        onPaint: {
            var ctx = getContext("2d");
            ctx.reset();
            if (root.needClear) {
                ctx.fillStyle = "#04060C";
                ctx.fillRect(0, 0, width, height);
                root.needClear = false;
            } else {
                ctx.fillStyle = "rgba(4,6,12,0.042)";
                ctx.fillRect(0, 0, width, height);
            }

            var pts = root.parts;
            ctx.lineWidth = 1.4;
            ctx.lineCap = "round";
            for (var i = 0; i < pts.length; ++i) {
                var p = pts[i];
                if (p.px === p.x && p.py === p.y)
                    continue;
                ctx.globalAlpha = p.a;
                ctx.strokeStyle = p.col;
                ctx.beginPath();
                ctx.moveTo(p.px, p.py);
                ctx.lineTo(p.x, p.y);
                ctx.stroke();
                if (p.star) {
                    ctx.globalAlpha = 0.85;
                    ctx.fillStyle = "#FFFFFF";
                    ctx.fillRect(p.x - 0.8, p.y - 0.8, 1.6, 1.6);
                }
            }
            ctx.globalAlpha = 1;
        }
    }

    Timer {
        interval: 16
        running: root.visible && root.width > 1 && root.height > 1
        repeat: true
        triggeredOnStart: true
        onTriggered: root.tick()
    }
}
