/**
 * @file FObserverBase.h
 * @brief 统一监听基类（非模板）：名称 + 可选 Config 启停开关绑定 + 本地原子镜像 + 版本号
 */

#pragma once

#include "CoreMinimal.h"
#include "Templates/SharedPointer.h"

#include <atomic>

class FObserverSubscription;

/**
 * @brief 统一监听基类（以 FConfigRegistry 为启停开关真源，头文件零 Config 耦合）
 */
class GAMECORE_API FObserverBase {
public:
    /**
     * @brief 构造监听基类（可选向 FConfigRegistry 注册启停开关配置键；动态短期观察者可传 false 避免全局配置键膨胀）
     * @param InObserverName 监听器唯一名称
     * @param bInBindConfigSwitch 是否绑定全局 FConfigRegistry 开关（默认 true）
     */
    explicit FObserverBase(const FName& InObserverName, bool bInBindConfigSwitch = true);

    /**
     * @brief 虚析构
     */
    virtual ~FObserverBase();
    FObserverBase(const FObserverBase&) = delete;
    FObserverBase& operator=(const FObserverBase&) = delete;
    FObserverBase(FObserverBase&&) = delete;
    FObserverBase& operator=(FObserverBase&&) = delete;

    /**
     * @brief 获取监听器名称
     * @return 监听器名称
     */
    [[nodiscard]] FName GetObserverName() const noexcept {
        return ObserverName;
    }

    /**
     * @brief 设置启停开关（写穿至 FConfigRegistry 对应键并同步本地原子镜像）
     * @param bInEnabled 目标启用状态
     */
    void SetEnabled(bool bInEnabled);

    /**
     * @brief 查询当前启用状态（由本地原子镜像提供零锁热路径读取，通过 WatchConfig 与 FConfigRegistry 实时同步）
     * @return 启用返回 true，禁用返回 false
     */
    [[nodiscard]] bool IsEnabled() const noexcept {
        return CachedEnabledState->load(std::memory_order_acquire);
    }

    /**
     * @brief 获取观察者当前版本号
     * @return 自 0 开始、每次启用状态下的值提交递增的版本号
     */
    [[nodiscard]] uint32 GetVersion() const noexcept {
        return Version.load(std::memory_order_acquire);
    }

protected:
    /**
     * @brief 获取内部版本号原子计数器引用（供子类在写锁内部同步推进版本号，保序与值提交原子绑定）
     * @return 版本号原子计数器引用
     */
    [[nodiscard]] std::atomic<uint32>& GetVersionCounter() noexcept {
        return Version;
    }

private:
    /**
     * @brief 根据名称生成标准开关键（Listener.{Name}.Enabled）
     * @param InObserverName 监听器名称
     * @return 格式化后的完整配置键
     */
    static FName BuildEnableConfigKey(const FName& InObserverName);

private:
    FName ObserverName;
    FName EnableConfigKey;
    bool bBindConfigSwitch = true;
    TSharedPtr<FObserverSubscription> EnableWatchSubscription;
    TSharedRef<std::atomic<bool>, ESPMode::ThreadSafe> CachedEnabledState;
    std::atomic<uint32> Version{0};
};
