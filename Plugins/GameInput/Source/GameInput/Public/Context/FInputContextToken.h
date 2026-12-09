/**
 * @file FInputContextToken.h
 * @brief IMC 租约与层屏障屏蔽 RAII 令牌声明（零堆分配、只移禁拷、析构自动释放）
 */

#pragma once

#include "CoreMinimal.h"
#include "Core/GameInputTypes.h"
#include "UObject/WeakObjectPtrTemplates.h"

class UGameInputSubsystem;

/**
 * @brief 输入上下文租约 RAII 令牌（栈上值语义，析构自动释放对应 IMC 租约）
 */
class GAMEINPUT_API FInputContextToken {
public:
    /**
     * @brief 默认构造处于已释放空状态的令牌
     */
    FInputContextToken() noexcept = default;

    FInputContextToken(const FInputContextToken&) = delete;
    FInputContextToken& operator=(const FInputContextToken&) = delete;

    /**
     * @brief 移动构造函数（接管租约所有权并重置源令牌为空状态）
     * @param Other 源令牌
     */
    FInputContextToken(FInputContextToken&& Other) noexcept;

    /**
     * @brief 移动赋值运算符（先释放自身既有租约，再接管源令牌）
     * @param Other 源令牌
     * @return 自身引用
     */
    FInputContextToken& operator=(FInputContextToken&& Other) noexcept;

    /**
     * @brief 析构函数：若仍持有未释放租约则自动归还子系统
     */
    ~FInputContextToken();

    /**
     * @brief 显式幂等释放当前上下文租约
     */
    void Release();

    /**
     * @brief 查询本地是否已被释放、默认构造或被移动转移
     * @return 本地已释放返回 true
     */
    [[nodiscard]] bool IsReleased() const noexcept {
        return bReleased;
    }

    /**
     * @brief 查询该令牌对应租约在子系统中是否仍然活跃有效
     * @return 子系统存活且租约有效返回 true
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
     * @brief 获取底层 64 位上下文租约句柄
     * @return 强类型句柄
     */
    [[nodiscard]] FInputContextHandle GetHandle() const noexcept {
        return Handle;
    }

private:
    friend class UGameInputSubsystem;

    /**
     * @brief 仅供 UGameInputSubsystem 构造有效租约令牌的内部构造函数
     * @param InSubsystem 所属子系统指针
     * @param InHandle 租约句柄
     */
    FInputContextToken(UGameInputSubsystem* InSubsystem, FInputContextHandle InHandle) noexcept;

    /**
     * @brief 从右值源令牌接管成员并置空源令牌
     * @param Other 源令牌
     */
    void TakeOwnershipFrom(FInputContextToken&& Other) noexcept;

private:
    TWeakObjectPtr<UGameInputSubsystem> SubsystemWeak;
    FInputContextHandle Handle;
    bool bReleased = true;
};

/**
 * @brief 层屏障挂起 RAII 令牌（析构或 Release 后无损恢复被屏蔽的低层 IMC）
 */
class GAMEINPUT_API FInputLayerSuspendToken {
public:
    /**
     * @brief 默认构造处于已释放空状态的屏蔽令牌
     */
    FInputLayerSuspendToken() noexcept = default;

    FInputLayerSuspendToken(const FInputLayerSuspendToken&) = delete;
    FInputLayerSuspendToken& operator=(const FInputLayerSuspendToken&) = delete;

    /**
     * @brief 移动构造函数
     * @param Other 源屏蔽令牌
     */
    FInputLayerSuspendToken(FInputLayerSuspendToken&& Other) noexcept;

    /**
     * @brief 移动赋值运算符
     * @param Other 源屏蔽令牌
     * @return 自身引用
     */
    FInputLayerSuspendToken& operator=(FInputLayerSuspendToken&& Other) noexcept;

    /**
     * @brief 析构函数：自动解除该层屏障屏蔽
     */
    ~FInputLayerSuspendToken();

    /**
     * @brief 显式幂等解除层屏障屏蔽
     */
    void Release();

    /**
     * @brief 查询本地是否已释放
     * @return 本地已释放返回 true
     */
    [[nodiscard]] bool IsReleased() const noexcept {
        return bReleased;
    }

    /**
     * @brief 查询该层屏障句柄在子系统中是否仍然活跃
     * @return 子系统存活且屏障有效返回 true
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
     * @brief 获取底层 64 位层屏障代际句柄
     * @return 层屏障句柄
     */
    [[nodiscard]] FInputLayerSuspendHandle GetHandle() const noexcept {
        return Handle;
    }

private:
    friend class UGameInputSubsystem;

    /**
     * @brief 仅供 UGameInputSubsystem 构造有效屏蔽令牌的内部构造函数
     * @param InSubsystem 所属子系统指针
     * @param InHandle 层屏障句柄
     */
    FInputLayerSuspendToken(UGameInputSubsystem* InSubsystem, FInputLayerSuspendHandle InHandle) noexcept;

    /**
     * @brief 从右值源令牌接管成员并置空源令牌
     * @param Other 源令牌
     */
    void TakeOwnershipFrom(FInputLayerSuspendToken&& Other) noexcept;

private:
    TWeakObjectPtr<UGameInputSubsystem> SubsystemWeak;
    FInputLayerSuspendHandle Handle;
    bool bReleased = true;
};
