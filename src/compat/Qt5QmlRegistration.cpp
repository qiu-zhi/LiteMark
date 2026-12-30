#include "Qt5QmlRegistration.h"

#include <QtGlobal>

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)

#  include <QDir>
#  include <QFileInfo>
#  include <QQmlEngine>
#  include <QUrl>
#  include <QtQml/qqml.h>

#  include <functional>

#  include "app/AppController.h"
#  include "app/AppInfo.h"
#  include "app/AppSettings.h"
#  include "app/I18n.h"
#  include "app/UpdateChecker.h"
#  include "core/ClipboardImage.h"
#  include "core/Document.h"
#  include "core/DocumentModel.h"
#  include "core/FileTaskRunner.h"
#  include "core/MarkdownTreeModel.h"
#  include "core/RecentFilesModel.h"
#  include "core/WorkspaceSearchModel.h"
#  include "core/WorkspaceStore.h"
#  include "md/EditorCanvasItem.h"
#  include "md/HeightLedger.h"
#  include "md/MarkdownLineModel.h"
#  include "md/VirtualPaintItem.h"

namespace LiteMark {

// 一次性把 C++ 类型和 qrc 里的 QML 文件类型都注册到 URI `LiteMark`（版本 1.0）。
// QML 文件靠扫码注册，不在 C++ 里抄一份文件清单（清单只在 CMakeLists 的 LITEMARK_QML_FILES 里）。
void registerQt5QmlTypes()
{
    auto singleton = [](const char *name, std::function<QObject *(QQmlEngine *, QJSEngine *)> f) {
        qmlRegisterSingletonType<QObject>("LiteMark", 1, 0, name, std::move(f));
    };
    singleton("AppController", [](QQmlEngine *, QJSEngine *) -> QObject * {
        // AppController 没有懒创建的 instance()（Qt6 由 QML_SINGLETON 交给引擎 new）。
        if (AppController *c = AppController::instance())
            return c;
        return new AppController();
    });
    singleton("AppInfo", [](QQmlEngine *, QJSEngine *) -> QObject * { return new AppInfo(); });
    singleton("AppSettings", [](QQmlEngine *, QJSEngine *) -> QObject * {
        return AppSettings::instance();
    });
    singleton("I18n", [](QQmlEngine *, QJSEngine *) -> QObject * {
        return I18n::instance();
    });
    singleton("UpdateChecker", [](QQmlEngine *, QJSEngine *) -> QObject * {
        return UpdateChecker::instance();
    });
    singleton("ClipboardImage", [](QQmlEngine *, QJSEngine *) -> QObject * {
        return new ClipboardImage();
    });
    singleton("Documents", [](QQmlEngine *, QJSEngine *) -> QObject * {
        return DocumentModel::instance();
    });
    singleton("FileTaskRunner", [](QQmlEngine *, QJSEngine *) -> QObject * {
        return FileTaskRunner::instance();
    });
    singleton("MarkdownTreeModel", [](QQmlEngine *, QJSEngine *) -> QObject * {
        return MarkdownTreeModel::instance();
    });
    singleton("RecentFilesModel", [](QQmlEngine *, QJSEngine *) -> QObject * {
        return RecentFilesModel::instance();
    });
    singleton("WorkspaceSearchModel", [](QQmlEngine *, QJSEngine *) -> QObject * {
        return WorkspaceSearchModel::instance();
    });
    singleton("WorkspaceStore", [](QQmlEngine *, QJSEngine *) -> QObject * {
        return WorkspaceStore::instance();
    });

    // Qt5 的 QML 按短名 "Document*" 找方法返回类型元信息；moc 记的是 "LiteMark::Document*"，
    // 不补这一条会在 QML 里报 Unknown method return type: Document*。
    qRegisterMetaType<Document *>("Document*");
    qmlRegisterType<Document>("LiteMark", 1, 0, "Document");
    qmlRegisterType<HeightLedger>("LiteMark", 1, 0, "HeightLedger");
    qmlRegisterType<EditorCanvasItem>("LiteMark", 1, 0, "EditorCanvasItem");
    qmlRegisterType<VirtualPaintItem>("LiteMark", 1, 0, "VirtualPaintItem");
    qmlRegisterType<MarkdownLineModel>("LiteMark", 1, 0, "MarkdownLineModel");

    // 文件 / 文件夹对话框（Qt5 版实现文件本身不 import LiteMark，注册进 URI 不会成环）。
    qmlRegisterType(QUrl(QStringLiteral("qrc:/qml/compat/qt5/AppFileDialog.qml")),
                    "LiteMark", 1, 0, "AppFileDialog");
    qmlRegisterType(QUrl(QStringLiteral("qrc:/qml/compat/qt5/AppFolderDialog.qml")),
                    "LiteMark", 1, 0, "AppFolderDialog");

    // QML 文件类型不在这里注册：Qt5 走目录 import + qmldir（见 CMakeLists 生成的 qmldir 与 qml 目录结构）。

}

} // namespace LiteMark

#endif // QT_VERSION < 6