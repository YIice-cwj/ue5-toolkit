/**
 * @file FObserverBase.cpp
 * @brief 统一监听基类实现：以配置中心作为启停开关唯一真源
 */

#include "Listener/FObserverBase.h"

#include "Config/FConfigRegistry.h"
#include "Listener/FObserverSubscription.h"
#include "Logging/GameCoreLog.h"
#include "Misc/StringBuilder.h"

/**
 * @brief 构造监听基类并注册启停开关配置键，Config 为启用状态唯一真源
 * @param InObserverName 监听器唯一名称
 */
FObserverBase::FObserverBase(const FName& InObserverName)
    : ObserverName(InObserverName)
    , EnableConfigKey(BuildEnableConfigKey(InObserverName))
    , CachedEnabledState(MakeShared<std::atomic<bool>, ESPMode::ThreadSafe>(true)) {
    ensureMsgf(!InObserverName.IsNone(), TEXT("FObserverBase 应使用非空的合法 ObserverName 构造。"));
    if (InObserverName.IsNone()) {
        GAMECORE_LOG(LogGameCoreListener, Warning, TEXT("【监听基类】检测到使用空名称构造观察者，将共享开关键 [%s]。"), *EnableConfigKey.ToString());
    }

    FConfigRegistry& Registry = FConfigRegistry::Get();
    Registry.RegisterConfig<bool>(EnableConfigKey, true);

    TWeakPtr<std::atomic<bool>, ESPMode::ThreadSafe> WeakEnabledState = CachedEnabledState;
    EnableWatchSubscription = Registry.WatchConfig<bool>(
        EnableConfigKey,
        [WeakEnabledState](const bool& bNewEnabled) {
            if (TSharedPtr<std::atomic<bool>, ESPMode::ThreadSafe> Pinned = WeakEnabledState.Pin()) {
                Pinned->store(bNewEnabled, std::memory_order_release);
            }
        }
    );

    CachedEnabledState->store(Registry.GetConfig<bool>(EnableConfigKey, true), std::memory_order_release);
}

/**
 * @brief 析构函数：自动注销配置项监听守卫
 */
FObserverBase::~FObserverBase() {
    if (EnableWatchSubscription.IsValid()) {
        EnableWatchSubscription.Reset();
    }
}

/**
 * @brief 设置启停开关（同步写穿至 FConfigRegistry 对应键）
 * @param bInEnabled 目标启用状态
 */
void FObserverBase::SetEnabled(bool bInEnabled) {
    CachedEnabledState->store(bInEnabled, std::memory_order_release);
    (void)FConfigRegistry::Get().SetConfig<bool>(EnableConfigKey, bInEnabled);
}

/**
 * @brief 根据名称生成标准开关键（Listener.{Name}.Enabled）
 * @param InObserverName 监听器名称
 * @return 格式化后的完整配置键
 */
FName FObserverBase::BuildEnableConfigKey(const FName& InObserverName) {
    TStringBuilder<128> KeyBuilder;
    KeyBuilder.Append(TEXT("Listener."));
    InObserverName.AppendString(KeyBuilder);
    KeyBuilder.Append(TEXT(".Enabled"));
    return FName(KeyBuilder.ToView());
}
