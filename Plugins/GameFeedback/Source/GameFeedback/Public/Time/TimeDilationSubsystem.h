/**
 * @file TimeDilationSubsystem.h
 * @brief 分层时间膨胀与 Actor 局部顿帧世界子系统（空闲零 Tick 休眠）
 */

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Time/FActorHitStopTable.h"
#include "Time/FGlobalDilationMixer.h"
#include "Time/TimeDilationTypes.h"

#include "TimeDilationSubsystem.generated.h"

/**
 * @brief 分层时间膨胀与 HitStop 顿帧管理器
 *
 * 管理 Actor 局部定格与全局分层时间缩放，支持通道优先级覆盖、平滑淡出恢复与空闲零 Tick 休眠。
 */
UCLASS()
class GAMEFEEDBACK_API UTimeDilationSubsystem : public UTickableWorldSubsystem {
    GENERATED_BODY()

public:
    /**
     * @brief 构造函数：顿帧表与膨胀混音器由成员默认构造
     */
    UTimeDilationSubsystem();

    /**
     * @brief 获取世界子系统引用（断言有效）
     * @param WorldContextObject 上下文对象
     * @return 子系统引用
     */
    static UTimeDilationSubsystem& Get(const UObject* WorldContextObject);

    /**
     * @brief 安全获取世界子系统指针（静默返回空）
     * @param WorldContextObject 上下文对象
     * @return 子系统指针
     */
    [[nodiscard]] static UTimeDilationSubsystem* GetPtr(const UObject* WorldContextObject);

    /**
     * @brief 仅在游戏世界创建（排除编辑器视口与预览世界）
     * @param Outer 外层世界对象
     * @return 允许创建返回 true
     */
    bool ShouldCreateSubsystem(UObject* Outer) const override;

    /**
     * @brief 子系统初始化生命周期回调：初始化真实时间基准与世界膨胀缓存
     * @param Collection 子系统管理器集合
     */
    void Initialize(FSubsystemCollectionBase& Collection) override;

    /**
     * @brief 子系统销毁生命周期回调：清理全部顿帧记录与全局时间膨胀通道
     */
    void Deinitialize() override;

    /**
     * @brief 每帧推进时间层叠（暂停期间仍刷新 LastRealTime，避免解除暂停时时间突跳）
     * @param DeltaTime 帧间隔时间（秒）
     */
    void Tick(float DeltaTime) override;

    /**
     * @brief Tickable 统计 ID（STATGROUP_Tickables）
     * @return 统计 ID
     */
    TStatId GetStatId() const override;

    /**
     * @brief 仅当存在活跃顿帧或全局时间膨胀通道且非 CDO 时参与引擎 Tick，空闲期零开销休眠
     * @return 需要 Tick 返回 true
     */
    bool IsTickable() const override;

    /**
     * @brief 活跃状态下暂停期间仍参与 Tick 以刷新真实时间基准，避免解除暂停后时间突跳
     * @return 恒为 true
     */
    bool IsTickableWhenPaused() const override;

    /**
     * @brief 请求对单个 Actor 施加打击顿帧（Duration 非正数/NaN 或 Target 无效时不生效）
     * @param Target 目标 Actor
     * @param Duration 顿帧持续真实时间（秒）
     * @param TimeDilation 顿帧期间局部时间缩放（钳制到 [0.0001, 20]，默认 0.001 即几乎定格）
     */
    UFUNCTION(BlueprintCallable, Category = "GameFeedback|Time")
    void RequestHitStop(AActor* Target, float Duration, float TimeDilation = 0.001f);

    /**
     * @brief 清除指定 Actor 的打击顿帧并立即还原时间缩放
     * @param Target 目标 Actor
     */
    UFUNCTION(BlueprintCallable, Category = "GameFeedback|Time")
    void ClearHitStop(AActor* Target);

    /**
     * @brief 检查指定 Actor 当前是否正处于打击顿帧中
     * @param Target 目标 Actor
     * @return 处于顿帧中返回 true
     */
    UFUNCTION(BlueprintPure, Category = "GameFeedback|Time")
    bool IsActorInHitStop(const AActor* Target) const;

