/**
 * @file FGameDistId.h
 * @brief 64 位分布式单调递增雪花唯一 ID 值类型原语（雪崩散列 · 字符串双向序列化 · 绝对零堆分配）
 */

#pragma once

#include "CoreMinimal.h"
#include "Containers/StringView.h"

#include <compare>

#include "Types/GameHashUtils.h"
#include "Types/GameIdParseUtils.h"

/**
 * @brief 64 位紧凑分布式全局唯一标识符（雪花算法原语）
 * 布局：[1-bit 保留位] + [41-bit 相对毫秒时间戳] + [10-bit 节点标识] + [12-bit 递增序号]
 */
struct GAMECORE_API FGameDistId {
public:
    static constexpr uint8 SequenceBits = 12;
    static constexpr uint8 NodeIdBits = 10;
    static constexpr uint8 TimestampBits = 41;

    static constexpr uint16 MaxSequence = (1U << SequenceBits) - 1U;
    static constexpr uint16 MaxNodeId = (1U << NodeIdBits) - 1U;
    static constexpr uint64 MaxTimestampDelta = (1ULL << TimestampBits) - 1ULL;

    static constexpr uint8 NodeIdShift = SequenceBits;
    static constexpr uint8 TimestampShift = SequenceBits + NodeIdBits;

public:
    constexpr FGameDistId() noexcept = default;

    /**
     * @brief 由 64 位原始无符号整数直接构造标识符
     * @param InRawValue 原始数值
     */
    constexpr explicit FGameDistId(uint64 InRawValue) noexcept
        : RawValue(InRawValue) {
    }

    /**
     * @brief 判定标识符是否有效（非 0 即为有效）
     * @return 有效返回 true
     */
    [[nodiscard]] constexpr bool IsValid() const noexcept {
        return RawValue != 0;
    }

    /**
     * @brief 布尔显式类型转换操作符
     * @return 有效返回 true
     */
    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return IsValid();
    }

    /**
     * @brief 获取底层 64 位整数值（与 FGameLocalId::GetValue 对称统一）
     * @return 64 位整数值
     */
    [[nodiscard]] constexpr uint64 GetValue() const noexcept {
        return RawValue;
    }

    /**
     * @brief 提取节点标识位段
     * @return 10 位节点编号 [0, 1023]
     */
    [[nodiscard]] constexpr uint16 GetNodeId() const noexcept {
        return static_cast<uint16>((RawValue >> NodeIdShift) & MaxNodeId);
    }

    /**
     * @brief 提取毫秒内自增序号位段
     * @return 12 位序号 [0, 4095]
     */
    [[nodiscard]] constexpr uint16 GetSequence() const noexcept {
        return static_cast<uint16>(RawValue & MaxSequence);
    }

    /**
     * @brief 提取相对于纪元的相对毫秒偏移量（严格掩码 41 位，忽略最高保留位）
     * @return 41 位相对毫秒数
     */
    [[nodiscard]] constexpr int64 GetTimestampDelta() const noexcept {
        return static_cast<int64>((RawValue >> TimestampShift) & MaxTimestampDelta);
    }

    /**
     * @brief 基于基准纪元反解真实 Unix 毫秒时间戳
     * @param CustomEpochMs 基准纪元 Unix 毫秒时间戳
     * @return 绝对 Unix 毫秒时间戳
     */
    [[nodiscard]] constexpr int64 GetTimestampMilliseconds(int64 CustomEpochMs) const noexcept {
        return CustomEpochMs + GetTimestampDelta();
    }

    /**
     * @brief 转换为易读十进制字符串
     * @return 数字格式化字符串
     */
    [[nodiscard]] FString ToString() const {
        return FString::Printf(TEXT("%llu"), RawValue);
    }

    /**
     * @brief 转换为十六进制字符串格式
     * @return 十六进制字符串（带 0x 前缀，16 位对齐）
     */
    [[nodiscard]] FString ToHex() const {
        return FString::Printf(TEXT("0x%016llX"), RawValue);
    }

    /**
     * @brief 相等性比较操作符
     * @param Other 待比较分布式 ID
     * @return 原始值相等返回 true
     */
    [[nodiscard]] constexpr bool operator==(const FGameDistId& Other) const noexcept = default;

    /**
     * @brief 三路比较操作符
     * @param Other 待比较分布式 ID
     * @return 原始 64 位无符号值比较结果
     */
    [[nodiscard]] constexpr auto operator<=>(const FGameDistId& Other) const noexcept = default;

    /**
     * @brief 从字符串（十进制或 0x 前缀十六进制）解析唯一 ID
     * @param InStr 待解析字符串切片
     * @param OutId 传出标识符引用
     * @return 解析成功返回 true
     */
    [[nodiscard]] static bool FromString(FStringView InStr, FGameDistId& OutId) noexcept {
        uint64 Parsed = 0;
        if (Game::Private::ParseUInt64FromView(InStr, Parsed)) {
            OutId = FGameDistId(Parsed);
            return true;
        }
        return false;
    }

    /**
     * @brief 从各组成位段合成标识符（TimestampDelta 越界返回无效 ID；NodeId 与 Sequence 超出位宽按低位掩码截断）
     * @param TimestampDelta 相对纪元的毫秒数 [0, 2^41 - 1]
     * @param NodeId 节点编号 [0, 1023]
     * @param Sequence 毫秒内序号 [0, 4095]
     * @return 构造出的分布式标识符
     */
    [[nodiscard]] static constexpr FGameDistId FromParts(int64 TimestampDelta, uint16 NodeId, uint16 Sequence) noexcept {
        if (TimestampDelta < 0 || static_cast<uint64>(TimestampDelta) > MaxTimestampDelta) {
            return FGameDistId(0ULL);
        }
        const uint64 T = static_cast<uint64>(TimestampDelta) << TimestampShift;
        const uint64 N = static_cast<uint64>(NodeId & MaxNodeId) << NodeIdShift;
        const uint64 S = static_cast<uint64>(Sequence & MaxSequence);
        return FGameDistId(T | N | S);
    }

    /**
     * @brief 雪崩散列计算函数（彻底消除序号聚集对 TMap / TSet 的性能退化）
     * @param InId 目标 ID
     * @return 均匀分布的 32 位哈希码
     */
    friend uint32 GetTypeHash(const FGameDistId& InId) noexcept {
        return Game::Hash::Hash64To32(InId.RawValue);
    }

    /**
     * @brief 序列化至归档流
     * @param Ar 归档流引用
     * @param InId 目标 ID 引用
     * @return 归档流引用
     */
    friend FArchive& operator<<(FArchive& Ar, FGameDistId& InId) {
        Ar << InId.RawValue;
        return Ar;
    }

    /**
     * @brief 引擎 LexToString 支持
     * @param InId 目标 ID
     * @return 格式化字符串
     */
    friend FString LexToString(const FGameDistId& InId) {
        return InId.ToString();
    }

    /**
     * @brief 引擎 LexFromString 支持
     * @param OutId 传出 ID
     * @param Buffer 字符串缓冲区
     * @return 成功解析返回 true
     */
    friend bool LexFromString(FGameDistId& OutId, const TCHAR* Buffer) noexcept {
        if (Buffer == nullptr) {
            return false;
        }
        return FromString(FStringView(Buffer), OutId);
    }

private:
    /**
     * @brief 64 位紧凑雪花算法编码原值
     */
    uint64 RawValue = 0;
};
