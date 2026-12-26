#pragma once

// Qt 5.15 的 QML 类型注册入口（Qt6 由 qt_add_qml_module + QML_ELEMENT 自动完成）。
// 只有 Qt5 构建会调用；Qt6 构建里这是个空函数。
namespace LiteMark {
void registerQt5QmlTypes();
}