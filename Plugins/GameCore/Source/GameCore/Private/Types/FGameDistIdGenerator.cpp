/**
 * @file FGameDistIdGenerator.cpp
 * @brief 64 位分布式单调递增雪花唯一 ID 生成器实现
 */

#include "Types/FGameDistIdGenerator.h"

#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Logging/GameCoreLog.h"
#include "Misc/DateTime.h"
#include "Misc/ScopeLock.h"

namespace {

/**
 * @brief 将外部传入的节点编号收敛至 10 位有效区间并在越界截断时输出警告
 * @param InNodeId 外部传入的节点编号
 * @return 收敛后的 10 位节点编号
 */
uint16 SanitizeNodeId(uint16 InNodeId) noexcept {
    if (InNodeId > FGameDistId::MaxNodeId) {
        GAMECORE_LOG(
            LogGameCore,
            Warning,
            TEXT("【分布式ID】节点编号 %u 超出 10 位上限 %u，已按掩码截断为 %u。"),
            InNodeId,
            FGameDistId::MaxNodeId,
            static_cast<uint16>(InNodeId & FGameDistId::MaxNodeId)
        );
    }
    return static_cast<uint16>(InNodeId & FGameDistId::MaxNodeId);
}

}  // namespace

/**
 * @brief 构造函数：初始化节点与自定义纪元
 * @param InNodeId 节点编号
 * @param InCustomEpoch 自定义基准纪元 Unix 毫秒时间戳
 */
FGameDistIdGenerator::FGameDistIdGenerator(uint16 InNodeId, int64 InCustomEpoch) noexcept
    : CustomEpoch(InCustomEpoch)
    , NodeId(SanitizeNodeId(InNodeId)) {
}

/**
 * @brief 初始化或重新配置生成器节点与基准纪元
 * @param InNodeId 节点编号
 * @param InCustomEpoch 自定义基准纪元 Unix 毫秒时间戳
 */
void FGameDistIdGenerator::Initialize(uint16 InNodeId, int64 InCustomEpoch) noexcept {
    FScopeLock Lock(&GeneratorLock);
    CustomEpoch = InCustomEpoch;
    NodeId = SanitizeNodeId(InNodeId);
    Sequence = 0;
    LastTimestampDelta = -1;
}

/**
 * @brief 注入自定义毫秒时钟源（供确定性测试覆盖序号溢出与时钟回拨分支，传空闭包恢复系统 UTC 时钟）
 * @param InClockSource 返回绝对 Unix 毫秒时间戳的回调
 */
void FGameDistIdGenerator::SetClockSource(FClockSource InClockSource) {
    FScopeLock Lock(&GeneratorLock);
    CustomClockSource = MoveTemp(InClockSource);
}

/**
 * @brief 线程安全生成下一个全局单调递增唯一 ID（时钟停滞/回拨且单毫秒序号溢出时推进逻辑毫秒，绝不死锁）
 * @return 分布式唯一 ID（若时间戳为负或超出 41 位上限返回无效 ID）
 */
