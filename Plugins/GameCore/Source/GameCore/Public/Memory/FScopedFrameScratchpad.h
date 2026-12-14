/**
 * @file FScopedFrameScratchpad.h
 * @brief 作用域级单帧刮擦内存分配器（极速分配 + 离开作用域自动零泄漏清理）
 */

#pragma once

#include "CoreMinimal.h"
#include "Containers/ArrayView.h"
#include "Memory/FLinearArena.h"

#include <type_traits>

/**
 * @brief 作用域级线程局部帧刮擦分配器
 *
 * 封装了 FLinearArena::FScopeMarker：
 * 1. 默认绑定当前线程私有的隐式单帧大块池 (Thread-Local Arena)，彻底避免跨线程锁竞争；
 * 2. 可通过构造入参显式绑定自定义 FLinearArena 实例；
 * 3. 在热点计算函数内部创建局部变量，即享纳秒级零碎片连续分配与自动析构恢复；
 * 4. 引擎模块启动期挂载 FCoreDelegates::OnEndFrame 自动 Reset，关停期调用 ReleaseThreadLocalArena 释放 TLS 堆块。
 */
class GAMECORE_API FScopedFrameScratchpad {
public:
    /**
     * @brief 构造函数：默认绑定当前线程的单帧内存池并设置 RAII 回退点
     */
    FScopedFrameScratchpad();

    /**
     * @brief 构造函数：指定自定义分配器并设置 RAII 回退点
     * @param InArena 自定义分配器引用
     */
    explicit FScopedFrameScratchpad(FLinearArena& InArena);

    /**
     * @brief 默认析构函数：通过 ScopeMarker 析构自动触发分配器指针回退与对象逆序析构
     */
    ~FScopedFrameScratchpad() = default;

    FScopedFrameScratchpad(const FScopedFrameScratchpad&) = delete;
    FScopedFrameScratchpad& operator=(const FScopedFrameScratchpad&) = delete;
    FScopedFrameScratchpad(FScopedFrameScratchpad&&) = delete;
    FScopedFrameScratchpad& operator=(FScopedFrameScratchpad&&) = delete;

    /**
     * @brief 分配指定大小与对齐的原生连续内存
     * @param InSize 期望字节数
     * @param InAlignment 内存对齐字节数
     * @return 内存块首地址指针
     */
    [[nodiscard]] void* Allocate(size_t InSize, size_t InAlignment = alignof(std::max_align_t));

    /**
     * @brief 在刮擦作用域内构造对象实例（离开作用域时自动析构）
     * @tparam T 对象类型
     * @tparam TArgs 构造参数包类型
     * @param Args 构造函数参数
     * @return 已构造对象指针
     */
    template <typename T, typename... TArgs>
    [[nodiscard]] T* New(TArgs&&... Args) {
        return ArenaRef.New<T>(Forward<TArgs>(Args)...);
    }

    /**
     * @brief 分配定长原生连续元素内存（未调用构造与析构）
     * @tparam T 元素类型
     * @param Count 元素个数（<= 0 时返回空视图）
     * @return 连续数组切片视图
     */
    template <typename T>
    [[nodiscard]] TArrayView<T> AllocateArray(int32 Count) {
        if (Count <= 0) {
            return TArrayView<T>();
        }
        T* Ptr = ArenaRef.AllocateArray<T>(static_cast<size_t>(Count));
        return Ptr != nullptr ? MakeArrayView(Ptr, Count) : TArrayView<T>();
    }

    /**
     * @brief 分配并构造定长连续元素数组（非平凡类型自动注册作用域结束逆序析构）
     * @tparam T 元素类型
     * @tparam Args 元素构造函数参数包类型
     * @param Count 元素个数（<= 0 时返回空视图）
     * @param InArgs 转发给每个元素构造函数的实参
     * @return 已构造数组切片视图
     */
    template <typename T, typename... Args>
    [[nodiscard]] TArrayView<T> NewArray(int32 Count, Args&&... InArgs) {
        if (Count <= 0) {
            return TArrayView<T>();
        }
        T* Ptr = ArenaRef.NewArray<T>(static_cast<size_t>(Count), Forward<Args>(InArgs)...);
        return Ptr != nullptr ? MakeArrayView(Ptr, Count) : TArrayView<T>();
    }

    /**
     * @brief 获取当前作用域绑定的线性分配器底层引用
     * @return 线性分配器引用
     */
    [[nodiscard]] FLinearArena& GetArena() noexcept {
        return ArenaRef;
    }

    /**
     * @brief 获取当前线程专属的单帧线性分配器单例
     * @return 线程局部分配器引用
     */
    [[nodiscard]] static FLinearArena& GetThreadLocalArena();

    /**
     * @brief 强制重置当前线程的分配器并在超出双倍基准容量时主动收缩扩展块（由每帧帧末或测试守卫调用）
     */
    static void ResetThreadLocalArena();

    /**
     * @brief 释放当前线程局部分配器持有的全部堆块（由模块关停或测试清理调用）
     */
    static void ReleaseThreadLocalArena();

private:
    FLinearArena& ArenaRef;
    FLinearArena::FScopeMarker ScopeMarker;
};
