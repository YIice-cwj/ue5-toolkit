/**
 * @file FCpuStopwatch.h
 * @brief 零分配 8 字节轻量级硬件周期秒表（无 TFunction 闭包开销，供高频耗时诊断组合复用）
 */

#pragma once

#include "CoreMinimal.h"
#include "HAL/PlatformTime.h"

/**
 * @brief 8 字节极简硬件周期秒表（仅承载 uint64 StartCycles，支持拷贝、移动与任意线程低开销计时）
 */
class FCpuStopwatch {
public:
    /**
     * @brief 默认构造函数：捕获当前高精度硬件周期计数作为起点
     */
    FCpuStopwatch() noexcept
        : StartCycles(FPlatformTime::Cycles64()) {
    }

    /**
     * @brief 获取自起点或上次 Reset 以来流逝的硬件周期数（带无符号时钟回退保护）
     * @return 流逝硬件周期差值
     */
    [[nodiscard]] uint64 GetElapsedCycles() const noexcept {
        const uint64 CurrentCycles = FPlatformTime::Cycles64();
        return (CurrentCycles >= StartCycles) ? (CurrentCycles - StartCycles) : 0ULL;
    }

    /**
     * @brief 获取当前流逝秒数
     * @return 流逝秒数
     */
    [[nodiscard]] double GetElapsedSeconds() const noexcept {
        return static_cast<double>(GetElapsedCycles()) * FPlatformTime::GetSecondsPerCycle64();
    }

    /**
     * @brief 获取当前流逝毫秒数
     * @return 流逝毫秒数
     */
    [[nodiscard]] double GetElapsedMilliseconds() const noexcept {
        return GetElapsedSeconds() * 1000.0;
    }

    /**
     * @brief 获取当前流逝微秒数
     * @return 流逝微秒数
     */
    [[nodiscard]] double GetElapsedMicroseconds() const noexcept {
        return GetElapsedSeconds() * 1000000.0;
    }

    /**
     * @brief 获取起始硬件周期计数
     * @return 起始 Cycles64 值
     */
    [[nodiscard]] uint64 GetStartCycles() const noexcept {
        return StartCycles;
    }

    /**
     * @brief 重置秒表起点至当前高精度硬件周期
     */
    void Reset() noexcept {
        StartCycles = FPlatformTime::Cycles64();
    }

private:
    uint64 StartCycles;
};
