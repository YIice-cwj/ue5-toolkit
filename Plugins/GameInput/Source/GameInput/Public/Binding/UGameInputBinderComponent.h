/**
 * @file UGameInputBinderComponent.h
 * @brief 组合式 Tag 输入绑定与 Pawn 级动作输入缓冲组件声明（零继承侵入）
 */

#pragma once

#include "Buffer/FInputBufferQueue.h"
#include "Components/ActorComponent.h"
#include "Core/GameInputTypes.h"
#include "InputActionValue.h"
#include "InputTriggers.h"
#include "Types/TGameResult.h"

#include "UGameInputBinderComponent.generated.h"

class UEnhancedInputComponent;
class UGameInputConfig;
struct FGameInputActionBindingEntry;

/**
 * @brief Tag 驱动输入事件原生多播委托
 * @param ActionTag 触发的动作标签
 * @param TriggerEvent 触发事件阶段
 * @param Value 输入值载荷
 */
DECLARE_MULTICAST_DELEGATE_ThreeParams(
    FOnGameInputTagActionNative,
    const FGameplayTag&,
    ETriggerEvent,
    const FInputActionValue&
);

/**
 * @brief Tag 驱动输入事件蓝图动态多播委托
 * @param ActionTag 触发的动作标签
 * @param TriggerEvent 触发事件阶段
 * @param Value 输入值载荷
 */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(
    FOnGameInputTagAction,
    const FGameplayTag&,
    ActionTag,
    ETriggerEvent,
    TriggerEvent,
    const FInputActionValue&,
    Value
);

/**
 * @brief 挂接在 Pawn / Character 上的组合式输入绑定与缓冲持有组件
 *
 * 设计准则：不继承 UEnhancedInputComponent，不在 BeginPlay 中碰运气查找输入组件；
 * 须在 SetupPlayerInputComponent 中显式调用 BindToInputComponent，重绑前自动清理旧绑定句柄。
 */
UCLASS(ClassGroup = (GameInput), meta = (BlueprintSpawnableComponent))
class GAMEINPUT_API UGameInputBinderComponent : public UActorComponent {
    GENERATED_BODY()

public:
    /**
     * @brief 默认构造函数（从项目设置初始化缓冲队列容量）
     */
    UGameInputBinderComponent();

    /**
     * @brief 组件结束生命周期时自动清理绑定句柄与输入缓冲
     * @param EndPlayReason 结束原因枚举
     */
    void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

    /**
     * @brief 在 SetupPlayerInputComponent 中显式绑定整个配置资产（重绑前自动清理旧句柄，防重复绑定）
     * @param InputComponent 宿主的 EnhancedInputComponent 指针
     * @param Config 输入 Tag 映射配置资产
     * @return 成功绑定的动作条目总数；缺少输入组件或配置无效返回 Failure
     */
    TGameStatusResult<int32> BindToInputComponent(
        UEnhancedInputComponent* InputComponent,
        const UGameInputConfig* Config
    );

