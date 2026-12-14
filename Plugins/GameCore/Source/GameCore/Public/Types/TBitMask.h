/**
 * @file TBitMask.h
 * @brief 强类型枚举紧凑位掩码集合模板（带编译期与运行期越界移位防护）
 */

#pragma once

#include "CoreMinimal.h"

#include <bit>
#include <type_traits>

/**
 * @brief 强类型枚举紧凑位掩码集合（基于 0 起始的位索引映射至底层二进制比特位）
 *
 * 契约约定：
 * - 构造函数与 Set/Clear/Has/Toggle 接收的 TEnum 实参代表【位索引（Bit Index，如 0, 1, 2...）】；
 * - 内部自动将位索引映射为 (1 << BitIndex) 单比特掩码；
 * - 若需直接从原生二进制掩码（Bit Pattern，如 0x01, 0x02, 0x04）初始化，请统一使用 FromRawMask 工厂方法。
 *
 * @tparam TEnum 枚举类型
 */
template <typename TEnum>
class TBitMask {
    static_assert(std::is_enum_v<TEnum>, "TBitMask 仅支持枚举类型");

private:
    enum class ERawMaskTag : uint8 { Tag };

public:
    using FUnderlying = std::underlying_type_t<TEnum>;
    using FUnsignedUnderlying = std::make_unsigned_t<FUnderlying>;

    static constexpr size_t BitWidth = sizeof(FUnderlying) * 8;

public:
    /**
     * @brief 默认构造函数：所有标记位清零
     */
    constexpr TBitMask() noexcept
        : RawMask(0) {
    }

    /**
     * @brief 构造函数：基于单枚举位索引初始化（越界位自动忽略为 0）
     * @param InBit 初始枚举位索引
     */
    constexpr explicit TBitMask(TEnum InBit) noexcept
        : RawMask(MakeSingleBitMask(InBit)) {
    }

    /**
     * @brief 检查是否包含指定枚举标记位
     * @param InBit 目标枚举位索引
     * @return 包含返回 true；枚举位越界时返回 false
     */
    [[nodiscard]] constexpr bool Has(TEnum InBit) const noexcept {
        return (RawMask & MakeSingleBitMask(InBit)) != 0;
    }

    /**
     * @brief 启用指定枚举标记位（越界位安全忽略）
     * @param InBit 目标枚举位索引
     * @return 自身引用
     */
    constexpr TBitMask& Set(TEnum InBit) noexcept {
        RawMask = static_cast<FUnderlying>(RawMask | MakeSingleBitMask(InBit));
        return *this;
    }

    /**
     * @brief 清除指定枚举标记位（越界位安全忽略）
     * @param InBit 目标枚举位索引
     * @return 自身引用
     */
    constexpr TBitMask& Clear(TEnum InBit) noexcept {
        RawMask = static_cast<FUnderlying>(RawMask & static_cast<FUnderlying>(~MakeSingleBitMask(InBit)));
        return *this;
    }

    /**
     * @brief 翻转指定枚举标记位（越界位安全忽略）
     * @param InBit 目标枚举位索引
     * @return 自身引用
     */
    constexpr TBitMask& Toggle(TEnum InBit) noexcept {
        RawMask = static_cast<FUnderlying>(RawMask ^ MakeSingleBitMask(InBit));
        return *this;
    }

    /**
     * @brief 检查是否包含另一个掩码中的任意标记位
     * @param Other 另一掩码
     * @return 存在交集返回 true
     */
    [[nodiscard]] constexpr bool HasAny(const TBitMask& Other) const noexcept {
        return (RawMask & Other.RawMask) != 0;
    }

    /**
     * @brief 检查是否包含另一个掩码中的全部标记位
     * @param Other 另一掩码
     * @return 完全包含返回 true
     */
    [[nodiscard]] constexpr bool HasAll(const TBitMask& Other) const noexcept {
        return (RawMask & Other.RawMask) == Other.RawMask;
    }

    /**
     * @brief 检查是否完全不包含另一个掩码中的任何标记位
     * @param Other 另一掩码
     * @return 无任何交集返回 true
     */
    [[nodiscard]] constexpr bool HasNone(const TBitMask& Other) const noexcept {
        return (RawMask & Other.RawMask) == 0;
    }

    /**
     * @brief 统计当前已启用的比特位数量（POPCNT）
     * @return 已置位比特数
     */
    [[nodiscard]] constexpr int32 CountBits() const noexcept {
        return std::popcount(static_cast<FUnsignedUnderlying>(RawMask));
    }

    /**
     * @brief 检查掩码是否全空
     * @return 全空返回 true
     */
    [[nodiscard]] constexpr bool IsEmpty() const noexcept {
        return RawMask == 0;
    }

