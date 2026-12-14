/**
 * @file FScopedCpuTimer.h
 * @brief 零开销 RAII CPU 微秒计时器（组合 FCpuStopwatch 并结合 FNullScopedCpuTimer 支持全构建兼容编译）
 */

#pragma once

#include "CoreMinimal.h"
#include "Config/GameCompileSwitches.h"
#include "Profiling/FCpuStopwatch.h"
#include "Profiling/FNullScopedCpuTimer.h"

/**
 * @brief 纯 RAII 高精度 CPU 作用域计时器（支持作用域结束自动回调耗时微秒）
 */
class FScopedCpuTimer {
public:
    using FCompleteCallback = TFunction<void(double ElapsedMicroseconds)>;

public:
    /**
     * @brief 默认构造函数（仅启动计时，不注册收尾回调）
     */
    FScopedCpuTimer() noexcept
        : Callback(nullptr) {
    }

    /**
     * @brief 注册完成回调的构造函数
     * @param InCallback 作用域析构时触发的耗时传出闭包（参数为微秒）
     */
    explicit FScopedCpuTimer(FCompleteCallback InCallback) noexcept
        : Callback(MoveTemp(InCallback)) {
    }

    /**
     * @brief 析构函数：若注册了回调则传入流逝微秒并执行
     */
    ~FScopedCpuTimer() {
        if (Callback) {
            Callback(GetElapsedMicroseconds());
        }
    }

    FScopedCpuTimer(const FScopedCpuTimer&) = delete;
    FScopedCpuTimer& operator=(const FScopedCpuTimer&) = delete;
    FScopedCpuTimer(FScopedCpuTimer&&) = delete;
    FScopedCpuTimer& operator=(FScopedCpuTimer&&) = delete;

    /**
     * @brief 获取当前流逝硬件周期数
     * @return 流逝硬件周期差值
     */
    [[nodiscard]] uint64 GetElapsedCycles() const noexcept {
        return Stopwatch.GetElapsedCycles();
    }

    /**
     * @brief 获取当前流逝秒数（带无符号时钟回退保护）
     * @return 流逝秒数
     */
    [[nodiscard]] double GetElapsedSeconds() const noexcept {
        return Stopwatch.GetElapsedSeconds();
    }

    /**
     * @brief 获取当前流逝毫秒数
     * @return 流逝毫秒数
     */
    [[nodiscard]] double GetElapsedMilliseconds() const noexcept {
        return Stopwatch.GetElapsedMilliseconds();
    }

    /**
     * @brief 获取当前流逝微秒数
     * @return 流逝微秒数
     */
    [[nodiscard]] double GetElapsedMicroseconds() const noexcept {
        return Stopwatch.GetElapsedMicroseconds();
    }

    /**
     * @brief 获取计时起始周期计数值
     * @return 起始 Cycles64 计数
     */
    [[nodiscard]] uint64 GetStartCycles() const noexcept {
        return Stopwatch.GetStartCycles();
    }

    /**
     * @brief 重置计时器起始点
     */
    void Reset() noexcept {
        Stopwatch.Reset();
    }

private:
    FCpuStopwatch Stopwatch;
    FCompleteCallback Callback;
};

#if GAME_ENABLE_CPU_PROFILER != 0
/**
 * @brief 作用域 CPU 耗时微秒采样宏（受 GAME_ENABLE_CPU_PROFILER 集中编译开关控制，支持裸计时或传入含逗号的回调闭包）
 */
#define GAME_SCOPED_CPU_TIMER(TimerName, ...) \
    FScopedCpuTimer TimerName{__VA_ARGS__}
#else
/**
 * @brief 作用域 CPU 耗时微秒采样宏（禁用时展开为 FNullScopedCpuTimer 空桩，确保变量后续访问在 Shipping 期仍安全通过编译）
 */
#define GAME_SCOPED_CPU_TIMER(TimerName, ...) \
    [[maybe_unused]] FNullScopedCpuTimer TimerName{__VA_ARGS__}
#endif
