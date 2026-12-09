/**
 * @file FInputBufferQueue.h
 * @brief 独立纯 C++ 动作级输入缓冲队列（零堆分配定容槽位、载荷保留、精确/优先级消费与双模时钟）
 */

#pragma once

#include "CoreMinimal.h"
#include "Core/GameInputTypes.h"
#include "InputActionValue.h"

#include "FInputBufferQueue.generated.h"

/**
 * @brief 输入缓冲队列单条预输入记录（完整保留按下瞬间的输入值载荷）
 */
USTRUCT(BlueprintType)
struct GAMEINPUT_API FBufferedInputEntry {
    GENERATED_BODY()

    /**
     * @brief 动作语义标签
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Buffer")
    FGameplayTag ActionTag;

    /**
     * @brief 动作抢占与溢出淘汰优先级（数值越大越优先）
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Buffer")
    int32 Priority = 0;

    /**
     * @brief 入队时间戳（秒）
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Buffer")
    double EnqueueTime = 0.0;

    /**
     * @brief 缓冲过期截止时间戳（秒）
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Buffer")
    double ExpireTime = 0.0;

    /**
     * @brief 本条缓冲使用的时钟类型
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Buffer")
    EGameInputClockMode ClockMode = EGameInputClockMode::RealTime;

    /**
     * @brief 按下或触发瞬间采集的原始输入数值载荷
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Buffer")
    FInputActionValue ActionValue;
};

/**
 * @brief 独立纯 C++ 动作级输入缓冲队列（由 Character / ASC / Binder 持有，零 UDeveloperSettings 与 UWorld 依赖）
 */
class GAMEINPUT_API FInputBufferQueue {
public:
    static constexpr int32 DefaultCapacity = 16;

public:
    /**
     * @brief 构造输入缓冲队列（容量通过外部注入，保持内核零配置依赖）
     * @param InMaxCapacity 最大可同时保留的未消费动作条目数（最小钳位为 1）
     */
    explicit FInputBufferQueue(int32 InMaxCapacity = DefaultCapacity);

    /**
     * @brief 写入或刷新一条预输入动作缓冲记录
     * @param ActionTag 动作语义标签
     * @param Now 当前对应时钟时间（秒）
     * @param WindowSeconds 缓冲有效窗口期（秒，须大于 0）
     * @param Priority 动作优先级（用于多动作消费与满容淘汰）
     * @param Value 按下瞬间的输入载荷
     * @param ClockMode 时钟类型（RealTime 或 WorldTime）
     * @return 成功入队或刷新返回 true；参数非法或满容时被更高优先级压制返回 false
     */
    bool BufferAction(
        const FGameplayTag& ActionTag,
        double Now,
        double WindowSeconds,
        int32 Priority,
        const FInputActionValue& Value,
        EGameInputClockMode ClockMode = EGameInputClockMode::RealTime
    );

    /**
     * @brief 精确消费指定 ActionTag 的未过期缓冲记录
     * @param ActionTag 目标动作标签
     * @param Now 当前对应时钟时间（秒）
     * @param OutEntry 成功时输出消费到的条目
     * @param ClockMode 时钟类型
     * @return 成功找到并消费返回 true
     */
    bool ConsumeAction(
        const FGameplayTag& ActionTag,
        double Now,
        FBufferedInputEntry& OutEntry,
        EGameInputClockMode ClockMode = EGameInputClockMode::RealTime
    );

    /**
     * @brief 从允许的动作集合中原子消费优先级最高（同级最新）的未过期记录
     * @param AllowedTags 允许消费的动作标签集合
     * @param Now 当前对应时钟时间（秒）
     * @param OutEntry 成功时输出消费到的条目
     * @param ClockMode 时钟类型
     * @return 成功找到并消费返回 true
     */
    bool ConsumeBestAction(
        const FGameplayTagContainer& AllowedTags,
        double Now,
        FBufferedInputEntry& OutEntry,
        EGameInputClockMode ClockMode = EGameInputClockMode::RealTime
    );

    /**
     * @brief 只读窥视当前最优可消费缓冲记录（不移除）
     * @param AllowedTags 允许匹配的动作标签集合
     * @param Now 当前对应时钟时间（秒）
     * @param OutEntry 输出匹配的条目拷贝
     * @param ClockMode 时钟类型
     * @return 存在未过期匹配记录返回 true
     */
    [[nodiscard]] bool PeekBestAction(
        const FGameplayTagContainer& AllowedTags,
        double Now,
        FBufferedInputEntry& OutEntry,
        EGameInputClockMode ClockMode = EGameInputClockMode::RealTime
    ) const;

    /**
     * @brief 按时钟类型惰性清理已过期条目
     * @param Now 当前对应时钟时间（秒）
     * @param ClockMode 待清理的时钟类型
     * @return 本次清理移除的条目数
     */
    int32 PurgeExpired(double Now, EGameInputClockMode ClockMode = EGameInputClockMode::RealTime);

    /**
     * @brief 按标签清除特定缓冲记录
     * @param ActionTag 目标动作标签
     * @return 移除的条目数
     */
    int32 ClearAction(const FGameplayTag& ActionTag);

    /**
     * @brief 清空全部缓冲记录（常用于 UnPossess / 受击打断 / 死亡）
     */
    void ClearAll();

    /**
     * @brief 调整运行期最大容量（超出部分按淘汰策略裁剪）
     * @param InMaxCapacity 新的最大容量（最小钳位为 1）
     */
    void SetMaxCapacity(int32 InMaxCapacity);

    /**
     * @brief 获取当前队内条目数量（含尚未惰性清理的条目）
     * @return 队列条目数
     */
    [[nodiscard]] int32 Num() const noexcept {
        return Entries.Num();
    }

    /**
     * @brief 获取当前配置的最大容量
     * @return 最大槽位容量
     */
    [[nodiscard]] int32 GetMaxCapacity() const noexcept {
        return MaxCapacity;
    }

private:
    struct FBufferedSlot {
        FBufferedInputEntry Entry;
        uint64 Sequence = 0u;
    };

private:
    int32 FindVictimIndex() const noexcept;
    int32 FindBestMatchIndex(
        const FGameplayTagContainer& AllowedTags,
        double Now,
        EGameInputClockMode ClockMode
    ) const noexcept;

private:
    TArray<FBufferedSlot, TInlineAllocator<DefaultCapacity>> Entries;
    int32 MaxCapacity = DefaultCapacity;
    uint64 NextSequence = 1u;
};
