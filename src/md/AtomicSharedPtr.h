#pragma once

#include <atomic>
#include <memory>
#include <mutex>

namespace LiteMark {

// std::atomic<std::shared_ptr<T>> 是 C++20 的偏特化，MSVC 的 STL 有，但
// Android NDK 用的 libc++ 没有（std::atomic<T> 要求 T 可平凡复制）。
// 自绘画布只需要"渲染线程写一帧、GUI 线程读一帧"这一个语义，
// 用一把互斥量做最小替身即可，接口保持 load / store 的样子，调用点不用改。
template <typename T>
class AtomicSharedPtr {
public:
    AtomicSharedPtr() = default;
    AtomicSharedPtr(std::nullptr_t) {} // NOLINT(google-explicit-constructor)

    std::shared_ptr<T> load(std::memory_order = std::memory_order_acquire) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_ptr;
    }

    void store(std::shared_ptr<T> p, std::memory_order = std::memory_order_release)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_ptr = std::move(p);
    }

    explicit operator bool() const { return load() != nullptr; }

private:
    mutable std::mutex m_mutex;
    std::shared_ptr<T> m_ptr;
};

} // namespace LiteMark
