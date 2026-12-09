/**
 * @file FGameError.h
 * @brief 强类型跨模块错误契约结构体（支持模块 ID、错误码、语义文本与严重性分级）
 */

#pragma once

#include "CoreMinimal.h"

#include "FGameError.generated.h"

/**
 * @brief 系统模块 ID 常量定义表
 */
namespace Game::ModuleId {
    inline constexpr int32 Unknown   = 0;
    inline constexpr int32 Core      = 1;
    inline constexpr int32 Net       = 2;
    inline constexpr int32 Asset     = 3;
    inline constexpr int32 Feedback  = 4;
    inline constexpr int32 Pool      = 5;
    inline constexpr int32 Spatial   = 6;
    inline constexpr int32 Message   = 7;
    inline constexpr int32 Flow      = 8;
    inline constexpr int32 Logging   = 9;
    inline constexpr int32 Data      = 10;
    inline constexpr int32 Gameplay  = 11;
    inline constexpr int32 Debug     = 12;
    inline constexpr int32 Input     = 13;
}  // namespace Game::ModuleId

/**
 * @brief 通用错误码定义
 */
namespace Game::CommonErrorCodes {
    inline constexpr int32 Success          = 0;
    inline constexpr int32 InvalidParameter = 1;
    inline constexpr int32 OperationFailed  = 2;
    inline constexpr int32 Timeout          = 3;
    inline constexpr int32 NotFound         = 4;
    inline constexpr int32 PermissionDenied = 5;
    inline constexpr int32 Cancelled        = 6;
    inline constexpr int32 InvalidState     = 7;
}  // namespace Game::CommonErrorCodes

/**
 * @brief 错误严重级别枚举
 */
UENUM(BlueprintType)
enum class EGameErrorSeverity : uint8 {
    Success  UMETA(DisplayName = "成功"),
    Info     UMETA(DisplayName = "信息"),
    Warning  UMETA(DisplayName = "警告"),
    Error    UMETA(DisplayName = "错误"),
    Critical UMETA(DisplayName = "严重")
};

namespace Game::Private {

/**
 * @brief 获取系统模块 ID 对应的中文展示名称
 * @param InModuleId 系统模块 ID
 * @return 模块中文名称字面量
 */
[[nodiscard]] inline constexpr const TCHAR* GetModuleDisplayName(int32 InModuleId) noexcept {
    switch (InModuleId) {
        case Game::ModuleId::Core:     return TEXT("核心");
        case Game::ModuleId::Net:      return TEXT("网络");
        case Game::ModuleId::Asset:    return TEXT("资源");
        case Game::ModuleId::Feedback: return TEXT("反馈");
        case Game::ModuleId::Pool:     return TEXT("对象池");
        case Game::ModuleId::Spatial:  return TEXT("空间");
        case Game::ModuleId::Message:  return TEXT("消息");
        case Game::ModuleId::Flow:     return TEXT("流程");
        case Game::ModuleId::Logging:  return TEXT("日志");
        case Game::ModuleId::Data:     return TEXT("数据");
        case Game::ModuleId::Gameplay: return TEXT("玩法");
        case Game::ModuleId::Debug:    return TEXT("调试");
        case Game::ModuleId::Input:    return TEXT("输入");
        default:                       return TEXT("未知");
    }
}

/**
 * @brief 获取错误严重级别对应的中文展示名称
 * @param InSeverity 严重级别枚举
 * @return 级别中文名称字面量
 */
[[nodiscard]] inline constexpr const TCHAR* GetSeverityDisplayName(EGameErrorSeverity InSeverity) noexcept {
    switch (InSeverity) {
        case EGameErrorSeverity::Success:  return TEXT("成功");
        case EGameErrorSeverity::Info:     return TEXT("信息");
        case EGameErrorSeverity::Warning:  return TEXT("警告");
        case EGameErrorSeverity::Error:    return TEXT("错误");
        case EGameErrorSeverity::Critical: return TEXT("严重");
        default:                           return TEXT("未知");
    }
}

}  // namespace Game::Private

/**
 * @brief 全局解耦错误契约结构体
 */
USTRUCT(BlueprintType)
struct GAMECORE_API FGameError {
    GENERATED_BODY()

    /**
     * @brief 产生错误的系统模块 ID
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Game|Error")
    int32 ModuleId = Game::ModuleId::Core;

    /**
     * @brief 模块内部自定义错误码（0 表示成功，非 0 表示特定错误）
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Game|Error")
    int32 ErrorCode = 0;

    /**
     * @brief 错误严重级别
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Game|Error")
    EGameErrorSeverity Severity = EGameErrorSeverity::Success;

    /**
     * @brief 人类可读错误详细说明
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Game|Error")
    FString Message;

    FGameError() = default;

    /**
     * @brief 包含详细说明的便捷构造函数（模块 ID 默认为 Core，错误码为 OperationFailed，级别为 Error）
     * @param InMessage 详细描述文案
     */
    explicit FGameError(FString InMessage)
        : ModuleId(Game::ModuleId::Core)
        , ErrorCode(Game::CommonErrorCodes::OperationFailed)
        , Severity(EGameErrorSeverity::Error)
        , Message(MoveTemp(InMessage)) {
    }

