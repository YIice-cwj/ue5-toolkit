/**
 * @file UGameInputBindingLibrary.h
 * @brief 无需挂载组件的 Tag 驱动输入静态绑定函数库声明
 */

#pragma once

#include "CoreMinimal.h"
#include "EnhancedInputComponent.h"
#include "Asset/UGameInputConfig.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Types/TGameResult.h"

#include "UGameInputBindingLibrary.generated.h"

/**
 * @brief 无组件静态 Tag 输入绑定与批量解绑工具函数库
 */
UCLASS()
class GAMEINPUT_API UGameInputBindingLibrary : public UBlueprintFunctionLibrary {
    GENERATED_BODY()

public:
    /**
     * @brief 按 ActionTag 将成员方法绑定到指定 EnhancedInputComponent
     * @tparam UserClass 接收者对象类型
     * @tparam FuncType 回调成员函数指针类型
     * @tparam VarTypes 额外绑定参数类型包
     * @param InputComponent 目标 EnhancedInputComponent
     * @param Config 输入 Tag 映射配置资产
     * @param ActionTag 目标动作标签
     * @param TriggerEvent 触发阶段
     * @param Object 接收者实例指针
     * @param Func 成员函数指针
     * @param OutHandle 输出绑定句柄
     * @param Vars 额外透传参数
     * @return 成功返回 Success；找不到组件或 Tag 返回 Failure
     */
    template <typename UserClass, typename FuncType, typename... VarTypes>
    static TGameStatusResult<void> BindActionByTag(
        UEnhancedInputComponent* InputComponent,
        const UGameInputConfig* Config,
        const FGameplayTag& ActionTag,
        ETriggerEvent TriggerEvent,
        UserClass* Object,
        FuncType Func,
        uint32& OutHandle,
        VarTypes&&... Vars
    ) {
        OutHandle = 0u;
        const UInputAction* Action = nullptr;
        TGameStatusResult<void> LookupResult = ResolveActionForBinding(InputComponent, Config, ActionTag, Action);
        if (LookupResult.IsFailure()) {
            return LookupResult;
        }

        const FEnhancedInputActionEventBinding& Binding = InputComponent->BindAction(
            Action,
            TriggerEvent,
            Object,
            Func,
            Forward<VarTypes>(Vars)...
        );
        OutHandle = Binding.GetHandle();
        return TGameStatusResult<void>::Success();
    }

    /**
     * @brief 批量移除一组绑定句柄并清空传入句柄数组
     * @param InputComponent 目标 EnhancedInputComponent
     * @param BindingHandles 待清理绑定句柄列表
     * @return 成功移除的句柄数量
     */
    static int32 UnbindHandles(UEnhancedInputComponent* InputComponent, TArray<uint32>& BindingHandles);

private:
    static TGameStatusResult<void> ResolveActionForBinding(
        const UEnhancedInputComponent* InputComponent,
        const UGameInputConfig* Config,
        const FGameplayTag& ActionTag,
        const UInputAction*& OutAction
    );
};
