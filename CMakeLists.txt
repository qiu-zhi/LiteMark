cmake_minimum_required(VERSION 3.21)

project(LiteMark VERSION 0.1.0 LANGUAGES C CXX)

# macOS 默认最低系统版本：Qt 6.12 官方支持 macOS 14.4+。
# 若改用 Qt 6.8 LTS 构建（支持 macOS 12+），可传 -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 覆盖。
if(APPLE AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "14.4" CACHE STRING "Minimum macOS deployment target")
endif()

# 内部实验开关：默认关闭，桌面继续走原有 DirectoryScanner 路径。
# Android / SAF 的工作区抽象验证时用 -DLITEMARK_WORKSPACE_PROVIDER=ON 打开；
# 不在 UI 暴露。
option(LITEMARK_WORKSPACE_PROVIDER "Enable experimental WorkspaceProvider abstraction" OFF)

# 0.1.1 多平台适配：用 Qt 5.15 构建（Win7 目标）。默认仍走 Qt 6。
# 本机同时装了 Qt6 和 Qt5.15，必须显式开关选，别靠自动探测。
option(LITEMARK_USE_QT5 "Build against Qt 5.15 instead of Qt 6" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 99)

if(LITEMARK_USE_QT5)
    find_package(Qt5 5.15 REQUIRED COMPONENTS Core Gui Network Quick QuickControls2)
    set(LITEMARK_QT_MAJOR 5)
    set(CMAKE_AUTOMOC ON)
    set(CMAKE_AUTORCC ON)
    if(MSVC)
        add_compile_options(/utf-8)
    endif()
else()
    find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Network Quick QuickControls2)
    set(LITEMARK_QT_MAJOR 6)
endif()

if(LITEMARK_QT_MAJOR EQUAL 6)
    qt_standard_project_setup(REQUIRES 6.8)
endif()

