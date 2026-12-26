// Qt 5.15 没有 <qqmlintegration.h>（Qt 6 的 QML 自动注册头）。
// Qt5 构建时这个目录在 include 路径最前面（见 CMakeLists.txt），头文件里的
// `#include <qqmlintegration.h>` 会落到这里：给到 qqml.h，并把
// QML_ELEMENT / QML_SINGLETON / QML_NAMED_ELEMENT 定义成空宏。
// 真正的类型注册在 src/main.cpp 的 registerQt5QmlTypes()。
#pragma once

#include <QtQml/qqml.h>

#ifndef QML_ELEMENT
#  define QML_ELEMENT
#endif
#ifndef QML_SINGLETON
#  define QML_SINGLETON
#endif
#ifndef QML_NAMED_ELEMENT
#  define QML_NAMED_ELEMENT(name)
#endif