/**
 * @file FThrottledTickHandle.cpp
 * @brief 节流心跳任务操作句柄实现
 */

#include "Async/FThrottledTickHandle.h"
#include "Async/UThrottledTickerSubsystem.h"

/**
 * @brief 从所属节流子系统中注销当前心跳任务并重置句柄 ID
 * @return 注销成功返回 true
 */
bool FThrottledTickHandle::Unregister() {
    const uint64 OldId = HandleId;
    HandleId = 0ULL;
    UThrottledTickerSubsystem* Subsystem = SubsystemWeak.Get();
    SubsystemWeak.Reset();
    if (OldId != 0ULL && Subsystem != nullptr) {
        return Subsystem->GetScheduler().UnregisterTick(OldId);
    }
    return false;
}

/**
 * @brief 动态调整当前句柄绑定的预设节流频率档位
 * @param NewRate 新预设频率档位
 * @return 调整成功返回 true
 */
bool FThrottledTickHandle::SetRate(EThrottledRate NewRate) {
    if (UThrottledTickerSubsystem* Subsystem = SubsystemWeak.Get()) {
        return Subsystem->GetScheduler().SetTickInterval(
            HandleId,
            FThrottledTickScheduler::RateToIntervalSeconds(NewRate)
        );
    }
    return false;
}

/**
 * @brief 动态调整当前句柄绑定的自定义秒级心跳间隔
 * @param NewIntervalSeconds 新间隔秒数
 * @return 调整成功返回 true
 */
bool FThrottledTickHandle::SetInterval(float NewIntervalSeconds) {
    if (UThrottledTickerSubsystem* Subsystem = SubsystemWeak.Get()) {
        return Subsystem->GetScheduler().SetTickInterval(HandleId, NewIntervalSeconds);
    }
    return false;
}

/**
 * @brief 查询当前句柄对应的心跳任务是否仍处于活跃注册态
 * @return 活跃返回 true
 */
bool FThrottledTickHandle::IsActive() const {
    if (HandleId == 0ULL) {
        return false;
    }
    if (const UThrottledTickerSubsystem* Subsystem = SubsystemWeak.Get()) {
        return Subsystem->GetScheduler().IsTickActive(HandleId);
    }
    return false;
}

/**
 * @brief 构造绑定节流子系统与句柄 ID 的节流心跳句柄
 * @param InSubsystem 所属节流子系统指针
 * @param InHandleId 分配的句柄 ID
 */
FThrottledTickHandle::FThrottledTickHandle(UThrottledTickerSubsystem* InSubsystem, uint64 InHandleId) noexcept
    : SubsystemWeak(InSubsystem)
    , HandleId(InHandleId) {
}
