/**
 * @file TGameInputLeaseToken.h
 * @brief 通用输入租约栈上值语义 RAII 令牌模板声明（零堆分配、只移禁拷、析构自动释放）
 */

#pragma once

#include "CoreMinimal.h"
#include "Core/GameInputTypes.h"
#include "UObject/WeakObjectPtrTemplates.h"

class UGameInputSubsystem;

namespace Game::Input::Detail {

GAMEINPUT_API void ReleaseLease(UGameInputSubsystem* Subsystem, FInputContextHandle Handle);
GAMEINPUT_API void ReleaseLease(UGameInputSubsystem* Subsystem, FInputLayerSuspendHandle Handle);
GAMEINPUT_API void ReleaseLease(UGameInputSubsystem* Subsystem, FInputModeHandle Handle);

[[nodiscard]] GAMEINPUT_API bool IsLeaseActive(const UGameInputSubsystem* Subsystem, FInputContextHandle Handle) noexcept;
[[nodiscard]] GAMEINPUT_API bool IsLeaseActive(const UGameInputSubsystem* Subsystem, FInputLayerSuspendHandle Handle) noexcept;
[[nodiscard]] GAMEINPUT_API bool IsLeaseActive(const UGameInputSubsystem* Subsystem, FInputModeHandle Handle) noexcept;

}  // namespace Game::Input::Detail

/**
 * @brief 通用输入租约栈上 RAII 令牌模板
 * @tparam THandle 强类型 64 位代际句柄类型
 */
template <typename THandle>
class TGameInputLeaseToken {
public:
    /**
     * @brief 默认构造处于已释放空状态的令牌
     */
    TGameInputLeaseToken() noexcept = default;

    TGameInputLeaseToken(const TGameInputLeaseToken&) = delete;
    TGameInputLeaseToken& operator=(const TGameInputLeaseToken&) = delete;

    /**
     * @brief 移动构造函数（接管租约所有权并置空源令牌）
     * @param Other 源令牌
     */
    TGameInputLeaseToken(TGameInputLeaseToken&& Other) noexcept {
        TakeOwnershipFrom(MoveTemp(Other));
    }

    /**
     * @brief 移动赋值运算符（先释放自身既有租约，再接管源令牌）
     * @param Other 源令牌
     * @return 自身引用
     */
    TGameInputLeaseToken& operator=(TGameInputLeaseToken&& Other) noexcept {
        if (this != &Other) {
            Release();
            TakeOwnershipFrom(MoveTemp(Other));
        }
        return *this;
    }

    /**
     * @brief 析构函数：若仍持有未释放租约则自动归还子系统
     */
    ~TGameInputLeaseToken() {
        Release();
    }

    /**
     * @brief 显式幂等释放当前输入租约
     */
    void Release() {
        if (!Handle.IsValid()) {
            return;
        }

        const THandle HandleToRelease = Handle;
        Handle.Reset();
        if (UGameInputSubsystem* Subsystem = SubsystemWeak.Get()) {
            Game::Input::Detail::ReleaseLease(Subsystem, HandleToRelease);
        }
        SubsystemWeak.Reset();
    }

    /**
     * @brief 查询本地是否已被显式释放、默认构造或被移动转移
     * @return 本地已释放返回 true
     */
    [[nodiscard]] bool IsReleased() const noexcept {
        return !Handle.IsValid();
    }

    /**
     * @brief 查询该令牌对应租约在子系统中是否仍然活跃有效
     * @return 子系统存活且租约有效返回 true
     */
    [[nodiscard]] bool IsValid() const noexcept {
        if (!Handle.IsValid()) {
            return false;
        }

        const UGameInputSubsystem* Subsystem = SubsystemWeak.Get();
        return Subsystem != nullptr && Game::Input::Detail::IsLeaseActive(Subsystem, Handle);
    }

    /**
     * @brief 布尔显式转换操作符（等价于 IsValid()）
     * @return 活跃有效返回 true
     */
    [[nodiscard]] explicit operator bool() const noexcept {
        return IsValid();
    }

    /**
     * @brief 获取底层 64 位强类型代际句柄
     * @return 租约句柄
     */
    [[nodiscard]] THandle GetHandle() const noexcept {
        return Handle;
    }

private:
    friend class UGameInputSubsystem;

    TGameInputLeaseToken(UGameInputSubsystem* InSubsystem, THandle InHandle) noexcept
        : SubsystemWeak(InSubsystem)
        , Handle(InHandle) {
    }

    void TakeOwnershipFrom(TGameInputLeaseToken&& Other) noexcept {
        SubsystemWeak = Other.SubsystemWeak;
        Handle = Other.Handle;
        Other.SubsystemWeak.Reset();
        Other.Handle.Reset();
    }

private:
    TWeakObjectPtr<UGameInputSubsystem> SubsystemWeak;
    THandle Handle;
};

/**
 * @brief 输入上下文租约 RAII 令牌（栈上值语义，析构自动释放对应 IMC 租约）
 */
using FInputContextToken = TGameInputLeaseToken<FInputContextHandle>;

/**
 * @brief 层屏障挂起 RAII 令牌（析构或 Release 后无损恢复被屏蔽的低层 IMC）
 */
using FInputLayerSuspendToken = TGameInputLeaseToken<FInputLayerSuspendHandle>;

/**
 * @brief 输入模式租约 RAII 令牌（栈上值语义，只移禁拷，析构自动释放并触发重新仲裁）
 */
using FInputModeToken = TGameInputLeaseToken<FInputModeHandle>;
