/**
 * @file UGameInputBlueprintLibrary.h
 * @brief 面向蓝图的 GameInput 便捷函数库（子系统查找、输入模式工厂与句柄校验）
 */

#pragma once

#include "CoreMinimal.h"
#include "Core/GameInputTypes.h"
#include "Kismet/BlueprintFunctionLibrary.h"

#include "UGameInputBlueprintLibrary.generated.h"

class APlayerController;
class UGameInputSubsystem;

/**
 * @brief GameInput 蓝图辅助函数库
 */
UCLASS()
class GAMEINPUT_API UGameInputBlueprintLibrary : public UBlueprintFunctionLibrary {
    GENERATED_BODY()

public:
    /**
     * @brief 从 PlayerController 获取对应本地玩家的 UGameInputSubsystem
     * @param PlayerController 本地玩家控制器
     * @return 子系统指针，失败返回 nullptr
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|System")
    static UGameInputSubsystem* GetGameInputSubsystem(const APlayerController* PlayerController);

    /**
     * @brief 构造纯游戏模式描述
     * @param Priority 仲裁优先级
     * @param DebugOwnerName 诊断来源名称
     * @return 输入模式描述
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Mode")
    static FGameInputModeDesc MakeGameOnlyModeDesc(int32 Priority = 0, FName DebugOwnerName = NAME_None);

    /**
     * @brief 构造游戏与界面共存模式描述
     * @param Priority 仲裁优先级
     * @param DebugOwnerName 诊断来源名称
     * @return 输入模式描述
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Mode")
    static FGameInputModeDesc MakeGameAndUIModeDesc(int32 Priority = 300, FName DebugOwnerName = NAME_None);

    /**
     * @brief 构造纯界面模式描述
     * @param Priority 仲裁优先级
     * @param DebugOwnerName 诊断来源名称
     * @return 输入模式描述
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Mode")
    static FGameInputModeDesc MakeUIOnlyModeDesc(int32 Priority = 400, FName DebugOwnerName = NAME_None);

    /**
     * @brief 构造过场屏蔽模式描述
     * @param Priority 仲裁优先级
     * @param DebugOwnerName 诊断来源名称
     * @return 输入模式描述
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Mode")
    static FGameInputModeDesc MakeCinematicModeDesc(int32 Priority = 450, FName DebugOwnerName = NAME_None);

    /**
     * @brief 校验蓝图句柄包装当前是否有效（非空打包值）
     * @param Handle 蓝图句柄包装
     * @return 有效返回 true
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Handle")
    static bool IsBlueprintHandleValid(const FGameInputBlueprintHandle& Handle);
};