    /**
     * @brief 布尔显式转换操作符（至少包含一位返回 true）
     * @return 非空返回 true
     */
    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return !IsEmpty();
    }

    /**
     * @brief 清空所有标记位
     */
    constexpr void Clear() noexcept {
        RawMask = 0;
    }

    /**
     * @brief 获取底层原生掩码值
     * @return 原生掩码整数
     */
    [[nodiscard]] constexpr FUnderlying GetRawMask() const noexcept {
        return RawMask;
    }

    /**
     * @brief 相等性比较操作符
     * @param Other 另一位掩码
     * @return 底层位掩码完全一致返回 true
     */
    [[nodiscard]] constexpr bool operator==(const TBitMask& Other) const noexcept = default;

    /**
     * @brief 按位并集运算符
     * @param Other 另一掩码
     * @return 并集掩码
     */
    [[nodiscard]] constexpr TBitMask operator|(const TBitMask& Other) const noexcept {
        return FromRawMask(static_cast<FUnderlying>(RawMask | Other.RawMask));
    }

    /**
     * @brief 按位交集运算符
     * @param Other 另一掩码
     * @return 交集掩码
     */
    [[nodiscard]] constexpr TBitMask operator&(const TBitMask& Other) const noexcept {
        return FromRawMask(static_cast<FUnderlying>(RawMask & Other.RawMask));
    }

    /**
     * @brief 按位对称差（异或）运算符
     * @param Other 另一掩码
     * @return 异或掩码
     */
    [[nodiscard]] constexpr TBitMask operator^(const TBitMask& Other) const noexcept {
        return FromRawMask(static_cast<FUnderlying>(RawMask ^ Other.RawMask));
    }

    /**
     * @brief 按位差集运算符（从当前掩码中剔除 Other 中的所有比特位）
     * @param Other 待剔除的掩码
     * @return 差集掩码
     */
    [[nodiscard]] constexpr TBitMask operator-(const TBitMask& Other) const noexcept {
        return FromRawMask(static_cast<FUnderlying>(
            static_cast<FUnsignedUnderlying>(RawMask) & static_cast<FUnsignedUnderlying>(~static_cast<FUnsignedUnderlying>(Other.RawMask))
        ));
    }

    /**
     * @brief 复合按位或赋值运算符
     * @param Other 另一掩码
     * @return 自身引用
     */
    constexpr TBitMask& operator|=(const TBitMask& Other) noexcept {
        RawMask = static_cast<FUnderlying>(RawMask | Other.RawMask);
        return *this;
    }

    /**
     * @brief 复合按位与赋值运算符
     * @param Other 另一掩码
     * @return 自身引用
     */
    constexpr TBitMask& operator&=(const TBitMask& Other) noexcept {
        RawMask = static_cast<FUnderlying>(RawMask & Other.RawMask);
        return *this;
    }

    /**
     * @brief 复合按位异或赋值运算符
     * @param Other 另一掩码
     * @return 自身引用
     */
    constexpr TBitMask& operator^=(const TBitMask& Other) noexcept {
        RawMask = static_cast<FUnderlying>(RawMask ^ Other.RawMask);
        return *this;
    }

    /**
     * @brief 复合按位差集赋值运算符
     * @param Other 待剔除的掩码
     * @return 自身引用
     */
    constexpr TBitMask& operator-=(const TBitMask& Other) noexcept {
        *this = (*this - Other);
        return *this;
    }

    /**
     * @brief 按位取反运算符
     * @return 取反掩码
     */
    [[nodiscard]] constexpr TBitMask operator~() const noexcept {
        return FromRawMask(static_cast<FUnderlying>(~static_cast<FUnsignedUnderlying>(RawMask)));
    }

    /**
     * @brief 序列化至归档流
     * @param Ar 归档流引用
     * @param Mask 目标位掩码引用
     * @return 归档流引用
     */
    friend FArchive& operator<<(FArchive& Ar, TBitMask& Mask) {
        Ar << Mask.RawMask;
        return Ar;
    }

private:
    constexpr TBitMask(FUnderlying InRawMask, ERawMaskTag) noexcept
        : RawMask(InRawMask) {
    }

    /**
     * @brief 将单个枚举位索引安全转换为底层单比特掩码（防止超过位宽的未定义移位行为）
     * @param InBit 枚举位索引
     * @return 有效位返回 (1 << InBit)，负数或 >= BitWidth 返回 0
     */
    [[nodiscard]] static constexpr FUnderlying MakeSingleBitMask(TEnum InBit) noexcept {
        const FUnderlying RawIndex = static_cast<FUnderlying>(InBit);
        if constexpr (std::is_signed_v<FUnderlying>) {
            if (RawIndex < 0) {
                return 0;
            }
        }
        const size_t BitIndex = static_cast<size_t>(RawIndex);
        if (BitIndex >= BitWidth) {
            return 0;
        }
        return static_cast<FUnderlying>(static_cast<FUnsignedUnderlying>(1) << BitIndex);
    }

public:
    /**
     * @brief 工厂方法：基于原始二进制位掩码创建（直接包装底层二进制掩码）
     * @param InRawMask 底层位掩码整数
     * @return 构造出的强类型位掩码实例
     */
    [[nodiscard]] static constexpr TBitMask FromRawMask(FUnderlying InRawMask) noexcept {
        return TBitMask(InRawMask, ERawMaskTag::Tag);
    }

private:
    FUnderlying RawMask;
};

/**
 * @brief 计算强类型位掩码哈希值（支持直接作为 TMap / TSet 键）
 * @tparam TEnum 关联强类型枚举
 * @param Mask 目标位掩码
 * @return 32 位哈希值
 */
template <typename TEnum>
[[nodiscard]] uint32 GetTypeHash(const TBitMask<TEnum>& Mask) noexcept {
    return GetTypeHash(Mask.GetRawMask());
}
