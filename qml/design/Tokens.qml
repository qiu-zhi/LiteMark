pragma Singleton
import QtQuick 2.15
import LiteMark
// 设计稿 ds.css 的令牌实现：颜色 / 圆角 / 间距 / 字体。
//
// ---- 三段式：背景 / 遮罩 / 文字 ----
// 1. 背景层（BackgroundLayer.qml）：纯色 / 图片 / 动图 / 粒子，只提供纹理与氛围；
// 2. 遮罩层：中性色 surface 系列在贴图背景下变成"半透明遮罩"，压住底图保证可读；
// 3. 文字层：ink / line / accent 的明暗由 `effectiveDark` **唯一**决定。
//
// 所有颜色分支只认 effectiveDark：贴图背景看遮罩（深色 / 浅色），
// 纯色底看底色明暗。浅色 / 深色模式已移除，不再有独立的主题极性。
QtObject {
    id: t

    // 文字对比的唯一极性：遮罩手动锁定 > 贴图背景默认深遮罩 > 纯色底看底色明暗
    readonly property bool effectiveDark: AppSettings.effectiveDark
    // 墨水屏：禁动画 / 禁透明特效 / 背景只留纯色或静态图片。
    // 所有"动效 / 半透明"分支都先看这两个布尔，别零散地写平台判断。
    readonly property bool eink: AppSettings.einkMode
    // 以 AppController 为准（它带 LITEMARK_FORCE_MOBILE 自检逃生口）。
    readonly property bool mobile: AppController.mobile

    // ---- 强调色：12 套预设，亮/暗成对；也允许用户自定义任意十六进制色 ----
    readonly property var accentPresets: ({
        mint:    { l: "#1F9F77", d: "#34D399" },
        crimson: { l: "#B4381F", d: "#E0674A" },
        orange:  { l: "#B8511B", d: "#E8874A" },
        amber:   { l: "#8F6508", d: "#D2A24A" },
        green:   { l: "#3E7D5A", d: "#5E9E79" },
        teal:    { l: "#13756D", d: "#4FB3A9" },
        cyan:    { l: "#146E8C", d: "#58B5D4" },
        blue:    { l: "#3A5FA8", d: "#6E8FCB" },
        indigo:  { l: "#474B9E", d: "#8A8CD8" },
        plum:    { l: "#8A5AA8", d: "#B98BD4" },
        rose:    { l: "#A33E6B", d: "#D884AA" },
        brown:   { l: "#74502F", d: "#B08A64" },
        slate:   { l: "#5A6570", d: "#8C99A6" }
    })

    readonly property var _pair: {
        const k = AppSettings.accent;
        if (accentPresets[k])
            return accentPresets[k];
        return { l: k, d: Qt.lighter(k, 1.35) };
    }

    readonly property color _accentRaw: effectiveDark ? _pair.d : _pair.l
    readonly property color accent: colorBg ? _fitAccent(_accentRaw) : _accentRaw
    readonly property color accentHover: effectiveDark ? Qt.lighter(accent, 1.1)
                                                     : Qt.darker(accent, 1.12)
    readonly property color accentInk: effectiveDark ? "#1A0D08" : "#FFFFFF"
    // 设计稿给了固定值，换色后按混色近似。纯色底时混当前面板色，避免强调色
    // 和用户挑的底色之间夹一层固定的主题基色。
    readonly property color accentSoft: mix(accent, colorBg ? _surf : base,
                                            effectiveDark ? 0.86 : 0.87)
    readonly property color accentLine: mix(accent, colorBg ? _surf : base,
                                            effectiveDark ? 0.72 : 0.68)

    // ---- 背景层状态 ----
    // pageOn：配了**纯色**主页面底色（老语义，设置面板的色点用它）
    readonly property bool pageOn: AppSettings.pageBg !== ""
    // imgBg：背景是贴图类（图片 / 动图 / 粒子）—— 这些没有"底色"，
    //        中性色只能退成半透明遮罩，让底图透出来。
    readonly property string bgKind: AppSettings.bgKind
    readonly property bool imgBg: bgKind === "image" || bgKind === "gif"
                                  || bgKind === "video" || bgKind === "particles"
    readonly property bool bgOn: pageOn || imgBg
    // 纯色底（用户挑了一个底色）：整套 UI 色板从这里实时派生。
    readonly property bool colorBg: pageOn && !imgBg
    // pure 颜色字符串转 color：Qt.color() 是 Qt 6.5+ 才有的，Qt5 用 Qt.rgba 自己解析
    // "#RRGGBB" / "#AARRGGBB"。
    function colorOf(c) {
        if (typeof c !== "string")
            return c
        if (c.length === 9)
            return Qt.rgba(parseInt(c.substr(3, 2), 16) / 255, parseInt(c.substr(5, 2), 16) / 255,
                           parseInt(c.substr(7, 2), 16) / 255, parseInt(c.substr(1, 2), 16) / 255)
        return Qt.rgba(parseInt(c.substr(1, 2), 16) / 255, parseInt(c.substr(3, 2), 16) / 255,
                       parseInt(c.substr(5, 2), 16) / 255, 1)
    }
    readonly property color _seedColor: pageOn ? colorOf(AppSettings.pageBg)
                                               : (effectiveDark ? "#0D0D0F" : "#F7F6F3")
    // 顶部标题栏 / 工具栏用当前主页面底色，保证浅色底切换时也能一眼看出来；
    // 贴图背景没有"底色"，仍沿用原来的 surface 遮罩。
    readonly property color chrome: glassSheet ? "transparent"
                                 : (colorBg ? _seedColor : veil(_surf, maskA))
    // 图片 / 动图 / 粒子背景本身就是"带图"的：纸面始终透出底图，
    // 不再提供单独的"纸面透出"开关；可读性交给遮罩 + 正文区加压。
    readonly property bool through: imgBg
    // 遮罩 / 内容区的不透明度（0~1）
    readonly property real maskA: AppSettings.bgMaskOpacity / 100
    readonly property real contentA: Math.min(1, (AppSettings.bgMaskOpacity
                                                  + AppSettings.bgContentOpacity) / 100)

    // ---- 背景透明度（整个界面）----
    // 100 = 不透明（默认）。低于 100 时**所有"背景类"表面**（工具栏 / 侧栏 / 面板 /
    // 编辑与预览纸面）统一降到这个透明度，桌面从整个界面背后透上来；文字颜色不动。
    // 只降背景是刻意的：整窗 opacity 会把字也一起淡掉。
    // 墨水屏 / 移动端强制不透明：半透明窗口在墨水屏上是残影，
    // 在 Android 上会让启动器透进编辑器里。
    readonly property real bgA: (eink || mobile) ? 1
                                                 : Math.max(0.2, AppSettings.bgOpacity / 100)
    // 把某个颜色按 bgA 变淡（alpha 叠乘，贴图背景那层本来就带 alpha 也照顾到了）
    function fade(c) { return bgA >= 1 ? c : Qt.rgba(c.r, c.g, c.b, c.a * bgA) }
    // "整张纸"模式（阅读模式 / 背景透明度 < 100）：这时候界面只留**一层**半透明底，
    // 纸面与工具栏自带的实色让开。否则 0.55 叠三层会合成为 0.91，滑杆拉到底也看不出变化
    // （2026-12-09 用户报"调了根本一点效果都没有"的真正原因就是层叠）。
    readonly property bool glassSheet: !eink && !mobile
                                       && (AppSettings.readingMode || bgA < 1)

    // ---- 阅读模式（卡片）----
    // 只在「独立预览」下成立：窗口钉在最上层，只留预览 + 退出按钮。
    // 打开时窗口本身全透明，底色由 Main.qml 的 readingCard 按 bgA 画出来。
    readonly property real readingA: bgA
    // 卡片底色：和主界面同一个"底"，纯色底时取"安全纸面"——
    // 半透明之后正文对比度会掉，不能直接拿用户挑的原始底色当卡片底。
    readonly property color readingBase: colorBg ? _safePaper(_seedColor) : _bgRaw

    // ---- 中性色 ----
    // 底：贴图背景时是遮罩的实色（也用于窗口底色、ink 按钮上的文字色）
    readonly property color base: effectiveDark ? "#0D0D0F" : "#F7F6F3"

    // 主页面底色的**原始**值（不透明）。外部要拿"不带透明度"的底色时用这个，
    // 别用 bg —— bg 已经按 bgA 变淡了，再 fade 一次会叠成两层。
    readonly property color _bgRaw: imgBg ? base
                                          : (pageOn ? AppSettings.pageBg
                                                    : (effectiveDark ? "#0D0D0F" : "#F7F6F3"))
    readonly property color bg: fade(_bgRaw)
    // 纸面（编辑 / 预览内容区的底色）。
    // "透出"时纸面**全透明**：底图与遮罩已经由 BackgroundLayer 铺好，内容区不再
    // 叠第二层遮罩（叠两层就等于把底图盖死）；正文区要再压一档时用 contentVeil。
    readonly property color _paperBase: {
        if (through) {
            // 粒子背景本身较花，正文区保留一层半透明底，保证文字可读；
            // 图片 / 动图仍完全透出，用户可通过正文区加压调节。
            if (bgKind === "particles")
                return Qt.rgba(base.r, base.g, base.b, 0.55);
            return "transparent";
        }
        if (!pageOn)
            return effectiveDark ? "#16161A" : "#FFFFFF";
        if (!colorBg)
            return AppSettings.pageBg;
        return _safePaper(_seedColor);
    }
    // 阅读模式：卡片底色自己就是半透明的，纸面必须整块透明 ——
    // 留一层实色纸会把卡片的透明度全盖掉（正文墨色不受影响）。
    // 注意 ink2/3/4 混合用的是 _paperBase，不能用这个透明值，
    // 否则"混向纸面色"会混向透明黑，浅色底下的正文会整体发暗。
    readonly property color paper: glassSheet ? "transparent" : _paperBase
    // 正文区额外的一层遮罩（bgContentOpacity），只有"透出"时才有意义。
    readonly property color contentVeil: Qt.rgba(base.r, base.g, base.b,
                                                  AppSettings.bgContentOpacity / 100)

    // 贴图背景下 surface 系列是"半透明遮罩"，压住底图；纯色 / 无背景时保持实色。
    function veil(c, a) { return imgBg ? Qt.rgba(c.r, c.g, c.b, Math.max(a, 0.72)) : c }
    // 设置面板等需要保证可读性的实色表面：贴图背景时也不能把底图透进来。
    // 但"整个界面的背景透明度"要管得住它 —— 否则一调透明度，面板还是实心一块。
    readonly property color surfaceSolid: fade(colorBg
            ? Qt.rgba(surface.r, surface.g, surface.b, 1.0)
            : (effectiveDark ? "#1B1B1E" : "#FFFFFF"))

    readonly property color _surf: imgBg ? base
            : (colorBg ? _seedTone(effectiveDark ? 0.02 : 0.012, 0.95,
                                   effectiveDark ? 0.42 : 0)
                       : (effectiveDark ? "#16161A" : "#FFFFFF"))
    readonly property color surface: fade(veil(_surf, maskA))
    readonly property color _surf2: imgBg
            ? (effectiveDark ? "#1D1D22" : "#F1F0EC")
            : (colorBg ? _seedTone(effectiveDark ? 0.045 : -0.025, 0.80,
                                   effectiveDark ? 0.46 : 0)
                       : (effectiveDark ? "#1D1D22" : "#F1F0EC"))
    readonly property color surface2: fade(veil(_surf2, maskA))
    readonly property color _surf3: imgBg
            ? (effectiveDark ? "#26262C" : "#E8E7E2")
            : (colorBg ? _seedTone(effectiveDark ? 0.07 : -0.05, 0.70,
                                   effectiveDark ? 0.50 : 0)
                       : (effectiveDark ? "#26262C" : "#E8E7E2"))
    readonly property color surface3: fade(veil(_surf3, maskA))

    readonly property color line: imgBg
            ? Qt.rgba(effectiveDark ? 1 : 0, effectiveDark ? 1 : 0, effectiveDark ? 1 : 0,
                      effectiveDark ? 0.10 : 0.09)
            : (colorBg ? _seedTone(effectiveDark ? 0.05 : -0.045, 0.55, 0)
                       : (effectiveDark ? "#2A2A31" : "#E3E1DB"))
    readonly property color line2: imgBg
            ? Qt.rgba(effectiveDark ? 1 : 0, effectiveDark ? 1 : 0, effectiveDark ? 1 : 0,
                      effectiveDark ? 0.16 : 0.14)
            : (colorBg ? _seedTone(effectiveDark ? 0.09 : -0.075, 0.55, 0)
                       : (effectiveDark ? "#3A3A43" : "#D2D0C8"))
    // 编辑器行线：比 line2 更实一档。1px 的分隔线用 line2 画几乎看不见，
    // "显示行线"打开后要能一眼看到线在哪。
    readonly property color guide: imgBg
            ? Qt.rgba(effectiveDark ? 1 : 0, effectiveDark ? 1 : 0, effectiveDark ? 1 : 0,
                      effectiveDark ? 0.26 : 0.24)
            : (colorBg ? _seedTone(effectiveDark ? 0.13 : -0.105, 0.55, 0)
                       : (effectiveDark ? "#4A4A55" : "#C6C3B8"))
    readonly property color _pureInk: {
        if (!colorBg)
            return effectiveDark ? "#EDEBE6" : "#17161A";
        const c = _seedColor;
        if (effectiveDark)
            return Qt.hsla(_hueOf(c), Math.min(0.08, c.hslSaturation), 0.90, 1);
        return Qt.hsla(_hueOf(c), Math.min(0.10, c.hslSaturation), 0.12, 1);
    }
    readonly property color ink: _pureInk
    readonly property color ink2: colorBg ? mix(_pureInk, _paperBase, effectiveDark ? 0.30 : 0.35)
                                          : (effectiveDark ? "#A3A19B" : "#5C5A56")
    readonly property color ink3: colorBg ? mix(_pureInk, _paperBase, effectiveDark ? 0.52 : 0.55)
                                          : (effectiveDark ? "#737169" : "#95938D")
    readonly property color ink4: colorBg ? mix(_pureInk, _paperBase, effectiveDark ? 0.70 : 0.72)
                                          : (effectiveDark ? "#54524C" : "#B9B7B0")
    // 编辑区/预览区的正文墨色：非纯色底保持原来的柔和灰阶；纯色底跟随派生墨色。
    readonly property color editorInk: colorBg ? ink : (effectiveDark ? "#D8D5CF" : "#1A1816")
    readonly property color editorMuted: colorBg ? ink2 : (effectiveDark ? "#8B8880" : "#8A877F")

    readonly property color warn: effectiveDark ? "#D2A24A" : "#C98A16"
    readonly property color danger: effectiveDark ? "#E0674A" : "#B4381F"

    // ---- 圆角 / 间距 ----
    readonly property int rM: 12
    readonly property int rL: 18
    readonly property int drawerHdH: 58
    readonly property int btnH: 36
    readonly property int btnSmH: 30
    readonly property int btnLgH: 44
    readonly property int fieldH: 38
    readonly property int chipH: 30
    readonly property int rowH: 60

    // ---- 字体 ----
    readonly property string uiFont: AppSettings.uiFont

    // ---- 动效：轻墨全部关闭，只保留即时状态切换 ----
    readonly property bool motion: false

    function mix(a, b, amount) {
        // amount 是 b 的占比
        return Qt.rgba(a.r * (1 - amount) + b.r * amount,
                       a.g * (1 - amount) + b.g * amount,
                       a.b * (1 - amount) + b.b * amount,
                       a.a);
    }

    // ---- 纯色底调色板：一个种子色派生全套 UI 色 ----
    function _clamp01(v) { return Math.max(0, Math.min(1, v)); }
    function _hueOf(c) { return c.hslHue < 0 ? 0 : c.hslHue; }

    // 保留种子色的色相，按明度步长生成表面色；饱和压低，避免面板比底色更艳。
    function _seedTone(dl, satScale, capL) {
        const c = _seedColor;
        let l = c.hslLightness + dl;
        if (l > 1)
            l = c.hslLightness - 0.02;
        else if (l < 0)
            l = c.hslLightness + 0.02;
        // 只在深色种子上封顶；浅色底即便极性被误判，也不能把表面压成深色。
        if (capL > 0 && c.hslLightness < 0.5)
            l = Math.min(l, capL);
        return Qt.hsla(_hueOf(c), Math.min(0.16, c.hslSaturation * satScale),
                       _clamp01(l), 1);
    }

    function _lin(c) {
        return c <= 0.04045 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4);
    }
    function luminance(c) {
        return 0.2126 * _lin(c.r) + 0.7152 * _lin(c.g) + 0.0722 * _lin(c.b);
    }
    function contrast(a, b) {
        const la = luminance(a);
        const lb = luminance(b);
        return (Math.max(la, lb) + 0.05) / (Math.min(la, lb) + 0.05);
    }

    // 中明度底色上纯墨色也只勉强够读：正文纸面自动往安全方向挪，
    // 页面底仍是用户挑的颜色，只有编辑 / 预览的纸面变成可读的"纸"。
    function _safePaper(seed) {
        const target = 4.5;
        if (contrast(seed, _pureInk) >= target)
            return seed;
        const h = _hueOf(seed);
        const s = Math.min(0.15, seed.hslSaturation * 0.5);
        const up = luminance(_pureInk) < luminance(seed);
        let l = seed.hslLightness;
        for (let i = 0; i < 80; ++i) {
            l = _clamp01(l + (up ? 0.015 : -0.015));
            const cand = Qt.hsla(h, s, l, 1);
            if (contrast(cand, _pureInk) >= target)
                return cand;
            if (l <= 0 || l >= 1)
                break;
        }
        return up ? "#FFFFFF" : "#000000";
    }

    // 强调色贴到当前表面色上如果太糊（< 2.6:1），自动往对比更强的方向挪明度。
    function _fitAccent(c) {
        const bg = _surf;
        if (contrast(c, bg) >= 2.6)
            return c;
        const h = _hueOf(c);
        const s = c.hslSaturation;
        const dir = luminance(c) >= luminance(bg) ? 1 : -1;
        let l = c.hslLightness;
        for (let i = 0; i < 24; ++i) {
            l = _clamp01(l + dir * 0.03);
            const cand = Qt.hsla(h, s, l, 1);
            if (contrast(cand, bg) >= 2.6)
                return cand;
        }
        return dir > 0 ? "#FFFFFF" : "#000000";
    }
}
