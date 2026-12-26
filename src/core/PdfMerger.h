// 把多份 QPdfWriter 产出的 PDF 合并成一份。
//
// 只支持我们自己产出的那种 PDF：PDF 1.4、经典 xref 表、无对象流（/ObjStm）、
// 无加密、无大纲。产物按顺序拼接，页序 = 输入顺序。
//
// 做法：逐份内存映射 → 解析 xref 得到对象偏移表 → 按 /Pages 的 /Kids 取页序
// → 丢掉各自的 /Catalog、/Pages、/Info 三个对象（合并后各留一份）→ 其余对象
// 重新编号并重写所有间接引用 → 重建一个 /Pages 与一个 /Catalog。
// 流数据原样拷贝（/Length 是间接引用时照样按对象表解析）。
#pragma once

#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>

namespace LiteMark {

struct PdfMergeHooks {
    // 非空时每写一批对象检查一次；为 true 就中止并返回 false（目标文件不留残件）。
    const std::atomic_bool *cancel = nullptr;
    // 0..1，按已写出的字节数上报。
    std::function<void(qreal)> progress;
};

// 合并 inputs（按顺序）到 outputPath。输出走 QSaveFile：失败或取消时目标路径
// 保持原样。返回 false 时 error 写原因。
bool mergePdfs(const QStringList &inputs, const QString &outputPath,
               const PdfMergeHooks &hooks, QString *error);

} // namespace LiteMark