    /**
     * @brief 包含字符串字面量的便捷构造函数
     * @param InMessage 描述字符串字面量
     */
    explicit FGameError(const TCHAR* InMessage)
        : ModuleId(Game::ModuleId::Core)
        , ErrorCode(Game::CommonErrorCodes::OperationFailed)
        , Severity(EGameErrorSeverity::Error)
        , Message(InMessage) {
    }

    /**
     * @brief 完整参数构造函数
     * @param InModuleId 系统模块 ID
     * @param InErrorCode 模块错误码
     * @param InSeverity 严重级别
     * @param InMessage 详细描述文案
     */
    FGameError(int32 InModuleId, int32 InErrorCode, EGameErrorSeverity InSeverity, FString InMessage)
        : ModuleId(InModuleId)
        , ErrorCode(InErrorCode)
        , Severity(InSeverity)
        , Message(MoveTemp(InMessage)) {
    }

    /**
     * @brief 快速构造成功实例
     * @return 成功态 FGameError
     */
    [[nodiscard]] static FGameError Ok() noexcept {
        return FGameError(Game::ModuleId::Core, 0, EGameErrorSeverity::Success, FString());
    }

    /**
     * @brief 快速构造标准错误实例（文案在前，严重级别默认 Error）
     * @param InModuleId 产生错误的模块 ID
     * @param InErrorCode 错误码
     * @param InMessage 详细描述文案
     * @param InSeverity 严重级别（默认 Error）
     * @return 错误实例
     */
    [[nodiscard]] static FGameError Make(
        int32 InModuleId,
        int32 InErrorCode,
        FString InMessage,
        EGameErrorSeverity InSeverity = EGameErrorSeverity::Error
    ) {
        return FGameError(InModuleId, InErrorCode, InSeverity, MoveTemp(InMessage));
    }

    /**
     * @brief 检查当前是否为成功态
     * @return 成功返回 true
     */
    [[nodiscard]] bool IsOk() const noexcept {
        return Severity == EGameErrorSeverity::Success && ErrorCode == 0;
    }

    /**
     * @brief 检查当前是否为错误态
     * @return 存在错误返回 true
     */
    [[nodiscard]] bool IsError() const noexcept {
        return !IsOk();
    }

    /**
     * @brief 检查当前是否为致命级错误
     * @return 致命级返回 true
     */
    [[nodiscard]] bool IsCritical() const noexcept {
        return Severity == EGameErrorSeverity::Critical;
    }

    /**
     * @brief 追加调用链上下文说明并返回更新后的错误对象（支持链式错误传播追加上下文）
     * @param InContext 当前层级上下文说明视图
     * @return 附加了上下文说明的错误实例
     */
    [[nodiscard]] FGameError WithContext(FStringView InContext) const & {
        FGameError Updated = *this;
        if (!InContext.IsEmpty()) {
            AppendContextInPlace(Updated.Message, InContext);
        }
        return Updated;
    }

    /**
     * @brief 移动追加调用链上下文说明（右值版本，原地追加复用字符串缓冲区）
     * @param InContext 当前层级上下文说明视图
     * @return 附加了上下文说明的原错误实例右值
     */
    [[nodiscard]] FGameError WithContext(FStringView InContext) && {
        if (!InContext.IsEmpty()) {
            AppendContextInPlace(Message, InContext);
        }
        return MoveTemp(*this);
    }

    /**
     * @brief 格式化为可打印中文诊断字符串
     * @return 中文格式化诊断文本
     */
    [[nodiscard]] FString ToString() const {
        return FString::Printf(
            TEXT("[模块:%s(%d) 错误码:%d 级别:%s] %s"),
            Game::Private::GetModuleDisplayName(ModuleId),
            ModuleId,
            ErrorCode,
            Game::Private::GetSeverityDisplayName(Severity),
            *Message
        );
    }

    bool operator==(const FGameError& Other) const = default;

private:
    /**
     * @brief 原地向目标文本缓冲区追加上下文说明（避免中间格式化字符串分配）
     * @param InOutMessage 目标消息缓冲区
     * @param InContext 上下文文本视图
     */
    static void AppendContextInPlace(FString& InOutMessage, FStringView InContext) {
        if (InOutMessage.IsEmpty()) {
            InOutMessage.Append(InContext);
            return;
        }
        InOutMessage.Reserve(InOutMessage.Len() + 3 + InContext.Len());
        InOutMessage.Append(TEXT(" ["));
        InOutMessage.Append(InContext);
        InOutMessage.AppendChar(TEXT(']'));
    }
};
