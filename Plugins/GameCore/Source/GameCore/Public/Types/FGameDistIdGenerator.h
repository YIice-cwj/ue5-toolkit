/**
 * @file FGameDistIdGenerator.h
 * @brief 线程安全的 64 位分布式单调递增雪花唯一 ID 生成器
 */

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "Templates/Function.h"
#include "Types/FGameDistId.h"

/**
 * @brief 线程安全的 64 位分布式单调递增雪花唯一 ID 生成器
 */
class GAMECORE_API FGameDistIdGenerator {
public:
    using FClockSource = TFunction<int64()>;

    static constexpr int64 DefaultCustomEpoch = 1735689600000LL;

private:
    static constexpr int32 MaxWaitSpins = 1000;
    static constexpr int64 MaxSmallRollbackMs = 5;
    static constexpr int64 ClockWaitMarginMs = 2;
    static constexpr double NextMillisWaitBudgetSeconds = 0.002;

public:
    FGameDistIdGenerator() = default;

    /**
     * @brief 构造并初始化生成器节点与自定义纪元
     * @param InNodeId 节点编号 [0, 1023]
     * @param InCustomEpoch 自定义基准纪元 Unix 毫秒时间戳
     */
    explicit FGameDistIdGenerator(uint16 InNodeId, int64 InCustomEpoch = DefaultCustomEpoch) noexcept;

    FGameDistIdGenerator(const FGameDistIdGenerator&) = delete;
    FGameDistIdGenerator& operator=(const FGameDistIdGenerator&) = delete;
    FGameDistIdGenerator(FGameDistIdGenerator&&) = delete;
    FGameDistIdGenerator& operator=(FGameDistIdGenerator&&) = delete;

    /**
     * @brief 初始化或重新配置生成器节点与基准纪元
     * @param InNodeId 节点编号 [0, 1023]
     * @param InCustomEpoch 自定义基准纪元 Unix 毫秒时间戳
     */
    void Initialize(uint16 InNodeId, int64 InCustomEpoch = DefaultCustomEpoch) noexcept;

    /**
     * @brief 注入自定义毫秒时钟源（供确定性测试覆盖序号溢出与时钟回拨分支，传空闭包恢复系统 UTC 时钟）
     * @param InClockSource 返回绝对 Unix 毫秒时间戳的回调
     */
    void SetClockSource(FClockSource InClockSource);

    /**
     * @brief 线程安全生成下一个全局单调递增唯一 ID（区分物理时钟回拨与高并发逻辑借时，全链路持锁零 I/O）
     * @return 分布式唯一 ID（若时间戳为负或超出 41 位上限返回无效 ID）
     */
    [[nodiscard]] FGameDistId NextId();

    /**
     * @brief 查询当前分配的节点编号
     * @return 节点编号
     */
    [[nodiscard]] uint16 GetNodeId() const noexcept;

    /**
     * @brief 查询当前采用的基准纪元
     * @return 基准纪元毫秒数
     */
    [[nodiscard]] int64 GetCustomEpoch() const noexcept;

private:
    /**
     * @brief 内部诊断日志状态快照（锁内采集，锁外输出，彻底消除持锁 I/O）
     */
    struct FGenerateDiagnostics {
        bool bLogRollback = false;
        int64 RollbackDriftMs = 0;
        int64 RollbackPrevPhysical = 0;
        int64 RollbackObserved = 0;
        bool bLogInvalidRange = false;
        bool bLogOverflowExhausted = false;
        int64 ErrorDelta = 0;
        bool bLogLogicalBorrow = false;
        int64 BorrowedDelta = 0;
    };

    /**
     * @brief 在已持有 GeneratorLock 的前提下完成时钟校验、回拨缓冲与发号推进
     * @param OutDiagnostics 输出锁外日志诊断上下文
     * @return 生成的分布式 ID（越界或耗尽返回无效 ID）
     */
    [[nodiscard]] FGameDistId GenerateNextIdLocked(FGenerateDiagnostics& OutDiagnostics);

    /**
     * @brief 获取当前绝对 Unix 毫秒时间戳（优先调用注入的自定义时钟源）
     * @return 当前毫秒时间戳
     */
    [[nodiscard]] int64 GetCurrentTimeMs() const;

    /**
     * @brief 按有界预算轮询等待时钟推进至目标毫秒阈值（物理时钟与自定义时钟共用）
     * @param TargetDelta 目标相对毫秒阈值
     * @param RealClockBudgetSeconds 系统物理时钟等待时间上限（秒）
     * @return 等待结束后的实际观测相对毫秒偏移
     */
    [[nodiscard]] int64 WaitForClockUntil(int64 TargetDelta, double RealClockBudgetSeconds) const;

    /**
     * @brief 等待平台或测试时钟推进至下一毫秒（物理时钟超时未推进时自动递增逻辑毫秒防死锁）
     * @param InLastTimestamp 上一次已分配的相对毫秒时间戳
     * @param OutBorrowedLogical 是否发生了逻辑毫秒借用输出标记
     * @return 推进后的相对毫秒时间戳
     */
    [[nodiscard]] int64 WaitUntilNextMillis(int64 InLastTimestamp, bool& OutBorrowedLogical) const;

public:
    /**
     * @brief 获取全局默认单例生成器引用
     * @return 全局单例引用
     */
    [[nodiscard]] static FGameDistIdGenerator& Get();

private:
    mutable FCriticalSection GeneratorLock;
    FClockSource CustomClockSource;
    int64 CustomEpoch = DefaultCustomEpoch;
    int64 LastPhysicalDelta = -1;
    int64 LastTimestampDelta = -1;
    uint16 NodeId = 0;
    uint16 Sequence = 0;
};
