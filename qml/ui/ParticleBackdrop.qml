import QtQuick 2.15
import LiteMark
// 轻量粒子背景。全部用 Canvas + 定时器实现，不依赖 QtQuick.Particles 的
// 额外管线；只在粒子背景选中时创建，切走即停止。
Item {
    id: root

    property string mode: AppSettings.bgParticle
    property var parts: []
    property var meteors: []
    property real clock: 0
    property bool inited: false

    function rnd(min, max) { return min + Math.random() * (max - min); }

    function reset() {
        inited = false;
        parts = [];
        meteors = [];
        clock = 0;
        canvas.requestPaint();
    }

    function ensureInit() {
        if (width < 40 || height < 40)
            return false;
        if (inited)
            return true;
        inited = true;
        if (mode === "constellation") {
            for (var i = 0; i < 100; ++i) {
                parts.push({
                    x: Math.random() * width,
                    y: Math.random() * height,
                    vx: rnd(-0.35, 0.35),
                    vy: rnd(-0.35, 0.35),
                    seed: Math.random() * 6.28,
                    r: rnd(0.7, 1.8)
                });
            }
        } else if (mode === "meteorDust") {
            for (var j = 0; j < 520; ++j) {
                var q = {
                    x: Math.random() * width,
                    y: Math.random() * height,
                    px: 0,
                    py: 0,
                    spd: rnd(0.55, 1.8),
                    seed: Math.random() * 6.28,
                    a: rnd(0.18, 0.55),
                    warm: Math.random() > 0.72
                };
                q.px = q.x;
                q.py = q.y;
                parts.push(q);
            }
        } else if (mode === "starfield") {
            var seed = 1234;
            function srnd() {
                seed = (seed * 9301 + 49297) % 233280;
                return seed / 233280;
            }
            for (var s = 0; s < 180; ++s) {
                parts.push({
                    x: srnd() * width,
                    y: srnd() * height,
                    r: 0.4 + srnd() * 1.3,
                    a: 0.1 + srnd() * 0.55,
                    seed: srnd() * 6.28,
                    tw: srnd() > 0.82,
                    warm: srnd() > 0.88
                });
            }
            meteors = [
                { on: false, x: 0, y: 0, dx: 0, dy: 0, spd: 0, born: 0, life: 0 },
                { on: false, x: 0, y: 0, dx: 0, dy: 0, spd: 0, born: 0, life: 0 },
                { on: false, x: 0, y: 0, dx: 0, dy: 0, spd: 0, born: 0, life: 0 }
            ];
            spawnMeteor(true);
        } else if (mode === "seasonRain") {
            for (var t = 0; t < 100; ++t)
                parts.push(makeSeasonPart(true));
        }
        return true;
    }

    function makeSeasonPart(anywhere) {
        return {
            x: Math.random() * width,
            y: anywhere ? Math.random() * height : -12,
            vy: rnd(7, 12),
            r: rnd(8, 17),
            a: rnd(0.12, 0.32)
        };
    }

    function spawnMeteor(starry) {
        for (var i = 0; i < meteors.length; ++i) {
            var m = meteors[i];
            if (m.on)
                continue;
            if (starry) {
                var angle = (Math.random() > 0.5 ? 0.62 : 2.52) + rnd(-0.15, 0.15);
                m.dx = Math.cos(angle);
                m.dy = Math.sin(angle) * 0.62 + 0.38;
                var n = Math.sqrt(m.dx * m.dx + m.dy * m.dy);
                m.dx /= n;
                m.dy /= n;
                m.spd = rnd(8, 14);
                m.x = rnd(width * 0.15, width * 0.85);
                m.y = rnd(0, height * 0.2);
                m.life = rnd(1200, 1900);
            } else {
                m.x = Math.random() * width;
                m.y = -20;
                m.vx = rnd(-0.4, 0.4);
                m.vy = rnd(5, 9);
                m.life = rnd(800, 1400);
            }
            m.born = Date.now();
            m.on = true;
            return;
        }
    }

    function tick() {
        if (!ensureInit())
            return;
        clock += 0.033;
        var now = Date.now();
        if (mode === "constellation") {
            for (var i = 0; i < parts.length; ++i) {
                var p = parts[i];
                p.vx += Math.sin(now * 0.0007 + p.seed) * 0.008;
                p.vy += Math.cos(now * 0.0009 + p.seed * 1.7) * 0.008;
                p.vx *= 0.985;
                p.vy *= 0.985;
                p.x += p.vx;
                p.y += p.vy;
                if (p.x < -10) p.x = width + 10;
                if (p.x > width + 10) p.x = -10;
                if (p.y < -10) p.y = height + 10;
                if (p.y > height + 10) p.y = -10;
            }
        } else if (mode === "meteorDust") {
            for (var j = 0; j < parts.length; ++j) {
                var q = parts[j];
                q.px = q.x;
                q.py = q.y;
                var angle = Math.sin(q.x * 0.0045 + clock * 0.22 + q.seed) * 1.8
                          + Math.cos(q.y * 0.0038 - clock * 0.16 + q.seed * 1.3) * 1.4;
                q.x += Math.cos(angle) * q.spd;
                q.y += Math.sin(angle) * q.spd;
                if (q.x < -8) q.x = width + 8;
                else if (q.x > width + 8) q.x = -8;
                if (q.y < -8) q.y = height + 8;
                else if (q.y > height + 8) q.y = -8;
            }
        } else if (mode === "starfield") {
            if (Math.random() < 0.035)
                spawnMeteor(true);
            for (var s = 0; s < meteors.length; ++s) {
                var sm = meteors[s];
                if (!sm.on) continue;
                sm.x += sm.dx * sm.spd;
                sm.y += sm.dy * sm.spd;
                if (now - sm.born > sm.life || sm.x > width + 180 || sm.y > height + 180)
                    sm.on = false;
            }
        } else if (mode === "seasonRain") {
            for (var t = 0; t < parts.length; ++t) {
                var sp = parts[t];
                sp.x -= 1.2;
                sp.y += sp.vy;
                if (sp.y > height + 14 || sp.x < -20 || sp.x > width + 20)
                    parts[t] = makeSeasonPart(false);
            }
        }
        canvas.requestPaint();
    }

    function paint() {
        var ctx = canvas.getContext("2d");
        ctx.reset();
        ctx.clearRect(0, 0, canvas.width, canvas.height);
        var now = Date.now();
        if (mode === "constellation") {
            var dist = 105;
            for (var i = 0; i < parts.length; ++i) {
                var a = parts[i];
                for (var j = i + 1; j < parts.length; ++j) {
                    var b = parts[j];
                    var dx = a.x - b.x, dy = a.y - b.y;
                    var d2 = dx * dx + dy * dy;
                    if (d2 < dist * dist) {
                        var alpha = (1 - Math.sqrt(d2) / dist) * 0.28;
                        ctx.strokeStyle = Qt.rgba(0.45, 0.72, 1.0, alpha);
                        ctx.lineWidth = 1;
                        ctx.beginPath();
                        ctx.moveTo(a.x, a.y);
                        ctx.lineTo(b.x, b.y);
                        ctx.stroke();
                    }
                }
            }
            for (var k = 0; k < parts.length; ++k) {
                var p = parts[k];
                var tw = 1.2 + Math.sin(now * 0.002 + p.seed * 3) * 0.45;
                ctx.fillStyle = Qt.rgba(0.82, 0.91, 1.0, 0.85);
                ctx.beginPath();
                ctx.arc(p.x, p.y, Math.max(0.5, p.r * tw), 0, Math.PI * 2);
                ctx.fill();
            }
        } else if (mode === "meteorDust") {
            ctx.lineWidth = 1.2;
            ctx.lineCap = "round";
            for (var d = 0; d < parts.length; ++d) {
                var q = parts[d];
                ctx.strokeStyle = q.warm ? Qt.rgba(1.0, 0.86, 0.62, q.a)
                                         : Qt.rgba(0.62, 0.82, 1.0, q.a);
                ctx.beginPath();
                ctx.moveTo(q.px, q.py);
                ctx.lineTo(q.x, q.y);
                ctx.stroke();
                if (d % 17 === 0) {
                    ctx.fillStyle = "rgba(220,240,255,0.55)";
                    ctx.beginPath();
                    ctx.arc(q.x, q.y, 1.2, 0, Math.PI * 2);
                    ctx.fill();
                }
            }
        } else if (mode === "starfield") {
            for (var s = 0; s < parts.length; ++s) {
                var sp = parts[s];
                var alpha = sp.a;
                if (sp.tw)
                    alpha *= 0.45 + 0.55 * (0.5 + 0.5 * Math.sin(now * 0.0016 + sp.seed * 5));
                ctx.fillStyle = sp.warm ? Qt.rgba(1.0, 0.88, 0.72, alpha)
                                        : Qt.rgba(0.82, 0.89, 1.0, alpha);
                ctx.beginPath();
                ctx.arc(sp.x, sp.y, sp.r, 0, Math.PI * 2);
                ctx.fill();
            }
            for (var m = 0; m < meteors.length; ++m) {
                var mm = meteors[m];
                if (!mm.on) continue;
                var tail = ctx.createLinearGradient(mm.x - mm.dx * 130, mm.y - mm.dy * 130, mm.x, mm.y);
                tail.addColorStop(0, "rgba(170,215,255,0)");
                tail.addColorStop(1, "rgba(235,250,255,0.8)");
                ctx.strokeStyle = tail;
                ctx.lineWidth = 1.8;
                ctx.beginPath();
                ctx.moveTo(mm.x - mm.dx * 130, mm.y - mm.dy * 130);
                ctx.lineTo(mm.x, mm.y);
                ctx.stroke();
            }
        } else if (mode === "seasonRain") {
            for (var t = 0; t < parts.length; ++t) {
                var p = parts[t];
                ctx.strokeStyle = Qt.rgba(0.62, 0.85, 1.0, p.a);
                ctx.lineWidth = 1.1;
                ctx.beginPath();
                ctx.moveTo(p.x, p.y);
                ctx.lineTo(p.x - 1.6, p.y + p.r);
                ctx.stroke();
            }
        }
    }

    Canvas {
        id: canvas
        anchors.fill: parent
        antialiasing: true
        onPaint: root.paint()
    }

    Timer {
        interval: 33
        running: root.visible && root.width > 1 && root.height > 1
        repeat: true
        triggeredOnStart: true
        onTriggered: root.tick()
    }

    onModeChanged: reset()
    onVisibleChanged: if (visible) reset()

    Timer {
        id: resizeTimer
        interval: 120
        repeat: false
        onTriggered: root.reset()
    }
    onWidthChanged: if (inited) resizeTimer.restart()
    onHeightChanged: if (inited) resizeTimer.restart()
}
