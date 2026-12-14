/**
 * @file TWorldScopedRegistry.h
 * @brief 统一的 PIE 多世界隔离单例生命周期管理模板（仅供 GameCore 内部注册表/总线/定位器复用）
 */

#pragma once

#include "CoreMinimal.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/ScopeRWLock.h"
#include "UObject/ObjectKey.h"

namespace Game::Core::Private {

/**
 * @brief 统一的 PIE 世界隔离单例注册管理器模板
 * @tparam TRegistry 被管理的服务/注册表/总线类型（需默认可构造）
 * @tparam TTraits 世界生命周期钩子与日志回调策略类型
 */
template <typename TRegistry, typename TTraits>
class TWorldScopedRegistry {
public:
    TWorldScopedRegistry() = default;
    ~TWorldScopedRegistry() = default;

    TWorldScopedRegistry(const TWorldScopedRegistry&) = delete;
    TWorldScopedRegistry& operator=(const TWorldScopedRegistry&) = delete;
    TWorldScopedRegistry(TWorldScopedRegistry&&) = delete;
    TWorldScopedRegistry& operator=(TWorldScopedRegistry&&) = delete;

    /**
     * @brief 获取按 World 上下文隔离的共享引用（上下文为空或世界正销毁时回退至全局根实例）
     * @param WorldContextObject 世界上下文对象指针
     * @return 对应共享实例引用
     */
    [[nodiscard]] TSharedRef<TRegistry> GetShared(const UObject* WorldContextObject) {
        if (WorldContextObject == nullptr) {
            return GetGlobalShared();
        }

        const UWorld* World = GEngine
            ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull)
            : nullptr;
        if (!IsValid(World) || World->bIsTearingDown || World->HasAnyFlags(RF_BeginDestroyed | RF_FinishDestroyed)) {
            TTraits::LogWorldFallback(WorldContextObject);
            return GetGlobalShared();
        }

        const FObjectKey WorldKey(World);
        {
            FReadScopeLock ReadLock(WorldsLock);
            if (const TSharedRef<TRegistry>* Found = WorldInstances.Find(WorldKey)) {
                return *Found;
            }
        }

        TSharedRef<TRegistry> NewInstance = MakeShared<TRegistry>();
        TTraits::OnWorldInstanceCreated(*NewInstance, *GetGlobalShared());

        {
            FWriteScopeLock WriteLock(WorldsLock);
            if (const TSharedRef<TRegistry>* Found = WorldInstances.Find(WorldKey)) {
                return *Found;
            }
            EnsureWorldDestroyDelegateRegisteredLocked();
            WorldInstances.Add(WorldKey, NewInstance);
        }

        TTraits::LogWorldCreated(World->GetName());
        return NewInstance;
    }

    /**
     * @brief 在主线程幂等注册世界销毁自动回收委托
     */
    void InitializeWorldCleanup() {
        FWriteScopeLock WriteLock(WorldsLock);
        EnsureWorldDestroyDelegateRegisteredLocked();
    }

#if WITH_AUTOMATION_TESTS
    /**
     * @brief 清空全部已缓存的 PIE 世界隔离实例并触发安全清理钩子（专供自动化测试清理）
     */
    void ClearWorldInstancesForTesting() {
        TMap<FObjectKey, TSharedRef<TRegistry>> RetiredInstances;
        {
            FWriteScopeLock WriteLock(WorldsLock);
            RetiredInstances = MoveTemp(WorldInstances);
        }
        for (const TPair<FObjectKey, TSharedRef<TRegistry>>& Pair : RetiredInstances) {
            TTraits::OnWorldInstanceRetired(*Pair.Value);
        }
    }
#endif

    /**
     * @brief 模块关停时解绑全局委托、销毁所有 PIE 世界实例并清理全局根实例
     */
    void Shutdown() {
        FDelegateHandle HandleToRemove;
        TMap<FObjectKey, TSharedRef<TRegistry>> RetiredInstances;
        {
            FWriteScopeLock WriteLock(WorldsLock);
            HandleToRemove = WorldDestroyHandle;
            WorldDestroyHandle.Reset();
            RetiredInstances = MoveTemp(WorldInstances);
        }
        if (HandleToRemove.IsValid()) {
            FWorldDelegates::OnPreWorldFinishDestroy.Remove(HandleToRemove);
        }
        for (const TPair<FObjectKey, TSharedRef<TRegistry>>& Pair : RetiredInstances) {
            TTraits::OnWorldInstanceRetired(*Pair.Value);
        }
        TTraits::OnGlobalShutdown(*GetGlobalShared());
        TTraits::LogShutdown(RetiredInstances.Num());
    }

    /**
     * @brief 获取进程级全局根实例共享引用
     * @return 全局根实例共享引用
     */
    [[nodiscard]] static TSharedRef<TRegistry> GetGlobalShared() {
        static TSharedRef<TRegistry> GlobalInstance = MakeShared<TRegistry>();
        return GlobalInstance;
    }

private:
    /**
     * @brief 确保世界销毁清理委托已在主线程注册（调用前须持有 WorldsLock 写锁）
     */
    void EnsureWorldDestroyDelegateRegisteredLocked() {
        if (!WorldDestroyHandle.IsValid() && IsInGameThread()) {
            WorldDestroyHandle = FWorldDelegates::OnPreWorldFinishDestroy.AddLambda([this](UWorld* DyingWorld) {
                TSharedPtr<TRegistry> Retired;
                {
                    FWriteScopeLock CleanupLock(WorldsLock);
                    const FSetElementId FoundId = WorldInstances.FindId(FObjectKey(DyingWorld));
                    if (FoundId.IsValidId()) {
                        Retired = WorldInstances.Get(FoundId).Value;
                        WorldInstances.Remove(FoundId);
                    }
                }
                if (Retired.IsValid()) {
                    TTraits::OnWorldInstanceRetired(*Retired);
                    TTraits::LogWorldDestroyed(DyingWorld->GetName());
                }
            });
        }
    }

private:
    FRWLock WorldsLock;
    TMap<FObjectKey, TSharedRef<TRegistry>> WorldInstances;
    FDelegateHandle WorldDestroyHandle;
};

}  // namespace Game::Core::Private