FGameDistId FGameDistIdGenerator::NextId() {
    FScopeLock Lock(&GeneratorLock);

    int64 CurrentDelta = GetCurrentTimeMs() - CustomEpoch;
    if (CurrentDelta < LastTimestampDelta) {
        const int64 DriftMs = LastTimestampDelta - CurrentDelta;
        GAMECORE_LOG(
            LogGameCore,
            Warning,
            TEXT("【分布式ID】检测到时钟回拨：回拨量=%lld ms，上次相对时间戳=%lld ms，当前=%lld ms"),
            DriftMs,
            LastTimestampDelta,
            CurrentDelta
        );
        if (DriftMs <= 5) {
            if (!CustomClockSource) {
                const double DeadlineSeconds = FPlatformTime::Seconds() + static_cast<double>(DriftMs + 2) * 0.001;
                while (CurrentDelta < LastTimestampDelta && FPlatformTime::Seconds() < DeadlineSeconds) {
                    FPlatformProcess::Yield();
                    CurrentDelta = GetCurrentTimeMs() - CustomEpoch;
                }
            } else {
                for (int32 Spin = 0; Spin < MaxWaitSpins && CurrentDelta < LastTimestampDelta; ++Spin) {
                    FPlatformProcess::Yield();
                    CurrentDelta = GetCurrentTimeMs() - CustomEpoch;
                }
            }
        }
        if (CurrentDelta < LastTimestampDelta) {
            CurrentDelta = LastTimestampDelta;
        }
    }

    if (CurrentDelta < 0 || static_cast<uint64>(CurrentDelta) > FGameDistId::MaxTimestampDelta) {
        GAMECORE_LOG(
            LogGameCore,
            Error,
            TEXT("【分布式ID】相对时间戳 %lld ms 超出 41 位有效区间 [0, %llu]，生成无效 ID。"),
            CurrentDelta,
            FGameDistId::MaxTimestampDelta
        );
        return FGameDistId(0ULL);
    }

    uint16 NextSequence = (CurrentDelta == 0 && NodeId == 0) ? 1U : 0U;
    if (CurrentDelta == LastTimestampDelta) {
        NextSequence = static_cast<uint16>((Sequence + 1U) & FGameDistId::MaxSequence);
        if (NextSequence == 0) {
            CurrentDelta = WaitUntilNextMillis(LastTimestampDelta);
            if (static_cast<uint64>(CurrentDelta) > FGameDistId::MaxTimestampDelta) {
                GAMECORE_LOG(
                    LogGameCore,
                    Error,
                    TEXT("【分布式ID】推进后相对时间戳 %lld ms 耗尽 41 位上限 %llu，生成无效 ID。"),
                    CurrentDelta,
                    FGameDistId::MaxTimestampDelta
                );
                return FGameDistId(0ULL);
            }
        }
    }

    Sequence = NextSequence;
    LastTimestampDelta = CurrentDelta;
    return FGameDistId::FromParts(CurrentDelta, NodeId, Sequence);
}

/**
 * @brief 查询当前分配的节点编号
 * @return 节点编号
 */
uint16 FGameDistIdGenerator::GetNodeId() const noexcept {
    FScopeLock Lock(&GeneratorLock);
    return NodeId;
}

/**
 * @brief 查询当前采用的基准纪元
 * @return 基准纪元毫秒数
 */
int64 FGameDistIdGenerator::GetCustomEpoch() const noexcept {
    FScopeLock Lock(&GeneratorLock);
    return CustomEpoch;
}

/**
 * @brief 获取全局默认单例生成器引用
 * @return 全局单例引用
 */
FGameDistIdGenerator& FGameDistIdGenerator::Get() {
    static FGameDistIdGenerator Instance;
    return Instance;
}

/**
 * @brief 获取当前系统或注入时钟源的 Unix 毫秒时间戳
 * @return 绝对 Unix 毫秒时间戳
 */
int64 FGameDistIdGenerator::GetCurrentTimeMs() const {
    if (CustomClockSource) {
        return CustomClockSource();
    }
    const FDateTime Now = FDateTime::UtcNow();
    return Now.ToUnixTimestamp() * 1000LL + Now.GetMillisecond();
}

/**
 * @brief 等待推进至下一毫秒以解决序号溢出（若物理时钟在预算内未推进或处于测试停滞期则推进逻辑毫秒）
 * @param InLastTimestamp 上次发生溢出的时间戳相对值
 * @return 推进后的新时间戳相对值
 */
int64 FGameDistIdGenerator::WaitUntilNextMillis(int64 InLastTimestamp) const {
    int64 Timestamp = GetCurrentTimeMs() - CustomEpoch;
    if (!CustomClockSource) {
        const double DeadlineSeconds = FPlatformTime::Seconds() + 0.002;
        while (Timestamp <= InLastTimestamp && FPlatformTime::Seconds() < DeadlineSeconds) {
            FPlatformProcess::Yield();
            Timestamp = GetCurrentTimeMs() - CustomEpoch;
        }
    } else {
        for (int32 Spin = 0; Spin < MaxWaitSpins && Timestamp <= InLastTimestamp; ++Spin) {
            FPlatformProcess::Yield();
            Timestamp = GetCurrentTimeMs() - CustomEpoch;
        }
    }
    if (Timestamp <= InLastTimestamp) {
        Timestamp = InLastTimestamp + 1LL;
        GAMECORE_LOG(
            LogGameCore,
            Warning,
            TEXT("【分布式ID】单毫秒序号耗尽且物理时钟未推进，已借用逻辑毫秒至 %lld ms。"),
            Timestamp
        );
    }
    return Timestamp;
}
