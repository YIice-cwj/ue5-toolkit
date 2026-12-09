/**
 * @file FInputModeToken.h
 * @brief 输入模式与光标仲裁租约 RAII 令牌声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Core/GameInputTypes.h"
#include "UObject/WeakObjectPtrTemplates.h"

class UGameInputSubsystem;

/**
 * @brief 输入模式租约 RAII 令牌（栈上值语义，只移禁拷，析构自动释放并触发重新仲裁）
 */
class GAMEINPUT_API FInputModeToken {
public:
    /**
     * @brief 默认构造处于已释放空状态的模式令牌
     */
    FInputModeToken() noexcept = default;

    FInputModeToken(const FInputModeToken&) = delete;
    FInputModeToken& operator=(const FInputModeToken&) = delete;

    /**
     * @brief 移动构造函数
     * @param Other 源模式令牌
     */
    FInputModeToken(FInputModeToken&& Other) noexcept;

    /**
     * @brief 移动赋值运算符
     * @param Other 源模式令牌
     * @return 自身引用
     */
    FInputModeToken& operator=(FInputModeToken&& Other) noexcept;

    /**
     * @brief 析构函数：自动释放当前模式租约并触发子系统重新仲裁
     */
    ~FInputModeToken();

    /**
     * @brief 显式幂等释放当前输入模式租约
     */
    void Release();

    /**
     * @brief 查询本地是否已被显式释放、默认构造或移动转移
     * @return 本地已释放返回 true
     */
    [[nodiscard]] bool IsReleased() const noexcept {
        return bReleased;
    }

    /**
     * @brief 查询该令牌对应模式租约在子系统中是否仍处于活跃有效状态
     * @return 子系统存活且模式租约有效返回 true
     */
    [[nodiscard]] bool IsValid() const noexcept;

    /**
     * @brief 布尔显式转换操作符（等价于 IsValid()）
     * @return 活跃有效返回 true
     */
    [[nodiscard]] explicit operator bool() const noexcept {
        return IsValid();
    }

    /**
     * @brief 获取底层 64 位输入模式租约句柄
     * @return 强类型模式句柄
     */
    [[nodiscard]] FInputModeHandle GetHandle() const noexcept {
        return Handle;
    }

private:
    friend class UGameInputSubsystem;

    /**
     * @brief 仅供 UGameInputSubsystem 构造有效模式令牌的内部构造函数
     * @param InSubsystem 所属子系统指针
     * @param InHandle 模式租约句柄
     */
    FInputModeToken(UGameInputSubsystem* InSubsystem, FInputModeHandle InHandle) noexcept;

    /**
     * @brief 从右值源令牌接管成员并置空源令牌
     * @param Other 源令牌
     */
    void TakeOwnershipFrom(FInputModeToken&& Other) noexcept;

private:
    TWeakObjectPtr<UGameInputSubsystem> SubsystemWeak;
    FInputModeHandle Handle;
    bool bReleased = true;
};
