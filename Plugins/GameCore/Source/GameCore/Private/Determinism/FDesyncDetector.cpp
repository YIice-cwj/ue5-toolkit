/**
 * @file FDesyncDetector.cpp
 * @brief FDesyncDetector 双端联机与回放状态分叉探测器实现
 */

#include "Determinism/FDesyncDetector.h"
#include "Logging/GameCoreLog.h"

/**
 * @brief 记录本地指定帧计算出的状态校验码
 * @param Frame 仿真帧序号
 * @param Checksum 本地校验码
 */
void FDesyncDetector::RecordLocalChecksum(uint64 Frame, uint64 Checksum) noexcept {
    const uint32 Slot = static_cast<uint32>(Frame & Mask);
    History[Slot].Frame = Frame;
    History[Slot].Checksum = Checksum;
    History[Slot].bValid = true;
}

/**
 * @brief 校验远端传入的帧校验码，发现分叉时记录错误日志并触发委托
 * @param Frame 远端帧序号
 * @param RemoteChecksum 远端校验码
 * @param OutReport 校验报告输出
 * @return 未分叉且校验成功返回 true
 */
bool FDesyncDetector::VerifyRemoteChecksum(uint64 Frame, uint64 RemoteChecksum, FDesyncReport& OutReport) {
    OutReport.Frame = Frame;
    OutReport.RemoteChecksum = RemoteChecksum;

    const uint32 Slot = static_cast<uint32>(Frame & Mask);
    if (!History[Slot].bValid || History[Slot].Frame != Frame) {
        OutReport.LocalChecksum = 0ULL;
        OutReport.bDiverged = false;
        return false;
    }

    OutReport.LocalChecksum = History[Slot].Checksum;
    if (History[Slot].Checksum == RemoteChecksum) {
        OutReport.bDiverged = false;
        return true;
    }

    OutReport.bDiverged = true;
    GAMECORE_LOG(
        LogGameCoreDeterminism,
        Error,
        TEXT("【Determinism】检测到帧状态校验分叉 Frame=%llu Local=0x%016llX Remote=0x%016llX。"),
        Frame,
        OutReport.LocalChecksum,
        RemoteChecksum
    );
    OnDesyncDetectedDelegate.ExecuteIfBound(OutReport);
    return false;
}

/**
 * @brief 使指定帧序号之后的未来预测校验记录失效（配合回滚重算清理陈旧校验码）
 * @param MaxValidFrame 保留的最大有效帧序号（严格大于此帧号的记录将被置为无效）
 */
void FDesyncDetector::InvalidateAfterFrame(uint64 MaxValidFrame) noexcept {
    uint32 InvalidatedCount = 0;
    for (uint32 Index = 0; Index < HistoryCapacity; ++Index) {
        if (History[Index].bValid && History[Index].Frame > MaxValidFrame) {
            History[Index].bValid = false;
            ++InvalidatedCount;
        }
    }
    if (InvalidatedCount > 0) {
        GAMECORE_LOG(LogGameCoreDeterminism, Verbose, TEXT("【Determinism】FDesyncDetector::InvalidateAfterFrame 清理 %u 个未来校验槽位（MaxValidFrame=%llu）。"), InvalidatedCount, MaxValidFrame);
    }
}

/**
 * @brief 清空所有历史快照记录
 */
void FDesyncDetector::Reset() noexcept {
    for (uint32 Index = 0; Index < HistoryCapacity; ++Index) {
        History[Index].bValid = false;
    }
    GAMECORE_LOG(LogGameCoreDeterminism, Verbose, TEXT("【Determinism】FDesyncDetector::Reset 已清空全部分叉校验历史。"));
}

/**
 * @brief 绑定状态分叉报警回调
 * @param InCallback 回调委托
 */
void FDesyncDetector::SetDesyncCallback(FOnDesyncDetected InCallback) {
    OnDesyncDetectedDelegate = MoveTemp(InCallback);
}

/**
 * @brief 检查本地历史记录中是否存在指定帧的记录
 * @param Frame 目标帧序号
 * @return 存在有效记录返回 true
 */
bool FDesyncDetector::HasFrame(uint64 Frame) const noexcept {
    const uint32 Slot = static_cast<uint32>(Frame & Mask);
    return History[Slot].bValid && History[Slot].Frame == Frame;
}

/**
 * @brief 按帧序号提取已记录的本地状态校验码
 * @param Frame 目标帧序号
 * @param OutChecksum 输出校验码
 * @return 存在有效记录返回 true
 */
bool FDesyncDetector::GetLocalChecksum(uint64 Frame, uint64& OutChecksum) const noexcept {
    const uint32 Slot = static_cast<uint32>(Frame & Mask);
    if (History[Slot].bValid && History[Slot].Frame == Frame) {
        OutChecksum = History[Slot].Checksum;
        return true;
    }
    return false;
}