    /**
     * @brief 从指定输入组件绑定配置资产的蓝图入口
     * @param InputComponent 目标 EnhancedInputComponent
     * @param Config 输入 Tag 映射配置资产
     * @return 成功绑定至少零条及以上（输入有效）返回 true
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Binding", meta = (DisplayName = "Bind To Input Component"))
    bool BindConfigToInputComponent(UEnhancedInputComponent* InputComponent, const UGameInputConfig* Config);

    /**
     * @brief 解除当前组件追踪的全部输入绑定句柄
     * @return 实际移除的句柄数量
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Binding")
    int32 UnbindAll();

    /**
     * @brief 在 UnPossess 时清理输入绑定并清空未消费动作缓冲
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Binding")
    void HandleUnPossess();

    /**
     * @brief 显式向组件自持缓冲队列写入预输入动作
     * @param ActionTag 动作标签
     * @param WindowSeconds 缓冲有效窗口（秒）
     * @param Priority 动作优先级
     * @param Value 输入载荷
     * @param ClockMode 时钟类型
     * @return 成功入队返回 true
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Buffer")
    bool BufferAction(
        const FGameplayTag& ActionTag,
        float WindowSeconds,
        int32 Priority,
        const FInputActionValue& Value,
        EGameInputClockMode ClockMode = EGameInputClockMode::RealTime
    );

    /**
     * @brief 按精确动作标签消费缓冲队列条目
     * @param ActionTag 目标动作标签
     * @param OutEntry 输出消费到的条目
     * @param ClockMode 时钟类型
     * @return 成功消费返回 true
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Buffer")
    bool ConsumeBufferedAction(
        const FGameplayTag& ActionTag,
        FBufferedInputEntry& OutEntry,
        EGameInputClockMode ClockMode = EGameInputClockMode::RealTime
    );

    /**
     * @brief 从允许的动作集合中原子消费优先级最高的缓冲条目
     * @param AllowedTags 允许消费的动作标签集合
     * @param OutEntry 输出消费到的条目
     * @param ClockMode 时钟类型
     * @return 成功消费返回 true
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Buffer")
    bool ConsumeBestBufferedAction(
        const FGameplayTagContainer& AllowedTags,
        FBufferedInputEntry& OutEntry,
        EGameInputClockMode ClockMode = EGameInputClockMode::RealTime
    );

    /**
     * @brief 只读窥视当前允许动作集合中的最优未过期缓冲条目（不移除）
     * @param AllowedTags 允许匹配的动作标签集合
     * @param OutEntry 输出匹配的缓冲条目拷贝
     * @param ClockMode 时钟类型
     * @return 存在未过期匹配记录返回 true
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Buffer")
    bool PeekBestBufferedAction(
        const FGameplayTagContainer& AllowedTags,
        FBufferedInputEntry& OutEntry,
        EGameInputClockMode ClockMode = EGameInputClockMode::RealTime
    ) const;

    /**
     * @brief 按语义动作标签移除特定缓冲记录
     * @param ActionTag 目标动作标签
     * @return 移除的条目数
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Buffer")
    int32 ClearBufferedAction(const FGameplayTag& ActionTag);

    /**
     * @brief 清空组件持有的全部动作缓冲记录
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Buffer")
    void ClearAllBufferedActions();

    /**
     * @brief 获取当前组件持有的只读缓冲队列引用
     * @return 缓冲队列常量引用
     */
    [[nodiscard]] const FInputBufferQueue& GetBufferQueue() const noexcept {
        return BufferQueue;
    }

    /**
     * @brief 获取当前组件持有的可变缓冲队列引用
     * @return 缓冲队列引用
     */
    [[nodiscard]] FInputBufferQueue& GetMutableBufferQueue() noexcept {
        return BufferQueue;
    }

    /**
     * @brief 获取当前活跃追踪的绑定句柄数量
     * @return 句柄总数
     */
    [[nodiscard]] int32 GetBoundHandleCount() const noexcept {
        return BoundHandles.Num();
    }

    /**
     * @brief 原生 Tag 动作触发委托
     */
    FOnGameInputTagActionNative OnTagActionEventNative;

    /**
     * @brief 蓝图 Tag 动作触发委托
     */
    UPROPERTY(BlueprintAssignable, Category = "GameInput|Binding")
    FOnGameInputTagAction OnTagActionEvent;

private:
    bool BindConfigEntry(UEnhancedInputComponent& InputComponent, const FGameInputActionBindingEntry& Entry);
    double ResolveClockTimeSeconds(EGameInputClockMode ClockMode) const;
    void DispatchTagActionEvent(
        const FGameplayTag& ActionTag,
        ETriggerEvent TriggerEvent,
        const FInputActionValue& Value,
        bool bAutoBuffer,
        float BufferWindowSeconds,
        int32 BufferPriority,
        EGameInputClockMode ClockMode
    );

private:
    TWeakObjectPtr<UEnhancedInputComponent> BoundInputComponentWeak;
    TArray<uint32> BoundHandles;
    FInputBufferQueue BufferQueue;
};