# ---- 第三方：md4c（MIT）----
add_library(md4c STATIC
    third_party/md4c/md4c.c
)
target_include_directories(md4c PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/md4c)
set_target_properties(md4c PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ---- 应用 ----
set(LITEMARK_SOURCES
    src/main.cpp
    src/app/AppController.cpp
    src/app/AppController.h
    src/app/AppInfo.cpp
    src/app/AppInfo.h
    src/app/UpdateChecker.cpp
    src/app/UpdateChecker.h
    src/app/FileAssociation.h
    src/app/AppSettings.cpp
    src/app/AppSettings.h
    src/app/I18n.cpp
    src/app/I18n.h
    src/core/ClipboardImage.cpp
    src/core/ClipboardImage.h
    src/core/DirectoryScanner.cpp
    src/core/DirectoryScanner.h
    src/core/Document.cpp
    src/core/DocxWriter.cpp
    src/core/DocxWriter.h
    src/core/Document.h
    src/core/DocumentModel.cpp
    src/core/DocumentModel.h
    src/core/FileUtils.cpp
    src/core/FileUtils.h
    src/core/FileTaskRunner.cpp
    src/core/FileTaskRunner.h
    src/core/PdfMerger.cpp
    src/core/PdfMerger.h
    src/core/MarkdownTreeModel.cpp
    src/core/MarkdownTreeModel.h
    src/core/WorkspaceProvider.cpp
    src/core/WorkspaceProvider.h
    src/core/WorkspaceSearchModel.cpp
    src/core/WorkspaceSearchModel.h
    src/core/RecentFilesModel.cpp
    src/core/RecentFilesModel.h
    src/core/WorkspaceStore.cpp
    src/core/WorkspaceStore.h
    src/md/AtomicSharedPtr.h
    src/md/CodeHighlighter.cpp
    src/md/CodeHighlighter.h
    src/md/HeightLedger.cpp
    src/md/HeightLedger.h
    src/md/MarkdownLines.cpp
    src/md/MarkdownLines.h
    src/md/HtmlCompat.cpp
    src/md/HtmlCompat.h
    src/md/MermaidDiagram.cpp
    src/md/MermaidDiagram.h
    src/md/MermaidExport.cpp
    src/md/MermaidExport.h
    src/md/TocExport.cpp
    src/md/TocExport.h
    src/md/TocListModel.cpp
    src/md/TocListModel.h
    src/md/MarkdownLineModel.cpp
    src/md/MarkdownLineModel.h
    src/md/PreviewImageCache.cpp
    src/md/PreviewImageCache.h
    src/md/MarkdownRenderer.cpp
    src/md/MarkdownRenderer.h
    src/md/VirtualPaintItem.cpp
    src/md/VirtualPaintItem.h
    src/md/EditorCanvasItem.cpp
    src/md/EditorCanvasItem.h
    src/dev/SelfTests.cpp
    src/dev/SelfTests.h
    src/compat/Qt5QmlRegistration.cpp
    src/compat/Qt5QmlRegistration.h
)

if(LITEMARK_QT_MAJOR EQUAL 6)
    qt_add_executable(LiteMark ${LITEMARK_SOURCES})
else()
    add_executable(LiteMark ${LITEMARK_SOURCES})
    # Qt5 兼容层：src/compat 放到 include 路径最前面，`<qqmlintegration.h>` 落到兼容头。
    target_include_directories(LiteMark BEFORE PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/compat)
endif()

# 自检文件里的示例 Markdown 含 "Q_OBJECT" 字样，不是真的 Qt 类，跳过 AutoMoc。
set_source_files_properties(src/dev/SelfTests.cpp PROPERTIES SKIP_AUTOMOC TRUE)

# 文件关联（.md 打开方式 + 文件图标）是各平台各写一份：
#   Windows：注册表（HKCU）+ PE 子系统修正
#   其他平台：空实现，交给桌面环境 / 打包格式自己处理
if(WIN32)
    target_sources(LiteMark PRIVATE src/app/FileAssociation_win.cpp)
else()
    target_sources(LiteMark PRIVATE src/app/FileAssociation_stub.cpp)
endif()

# ---- Android：APK 包源目录 / ABI / 图标 ----
if(ANDROID)
    if(NOT DEFINED QT_ANDROID_ABIS)
        set(QT_ANDROID_ABIS "arm64-v8a" CACHE STRING "Android ABIs to build")
    endif()
    # 图标走 android/res/drawable/icon.png（清单里写 @drawable/icon）。
    # 不要用 QT_ANDROID_APP_ICON：本机 Qt 6.12 会把它原样填进 android:icon
    # 属性，AAPT 报"路径与 icon 属性不兼容"。
    # versionCode 必须随每次正式发布递增：此前 0.1.0 发布包为 3，本次默认 4。
    # 可通过 -DLITEMARK_ANDROID_VERSION_CODE=N 或环境变量 LITEMARK_ANDROID_VERSION_CODE 覆盖。
    if(DEFINED ENV{LITEMARK_ANDROID_VERSION_CODE} AND NOT "$ENV{LITEMARK_ANDROID_VERSION_CODE}" STREQUAL "")
        set(_litemark_default_vc "$ENV{LITEMARK_ANDROID_VERSION_CODE}")
    else()
        set(_litemark_default_vc "4")
    endif()
    set(LITEMARK_ANDROID_VERSION_CODE "${_litemark_default_vc}" CACHE STRING
        "Android versionCode (must strictly increase on every release)")
    if(DEFINED ENV{LITEMARK_ANDROID_VERSION_NAME} AND NOT "$ENV{LITEMARK_ANDROID_VERSION_NAME}" STREQUAL "")
        set(_litemark_default_vn "$ENV{LITEMARK_ANDROID_VERSION_NAME}")
    else()
        set(_litemark_default_vn "${PROJECT_VERSION}")
    endif()
    set(LITEMARK_ANDROID_VERSION_NAME "${_litemark_default_vn}" CACHE STRING
        "Android versionName")

    set_target_properties(LiteMark PROPERTIES
        QT_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android"
        QT_ANDROID_VERSION_NAME "${LITEMARK_ANDROID_VERSION_NAME}"
        QT_ANDROID_VERSION_CODE "${LITEMARK_ANDROID_VERSION_CODE}"
    )

    # 动态加载 OpenSSL 3：把 libssl_3.so 与 libcrypto_3.so 一起塞进 APK lib/<abi>/，
    # 否则 Qt Network 找不到 OpenSSL 时 HTTPS（检查更新/HTTPS 链接）会报 TLS 不可用。
    set(_litemark_ossl_root "")
    if(DEFINED OPENSSL_ROOT_DIR AND NOT "${OPENSSL_ROOT_DIR}" STREQUAL "")
        set(_litemark_ossl_root "${OPENSSL_ROOT_DIR}")
    elseif(DEFINED ENV{OPENSSL_ROOT_DIR} AND NOT "$ENV{OPENSSL_ROOT_DIR}" STREQUAL "")
        set(_litemark_ossl_root "$ENV{OPENSSL_ROOT_DIR}")
    else()
        set(_litemark_sdk_root "${ANDROID_SDK_ROOT}")
        if(NOT _litemark_sdk_root AND DEFINED ENV{ANDROID_SDK_ROOT})
            set(_litemark_sdk_root "$ENV{ANDROID_SDK_ROOT}")
        endif()
        if(NOT _litemark_sdk_root AND DEFINED ENV{ANDROID_HOME})
            set(_litemark_sdk_root "$ENV{ANDROID_HOME}")
        endif()
        if(NOT _litemark_sdk_root)
            message(STATUS "ANDROID_SDK_ROOT / ANDROID_HOME not set; skip automatic OpenSSL 3 lookup under Android SDK")
        else()
            set(_litemark_ossl_root "${_litemark_sdk_root}/android_openssl/ssl_3")
        endif()
    endif()
    file(TO_CMAKE_PATH "${_litemark_ossl_root}" _litemark_ossl_root)
    set(_litemark_ossl_ssl "${_litemark_ossl_root}/${ANDROID_ABI}/libssl_3.so")
    set(_litemark_ossl_crypto "${_litemark_ossl_root}/${ANDROID_ABI}/libcrypto_3.so")
    if(EXISTS "${_litemark_ossl_ssl}" AND EXISTS "${_litemark_ossl_crypto}")
        set(_litemark_ossl_libs "${_litemark_ossl_crypto}" "${_litemark_ossl_ssl}")
        get_target_property(_litemark_extra_libs LiteMark QT_ANDROID_EXTRA_LIBS)
        if(NOT _litemark_extra_libs)
            set(_litemark_extra_libs "")
        endif()
        foreach(_litemark_ossl_lib IN LISTS _litemark_ossl_libs)
            if(NOT _litemark_ossl_lib IN_LIST _litemark_extra_libs)
                list(APPEND _litemark_extra_libs "${_litemark_ossl_lib}")
            endif()
        endforeach()
        set_target_properties(LiteMark PROPERTIES QT_ANDROID_EXTRA_LIBS "${_litemark_extra_libs}")
        message(STATUS "Bundling OpenSSL 3 for Android (${ANDROID_ABI}): ${_litemark_extra_libs}")
    else()
        message(WARNING "OpenSSL 3 libraries not found under ${_litemark_ossl_root}/${ANDROID_ABI}; Android TLS/HTTPS will be unavailable!")
    endif()
endif()

target_include_directories(LiteMark PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/app
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core
    ${CMAKE_CURRENT_SOURCE_DIR}/src/md
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/gbk
)

set_source_files_properties(qml/design/Tokens.qml qml/design/Tr.qml PROPERTIES
    QT_QML_SINGLETON_TYPE TRUE)

set(LITEMARK_QML_FILES
    qml/Main.qml
    qml/design/Tokens.qml
    qml/design/Tr.qml
    qml/design/Icon.qml
    qml/design/Logo.qml
    qml/design/IconData.js
    qml/design/components/BarSlider.qml
    qml/design/components/Btn.qml
    qml/design/components/Chip.qml
    qml/design/components/Field.qml
    qml/design/components/IconBtn.qml
    qml/design/components/Panel.qml
    qml/design/components/RowItem.qml
    qml/design/components/SectionLabel.qml
    qml/design/components/Seg.qml
    qml/design/components/Select.qml
    qml/design/components/MenuPopup.qml
    qml/design/components/SideSheet.qml
    qml/design/components/SliderRow.qml
    qml/design/components/Spinner.qml
    qml/design/components/Toggle.qml
    qml/design/components/RainbowDot.qml
    qml/ui/AboutDialog.qml
    qml/ui/AppDialog.qml
    qml/ui/AppToolbar.qml
    qml/ui/BackgroundLayer.qml
    qml/ui/ParticleBackdrop.qml
    qml/ui/FlowFieldBackdrop.qml
    qml/ui/BusyOverlay.qml
    qml/ui/ColorPicker.qml
    qml/ui/DualEditorPane.qml
    qml/ui/FindBar.qml
    qml/ui/FolderTree.qml
    qml/ui/FontPicker.qml
    qml/ui/LoadingOverlay.qml
    qml/ui/RecentList.qml
    qml/ui/SettingsSheet.qml
    qml/ui/SidePanel.qml
    qml/ui/StatusBar.qml
    qml/ui/TabStrip.qml
    qml/ui/TaskProgressDialog.qml
    qml/ui/UpdateDialog.qml
    qml/ui/WelcomePane.qml
    qml/dev/LineProbe.qml
    qml/dev/DualViewProbe.qml
    qml/editor/EditorState.qml
    qml/editor/EditorContextMenu.qml
    qml/editor/inline.js
    qml/editor/SelfDrawnView.qml
    qml/editor/EditableCanvasView.qml
    qml/editor/DualLineView.qml
)
set(LITEMARK_QML_RESOURCES
    qml/icons/app_icon.png
)
# 操作指南 PDF（尚未提供）：文件存在时才打包进资源；「帮助 → 操作指南」
# 菜单项按运行期能否找到该文件决定可用 / 灰显，所以补上 PDF 重配一次即可生效。
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/guide/user-guide.pdf")
    list(APPEND LITEMARK_QML_RESOURCES
        resources/guide/user-guide.pdf)
endif()
# 文件 / 文件夹对话框两套实现（Qt5 的 Qt.labs.platform vs Qt6 的 QtQuick.Dialogs），
# 类型名与对外接口相同，按 Qt 大版本选一份进资源。
if(LITEMARK_QT_MAJOR EQUAL 6)
    list(APPEND LITEMARK_QML_FILES
        qml/compat/qt6/AppFileDialog.qml
        qml/compat/qt6/AppFolderDialog.qml)
else()
    list(APPEND LITEMARK_QML_FILES
        qml/compat/qt5/AppFileDialog.qml
        qml/compat/qt5/AppFolderDialog.qml)
endif()

# 应用内更新源：仅 GitHub 仓库地址（如 https://github.com/owner/LiteMark）。
# 更新源与版本号都在编译期注入，运行时不再读取 settings.ini 等外部配置。
set(LITEMARK_UPDATE_REPO "https://github.com/qiu-zhi/LiteMark" CACHE STRING
    "GitHub repository URL used by in-app update checker")
set(LITEMARK_UPDATE_MIRROR_REPO "https://gitcode.com/u011186532/LiteMark" CACHE STRING
    "GitCode mirror repository URL used as fallback download source")

# 项目主页地址：显示在「关于」里，点击用系统浏览器打开。
# 发其它镜像时可用 -DLITEMARK_PROJECT_URL=https://... 覆盖。
set(LITEMARK_PROJECT_URL "https://github.com/qiu-zhi/LiteMark" CACHE STRING
    "Project homepage URL shown in the About dialog")

# 「关于」面板显示的技术信息：版本号跟着 project(... VERSION) 走，
# 构建类型由生成器给（Release / Debug），不再在源码里手写一份。
target_compile_definitions(LiteMark PRIVATE
    LITEMARK_VERSION="${PROJECT_VERSION}"
    LITEMARK_BUILD_TYPE="$<CONFIG>"
    LITEMARK_QT_MAJOR=${LITEMARK_QT_MAJOR}
    LITEMARK_UPDATE_REPO="${LITEMARK_UPDATE_REPO}"
    LITEMARK_UPDATE_MIRROR_REPO="${LITEMARK_UPDATE_MIRROR_REPO}"
    LITEMARK_PROJECT_URL="${LITEMARK_PROJECT_URL}"
)
if(LITEMARK_WORKSPACE_PROVIDER)
    target_compile_definitions(LiteMark PRIVATE LITEMARK_WORKSPACE_PROVIDER=1)
endif()

if(LITEMARK_QT_MAJOR EQUAL 6)
    qt_add_qml_module(LiteMark
        URI LiteMark
        VERSION 1.0
        QML_FILES ${LITEMARK_QML_FILES}
        RESOURCES ${LITEMARK_QML_RESOURCES}
    )
    qt_add_resources(LiteMark "litemark_i18n"
        PREFIX "/i18n"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/resources/i18n"
        FILES
            resources/i18n/zh_TW.json
            resources/i18n/en.json
    )

    target_link_libraries(LiteMark PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Network
        Qt6::Quick
        Qt6::QuickControls2
        md4c
    )
else()
    # Qt 5.15：没有 qt_add_qml_module。QML 文件进 qrc（:/qml/...），C++ 类型在
    # registerQt5QmlTypes() 里 qmlRegister*；QML 定义的类型走目录 import：
    # 每个 QML 目录生成一份 qmldir（Tokens 声明成 singleton）。
    #
    # Qt6 的模块里各目录类型全局可见，Qt5 必须 import 相对目录。为了不污染共享的 QML 源文件
    # （Qt6 对模块内目录 import 会报 ambiguous），跨目录 import 在构建目录的 QML 副本上注入。
    set(_qrc "${CMAKE_CURRENT_BINARY_DIR}/litemark_qml.qrc")
    set(_gen_root "${CMAKE_CURRENT_BINARY_DIR}/gen_qml")
    file(REMOVE_RECURSE "${_gen_root}")
    set(_qrc_body "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<RCC>\n  <qresource prefix=\"/\">\n")
    foreach(f IN LISTS LITEMARK_QML_FILES LITEMARK_QML_RESOURCES)
        if(f MATCHES "\\.qml$")
            file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${f}" _content)
            set(_extra "")
            if(f MATCHES "^qml/ui/")
                set(_extra "import \"../design\"\nimport \"../design/components\"\nimport \"../editor\"\n")
            elseif(f MATCHES "^qml/editor/")
                set(_extra "import \"../design\"\nimport \"../design/components\"\nimport \"../ui\"\n")
            elseif(f MATCHES "^qml/design/components/")
                set(_extra "import \"..\"\n")
            elseif(f MATCHES "^qml/dev/")
                set(_extra "import \"../design\"\nimport \"../design/components\"\nimport \"../ui\"\nimport \"../editor\"\n")
            elseif(f STREQUAL "qml/Main.qml")
                set(_extra "import \"design\"\nimport \"design/components\"\nimport \"editor\"\n")
            endif()
            if(NOT _extra STREQUAL "")
                string(REGEX REPLACE "import LiteMark\r?\n" "import LiteMark 1.0\n${_extra}" _content "${_content}")
            else()
                # 共享源里写不带版本号的 `import LiteMark`（Qt6 模块对带版本号的自身 import 会报
                # "LiteMark is ambiguous"），Qt5 必须带版本号 → 在副本上补 1.0。
                string(REGEX REPLACE "import LiteMark\r?\n" "import LiteMark 1.0\n" _content "${_content}")
            endif()
            set(_out "${_gen_root}/${f}")
            get_filename_component(_out_dir "${_out}" DIRECTORY)
            file(MAKE_DIRECTORY "${_out_dir}")
            file(WRITE "${_out}" "${_content}")
            string(APPEND _qrc_body "    <file alias=\"${f}\">${_out}</file>\n")
        else()
            string(APPEND _qrc_body "    <file alias=\"${f}\">${CMAKE_CURRENT_SOURCE_DIR}/${f}</file>\n")
        endif()
    endforeach()
    foreach(_dir IN ITEMS "design" "design/components" "ui" "editor" "dev")
        file(GLOB _fs LIST_DIRECTORIES false "${CMAKE_CURRENT_SOURCE_DIR}/qml/${_dir}/*.qml")
        set(_qmldir_body "")
        foreach(_f IN LISTS _fs)
            get_filename_component(_name "${_f}" NAME_WE)
            if(_name STREQUAL "Tokens" OR _name STREQUAL "Tr")
                string(APPEND _qmldir_body "singleton ${_name} 1.0 ${_name}.qml\n")
            else()
                string(APPEND _qmldir_body "${_name} 1.0 ${_name}.qml\n")
            endif()
        endforeach()
        set(_qmldir "${CMAKE_CURRENT_BINARY_DIR}/gen_qmldir/${_dir}/qmldir")
        file(WRITE "${_qmldir}" "${_qmldir_body}")
        string(APPEND _qrc_body "    <file alias=\"qml/${_dir}/qmldir\">${_qmldir}</file>\n")
    endforeach()
    string(APPEND _qrc_body "  </qresource>\n</RCC>\n")
    file(WRITE "${_qrc}" "${_qrc_body}")
    qt5_add_resources(LITEMARK_QRC_SOURCES "${_qrc}")
    qt5_add_resources(LITEMARK_I18N_QRC resources/i18n/i18n.qrc)
    target_sources(LiteMark PRIVATE ${LITEMARK_QRC_SOURCES} ${LITEMARK_I18N_QRC})

    target_link_libraries(LiteMark PRIVATE
        Qt5::Core
        Qt5::Gui
        Qt5::Network
        Qt5::Quick
        Qt5::QuickControls2
        Qt5::Qml
        md4c
    )
endif()
# Windows 可执行文件图标与版本信息（打包、快捷方式、任务栏使用）
if(WIN32)
    set(APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/qml/icons/app_icon.ico")
    configure_file(resources/app.rc.in "${CMAKE_CURRENT_BINARY_DIR}/app.rc" @ONLY)
    target_sources(LiteMark PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/app.rc")
    # 换了 .ico 要重跑 windres。app.rc 是 configure_file 出来的静态文件、内容不变，
    # Ninja 只认 .rc 自己的时间戳 —— 不显式挂依赖的话，图标改了 exe 还是旧的那枚
    # （2026-12-12 就踩了：安装包换了新图标，里面的 LiteMark.exe 还是旧图标，
    #   桌面上又变成"安装包绿 / 程序红"）。
    set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/app.rc" APPEND
                 PROPERTY OBJECT_DEPENDS "${APP_ICON}")
    # psapi：性能测量模式要读进程的工作集 / 峰值工作集
    # dwmapi：Windows 11 原生窗口圆角（DwmSetWindowAttribute）
    target_link_libraries(LiteMark PRIVATE shell32 psapi dwmapi)
endif()

# macOS 应用包：图标与 Info.plist（版本号、最低系统版本、高分屏）
if(APPLE)
    set(LITEMARK_MACOS_MIN_VERSION "${CMAKE_OSX_DEPLOYMENT_TARGET}")
    set(LITEMARK_MACOS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/LiteMark.icns")
    set_source_files_properties("${LITEMARK_MACOS_ICON}" PROPERTIES
        MACOSX_PACKAGE_LOCATION "Resources")
    target_sources(LiteMark PRIVATE "${LITEMARK_MACOS_ICON}")
endif()

set_target_properties(LiteMark PROPERTIES
    WIN32_EXECUTABLE TRUE
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_BUNDLE_NAME "LiteMark"
    MACOSX_BUNDLE_GUI_IDENTIFIER "app.litemark.LiteMark"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/Info.plist.in"
    MACOSX_BUNDLE_ICON_FILE "LiteMark.icns"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_COPYRIGHT "Copyright (c) 2026 LiteMark"
)

# 自检入口：build/LiteMark --selftest（渲染、保存、导出 PDF/DOCX）