    /**
     * @brief 清除所有 Actor 的打击顿帧
     */
    UFUNCTION(BlueprintCallable, Category = "GameFeedback|Time")
    void ClearAllHitStops();

    /**
     * @brief 在指定通道请求全局时间膨胀（重复请求整体覆盖该通道既有状态）
     * @param Channel 目标通道
     * @param Duration 持续时间（秒，<= 0 表示持久有效直至手动清除）
     * @param TimeDilation 目标时间缩放（钳制到 [0.0001, 20]）
     * @param BlendOutDuration 结束时的平滑淡出时间（秒，负数按 0 处理；默认 0 表示持续时长耗尽后直接结束）
     */
    UFUNCTION(BlueprintCallable, Category = "GameFeedback|Time")
    void RequestGlobalDilation(ETimeDilationChannel Channel, float Duration, float TimeDilation, float BlendOutDuration = 0.0f);

    /**
     * @brief 清除指定通道的全局时间膨胀
     * @param Channel 目标通道
     */
    UFUNCTION(BlueprintCallable, Category = "GameFeedback|Time")
    void ClearGlobalDilation(ETimeDilationChannel Channel);

    /**
     * @brief 清除指定通道的全局时间膨胀，并支持平滑淡出恢复
     * @param Channel 目标通道
     * @param BlendOutDuration 淡出过渡时间（秒，<= 0 时等价于立即清除；默认 0.2）
     */
    UFUNCTION(BlueprintCallable, Category = "GameFeedback|Time")
    void ClearGlobalDilationWithBlend(ETimeDilationChannel Channel, float BlendOutDuration = 0.2f);

    /**
     * @brief 清除所有通道的全局时间膨胀
     */
    UFUNCTION(BlueprintCallable, Category = "GameFeedback|Time")
    void ClearAllGlobalDilations();

    /**
     * @brief 获取当前混音器生效的相对全局时间缩放倍率（乘以世界基线与 WorldSettings 钳制前的纯混音结果；无活跃通道时返回 1.0f）
     * @return 相对混音倍率
     */
    UFUNCTION(BlueprintPure, Category = "GameFeedback|Time")
    float GetEffectiveGlobalTimeDilation() const;

    /**
     * @brief 获取指定通道当前的活跃状态
     * @param Channel 目标通道
     * @return 通道是否处于激活状态
     */
    UFUNCTION(BlueprintPure, Category = "GameFeedback|Time")
    bool IsChannelActive(ETimeDilationChannel Channel) const;

    /**
     * @brief 获取指定通道当前的时间缩放值
     * @param Channel 目标通道
     * @return 通道的时间缩放值（未激活返回 1.0f）
     */
    UFUNCTION(BlueprintPure, Category = "GameFeedback|Time")
    float GetChannelTimeDilation(ETimeDilationChannel Channel) const;

    /**
     * @brief 手动推进内部真实时间步长（用于单测或自定义时钟驱动）
     * @param RealDeltaSeconds 真实流逝秒数
     */
    void AdvanceTime(float RealDeltaSeconds);

private:
    /**
     * @brief 若当前处于空闲休眠态，则在激活新任务前同步刷新真实时间基准
     */
    void RefreshClockIfIdle();

    /**
     * @brief 将混音器生效时间缩放按非 1.0 世界基线乘性写回世界设置；检测到外部系统覆写时主动让出控制权，不反向覆写外部值
     * @param bAllowReclaimExternalOverride true 表示由新显式请求触发，可基于当前外部值重新捕获基线并接管
     */
    void SyncWorldDilation(bool bAllowReclaimExternalOverride = false);

    FActorHitStopTable HitStopTable;
    FGlobalDilationMixer DilationMixer;

    double LastRealTime = 0.0;
    float BaselineWorldDilation = 1.0f;
    float LastAppliedWorldDilation = 1.0f;
    bool bHasActiveWorldDilation = false;
    bool bExternallyOverridden = false;
};
