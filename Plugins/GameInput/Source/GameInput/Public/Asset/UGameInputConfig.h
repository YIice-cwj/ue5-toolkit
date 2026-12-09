/**
 * @file UGameInputConfig.h
 * @brief GameplayTag 与 UInputAction 静态映射及声明式输入缓冲配置资产定义
 */

#pragma once

#include "CoreMinimal.h"
#include "Core/GameInputTypes.h"
#include "Engine/DataAsset.h"
#include "InputTriggers.h"

#include "UGameInputConfig.generated.h"

class UInputAction;

/**
 * @brief 单条输入动作与 GameplayTag 映射配置条目
 */
USTRUCT(BlueprintType)
struct GAMEINPUT_API FGameInputActionBindingEntry {
    GENERATED_BODY()

    /**
     * @brief 目标 EnhancedInput 输入动作资产
     */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "GameInput|Binding")
    TObjectPtr<UInputAction> InputAction = nullptr;

    /**
     * @brief 映射到的语义动作标签
     */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "GameInput|Binding")
    FGameplayTag ActionTag;

    /**
     * @brief 默认绑定并广播给委托的触发阶段位掩码（自动缓冲指定阶段会自动并入）
     */
    UPROPERTY(
        EditDefaultsOnly,
        BlueprintReadOnly,
        Category = "GameInput|Binding",
        meta = (Bitmask, BitmaskEnum = "/Script/GameInput.EGameInputTriggerEventMask")
    )
    uint8 BoundTriggerEventsMask = static_cast<uint8>(EGameInputTriggerEventMask::Started)
        | static_cast<uint8>(EGameInputTriggerEventMask::Triggered)
        | static_cast<uint8>(EGameInputTriggerEventMask::Completed);

    /**
     * @brief 是否在 Triggered / Started 触发时自动写入输入缓冲队列
     */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "GameInput|Buffer")
    bool bAutoBufferOnTrigger = false;

    /**
     * @brief 自动缓冲采用的触发事件阶段
     */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "GameInput|Buffer")
    ETriggerEvent AutoBufferTriggerEvent = ETriggerEvent::Started;

    /**
     * @brief 自动缓冲默认有效期窗口（秒）
     */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "GameInput|Buffer", meta = (ClampMin = "0.01"))
    float DefaultBufferWindowSeconds = 0.15f;

    /**
     * @brief 自动缓冲默认动作优先级
     */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "GameInput|Buffer")
    int32 DefaultBufferPriority = 0;

    /**
     * @brief 自动缓冲采用的时钟模式
     */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "GameInput|Buffer")
    EGameInputClockMode BufferClockMode = EGameInputClockMode::RealTime;
};

/**
 * @brief 通用输入动作 Tag 配置资产（无 GAS 依赖）
 */
UCLASS(BlueprintType, Const)
class GAMEINPUT_API UGameInputConfig : public UDataAsset {
    GENERATED_BODY()

public:
    /**
     * @brief 按 ActionTag 查找对应 InputAction 资产
     * @param ActionTag 目标动作标签
     * @return 匹配的 UInputAction 指针，未找到返回 nullptr
     */
    [[nodiscard]] const UInputAction* FindActionByTag(const FGameplayTag& ActionTag) const;

    /**
     * @brief 按 ActionTag 查找完整映射配置条目
     * @param ActionTag 目标动作标签
     * @param OutEntry 输出找到的配置条目
     * @return 找到返回 true
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Config")
    bool FindEntryByTag(const FGameplayTag& ActionTag, FGameInputActionBindingEntry& OutEntry) const;

    /**
     * @brief 校验配置表内是否存在空 Action、无效 Tag 或重复 Tag
     * @param OutErrors 输出诊断错误列表
     * @return 全部条目合法返回 true
     */
    [[nodiscard]] bool ValidateConfig(TArray<FString>& OutErrors) const;

#if WITH_EDITOR
    /**
     * @brief 编辑器保存或资产检查时自动校验配置合法性
     * @param Context 资产校验上下文
     * @return 校验结果枚举
     */
    EDataValidationResult IsDataValid(class FDataValidationContext& Context) const override;
#endif

public:
    /**
     * @brief 动作映射配置清单
     */
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "GameInput|Binding")
    TArray<FGameInputActionBindingEntry> ActionEntries;

private:
    const FGameInputActionBindingEntry* FindEntryPtrByTag(const FGameplayTag& ActionTag) const;
};
