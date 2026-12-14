/**
 * @file FNullScopedCpuTimer.h
 * @brief Shipping / 禁用剖析构建期零开销空作用域计时器桩（保持 GAME_SCOPED_CPU_TIMER 调用语义兼容）
 */

#pragma once

#include "CoreMinimal.h"

/**
 * @brief 零开销空计时器桩（仅在 GAME_ENABLE_CPU_PROFILER == 0 时替代 FScopedCpuTimer，确保宏变量访问在关闭期无缝通过编译）
 */
class FNullScopedCpuTimer {
public:
    /**
     * @brief 默认构造函数（零运行时指令）
     */
    constexpr FNullScopedCpuTimer() noexcept = default;

    /**
     * @brief 泛型构造吸收任意回调实参（零捕获、零堆分配、空实现）
     * @tparam TArgs 构造参数类型包
     */
    template <typename... TArgs>
    constexpr explicit FNullScopedCpuTimer(TArgs&&...) noexcept {
    }

    FNullScopedCpuTimer(const FNullScopedCpuTimer&) = delete;
    FNullScopedCpuTimer& operator=(const FNullScopedCpuTimer&) = delete;
    FNullScopedCpuTimer(FNullScopedCpuTimer&&) = delete;
    FNullScopedCpuTimer& operator=(FNullScopedCpuTimer&&) = delete;

    /**
     * @brief 获取流逝硬件周期数（恒返回 0）
     * @return 0
     */
    [[nodiscard]] constexpr uint64 GetElapsedCycles() const noexcept {
        return 0ULL;
    }

    /**
     * @brief 获取流逝秒数（恒返回 0.0）
     * @return 0.0
     */
    [[nodiscard]] constexpr double GetElapsedSeconds() const noexcept {
        return 0.0;
    }

    /**
     * @brief 获取流逝毫秒数（恒返回 0.0）
     * @return 0.0
     */
    [[nodiscard]] constexpr double GetElapsedMilliseconds() const noexcept {
        return 0.0;
    }

    /**
     * @brief 获取流逝微秒数（恒返回 0.0）
     * @return 0.0
     */
    [[nodiscard]] constexpr double GetElapsedMicroseconds() const noexcept {
        return 0.0;
    }

    /**
     * @brief 获取起始周期计数（恒返回 0）
     * @return 0
     */
    [[nodiscard]] constexpr uint64 GetStartCycles() const noexcept {
        return 0ULL;
    }

    /**
     * @brief 空重置操作
     */
    constexpr void Reset() noexcept {
    }
};
