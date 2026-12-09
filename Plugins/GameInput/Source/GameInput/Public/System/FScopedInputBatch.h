/**
 * @file FScopedInputBatch.h
 * @brief 合并多次输入上下文与输入模式变更的栈上 RAII 批处理事务守卫声明
 */

#pragma once

#include "CoreMinimal.h"
#include "UObject/WeakObjectPtrTemplates.h"

class UGameInputSubsystem;

/**
 * @brief 栈上 RAII 输入批处理事务守卫（支持嵌套，仅在最外层退出时一次性同步至引擎并广播模式变更）
 */
class GAMEINPUT_API FScopedInputBatch {
public:
    /**
     * @brief 开启批量事务
     * @param InSubsystem 目标 LocalPlayer 输入编排子系统指针
     */
    explicit FScopedInputBatch(UGameInputSubsystem* InSubsystem);

    FScopedInputBatch(const FScopedInputBatch&) = delete;
    FScopedInputBatch& operator=(const FScopedInputBatch&) = delete;
    FScopedInputBatch(FScopedInputBatch&&) = delete;
    FScopedInputBatch& operator=(FScopedInputBatch&&) = delete;

    /**
     * @brief 析构函数：退出作用域时自动提交批量事务
     */
    ~FScopedInputBatch();

private:
    TWeakObjectPtr<UGameInputSubsystem> SubsystemWeak;
};
