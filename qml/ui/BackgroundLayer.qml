import QtQuick 2.15
import LiteMark
// 背景层（三段式的最底层）：纯色 / 图片（含动图）/ 粒子，外加一层遮罩。
//
// 它铺在整个窗口的最底下（Main.qml 里 ColumnLayout 之前），不接任何鼠标事件。
// 遮罩颜色取 Tokens.base（= 当前文字极性对应的底色），不透明度由
// AppSettings.bgMaskOpacity 控制 —— 文字层（ink / line / accent）的明暗由
// Tokens.effectiveDark 统一决定，两者同源，所以"有背景 + 切主题"不会打架。
Item {
    id: layer

    // 背景层关掉时整块不渲染，连 Video / 粒子都不创建（省电、省内存）
    readonly property string kind: AppSettings.bgKind
    readonly property bool imgKind: kind === "image" || kind === "gif"
    readonly property bool on: kind !== ""
    visible: on || (!Tokens.imgBg && Tokens.glassSheet)
    enabled: false
    // 贴图 / 粒子背景跟着"整个界面的背景透明度"一起变淡，桌面从底图上透上来。
    // 纯色底不走这个 opacity：它下面那个 Rectangle 直接用 Tokens.bg（已经带透明度），
    // 再叠一层就会变成 0.55×0.55，比滑杆给的值透得多。
    opacity: (imgKind || kind === "particles") ? Tokens.bgA : 1

    // 兜底实底：媒体还没加载出来时窗口不会露出未定义像素。
    // 只给贴图 / 粒子当垫底，纯色和默认底由下面那块矩形画。
    Rectangle {
        anchors.fill: parent
        visible: layer.imgKind || layer.kind === "particles"
        // 用未淡化的原色：外层 opacity 已经按 bgA 统一压一次，
        // 再用 Tokens.bg 会叠成 bgA²（粒子 / 加载前兜底会透得比滑杆多得多）。
        color: Tokens._bgRaw
    }

    // ---- 纯色 / 未选背景的默认底 ----
    // 主窗口在背景透明度 < 100 时把 clear color 设成透明（Qt5 的 glClearColor
    // 不预乘 alpha，直接给根窗口半透明色会合成发白），整窗底色改由这一块画。
    // Tokens.bg 已经按 bgA 变淡，这里只画一层，滑杆给多少就是多少。
    Rectangle {
        anchors.fill: parent
        visible: !layer.imgKind && layer.kind !== "particles"
        color: Tokens.bg
    }

    // ---- 图片 / 动图 ----
    // AnimatedImage 同时吃得下静态图（PNG / JPG / WebP）和动图（GIF / 动态 WebP），
    // 所以"图片"和"动图"不需要分成两种背景类型。
    // cache: false —— 大图常驻内存没有意义，窗口缩放时由 QML 自己管。
    Timer {
        id: bgErrorGuard
        interval: 120
        repeat: false
        onTriggered: {
            // 只有"现在仍然处于加载失败"才算数：旧图加载失败的回调可能晚到，
            // 此时用户已经选了新图并在加载中 / 已就绪，不能把新图误判成坏图回退。
            if (bgImage.status !== Image.Error)
                return;
            if (AppSettings.bgKind !== "image" && AppSettings.bgKind !== "gif")
                return;
            const bad = AppSettings.bgSource;
            if (bad === "")
                return;
            AppSettings.removeBgHistory(bad);
            if (AppSettings.bgImageSource === bad)
                AppSettings.bgImageSource = "";
            // 失效资源回退到默认外观，并给一条轻量提示，不弹模态框。
            AppSettings.bgKind = "";
            AppController.errorOccurred(Tr.t("背景图片无法加载，已回退到默认外观"));
        }
    }

    AnimatedImage {
        id: bgImage
        anchors.fill: parent
        visible: layer.imgKind
        source: layer.imgKind ? AppSettings.bgSource : ""
        fillMode: Image.PreserveAspectCrop
        asynchronous: true
        cache: false
        smooth: true
        // 墨水屏只显示第一帧：GIF / 动态 WebP 不许逐帧重绘。
        playing: visible && !Tokens.eink

        onStatusChanged: {
            if (status === Image.Error) {
                bgErrorGuard.restart();
            } else if (status === Image.Ready) {
                bgErrorGuard.stop();
            }
        }
    }

    // ---- 粒子：多套互斥的氛围背景 ----
    ParticleBackdrop {
        anchors.fill: parent
        // 墨水屏下即使配置残留 particles 也不创建动画（定时器按 visible 停表）。
        visible: layer.kind === "particles" && AppSettings.bgParticle !== "meteorDust"
                 && !Tokens.eink
    }
    // 「流星尘场」按 qml_particle/Demo_FlowField 的流场星尘实现。
    FlowFieldBackdrop {
        anchors.fill: parent
        visible: layer.kind === "particles" && AppSettings.bgParticle === "meteorDust"
                 && !Tokens.eink
    }

    // ---- 遮罩层 ----
    // 只给贴图类（图片 / 动图）背景：把底图压暗 / 压亮一档，保证文字可读。
    // 纯色 / 粒子不叠这一层：纯色就是用户挑的底色；粒子背景固定深色底，
    // 正文可读性由半透明纸面负责（设置里也不给它遮罩项，残留的遮罩浓度
    // 若继续作用到这里，100% 时会把粒子整块盖住）。
    Rectangle {
        anchors.fill: parent
        visible: layer.imgKind
        color: Tokens.base
        opacity: Tokens.maskA
    }
}
