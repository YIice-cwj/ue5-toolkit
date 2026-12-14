/**
 * @file FObserverBase.cpp
 * @brief 统一监听基类实现：支持可选 Config 中心启停开关绑定与本地原子镜像
 */

#include "Listener/FObserverBase.h"

#include "Misc/StringBuilder.h"

#include "Config/FConfigRegistry.h"
#include "Listener/FObserverSubscription.h"
#include "Logging/GameCoreLog.h"

/**
 * @brief 构造监听基类并按需向 FConfigRegistry 注册启停开关配置键
 * @param InObserverName 监听器唯一名称
 * @param bInBindConfigSwitch 是否绑定全局 FConfigRegistry 开关
 */
FObserverBase::FObserverBase(const FName& InObserverName, bool bInBindConfigSwitch)
    : ObserverName(InObserverName)
    , EnableConfigKey(bInBindConfigSwitch ? BuildEnableConfigKey(InObserverName) : NAME_None)
    , bBindConfigSwitch(bInBindConfigSwitch)
    , CachedEnabledState(MakeShared<std::atomic<bool>, ESPMode::ThreadSafe>(true)) {
    ensureMsgf(!InObserverName.IsNone(), TEXT("FObserverBase 应使用非空的合法 ObserverName 构造。"));
    if (InObserverName.IsNone()) {
        GAMECORE_LOG(
            LogGameCoreListener,
            Warning,
            TEXT("【监听基类】检测到使用空名称构造观察者，将共享开关键 [%s]。"),
            *EnableConfigKey.ToString()
        );
    }

    if (!bBindConfigSwitch) {
        return;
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
 * @brief 析构函数：默认销毁并自动注销配置项监听守卫
 */
FObserverBase::~FObserverBase() = default;

/**
 * @brief 设置启停开关（同步更新本地原子镜像并按需写穿至 FConfigRegistry 对应键）
 * @param bInEnabled 目标启用状态
 */
void FObserverBase::SetEnabled(bool bInEnabled) {
    CachedEnabledState->store(bInEnabled, std::memory_order_release);
    if (bBindConfigSwitch) {
        (void)FConfigRegistry::Get().SetConfig<bool>(EnableConfigKey, bInEnabled);
    }
    GAMECORE_LOG(
        LogGameCoreListener,
        Verbose,
        TEXT("【监听基类】观察者 [%s] 启用状态变更为 %s。"),
        *ObserverName.ToString(),
        bInEnabled ? TEXT("启用") : TEXT("禁用")
    );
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
