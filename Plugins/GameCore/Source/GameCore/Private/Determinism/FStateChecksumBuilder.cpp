/**
 * @file FStateChecksumBuilder.cpp
 * @brief FStateChecksumBuilder 增量状态校验器实现（跨平台 UTF-8 与 4 类非有限浮点哨兵）
 */

#include "Determinism/FStateChecksumBuilder.h"

#include "Misc/Char.h"
#include "Misc/StringBuilder.h"

namespace {

static constexpr uint64 GInitialHashSeed = 0x9E3779B97F4A7C15ULL;
static constexpr uint64 GFloatNaNSentinel = 0x7FF8000000000001ULL;
static constexpr uint64 GFloatPosInfSentinel = 0x7FF8000000000002ULL;
static constexpr uint64 GFloatNegInfSentinel = 0x7FF8000000000003ULL;
static constexpr uint64 GFloatScaleOverflowSentinel = 0x7FF8000000000004ULL;
static constexpr double GMaxSafeInt64Double = 9223372036854774784.0;

/**
 * @brief 执行 MurmurHash3 64 位终态雪崩位混合
 * @param Value 输入 64 位整数
 * @return 雪崩混合后的 64 位散列值
 */
[[nodiscard]] constexpr uint64 Mix64(uint64 Value) noexcept {
    Value ^= Value >> 33;
    Value *= 0xff51afd7ed558ccdULL;
    Value ^= Value >> 33;
    Value *= 0xc4ceb9fe1a85ec53ULL;
    Value ^= Value >> 33;
    return Value;
}

/**
 * @brief 将任意实数区分 NaN / +Inf / -Inf / 缩放溢出 后统一量化为跨平台一致的 64 位编码
 * @param Value 输入双精度实数值
 * @param SafePrecision 已校验的有限正量化精度
 * @return 量化整数编码或对应异常哨兵常量
 */
[[nodiscard]] inline uint64 QuantizeRealSafe(double Value, double SafePrecision) noexcept {
    if (FMath::IsNaN(Value)) {
        return GFloatNaNSentinel;
    }
    if (!FMath::IsFinite(Value)) {
        return (Value > 0.0) ? GFloatPosInfSentinel : GFloatNegInfSentinel;
    }
    const double Scaled = Value / SafePrecision;
    if (!FMath::IsFinite(Scaled)) {
        return GFloatScaleOverflowSentinel;
    }
    const double Clamped = FMath::Clamp(Scaled, -GMaxSafeInt64Double, GMaxSafeInt64Double);
    return static_cast<uint64>(FMath::RoundToInt64(Clamped));
}

/**
 * @brief 分块流式字节混入累加器（跨块边界保持与整块 AddBytes 严格位一致，零堆分配）
 */
struct FByteStreamHasher {
    uint64& HashState;
    uint64 PendingWord = 0ULL;
    size_t PendingBytes = 0;

    /**
     * @brief 向流式哈希器喂入一段连续字节切片
     * @param Data 字节流首地址
     * @param Size 字节长度
     */
    void Feed(const uint8* Data, size_t Size) noexcept {
        size_t Offset = 0;
        if (PendingBytes > 0) {
            while (PendingBytes < sizeof(uint64) && Offset < Size) {
                PendingWord |= static_cast<uint64>(Data[Offset]) << (PendingBytes * 8U);
                ++PendingBytes;
                ++Offset;
            }
            if (PendingBytes == sizeof(uint64)) {
                HashState = Mix64(HashState ^ (PendingWord * 0x9E3779B97F4A7C15ULL));
                PendingWord = 0ULL;
                PendingBytes = 0;
            }
        }

        while (Offset + sizeof(uint64) <= Size) {
            uint64 Word = 0ULL;
            FMemory::Memcpy(&Word, Data + Offset, sizeof(uint64));
#if !PLATFORM_LITTLE_ENDIAN
            Word = BYTESWAP_ORDER64(Word);
#endif
            HashState = Mix64(HashState ^ (Word * 0x9E3779B97F4A7C15ULL));
            Offset += sizeof(uint64);
        }

        while (Offset < Size) {
            PendingWord |= static_cast<uint64>(Data[Offset]) << (PendingBytes * 8U);
            ++PendingBytes;
            ++Offset;
        }
    }

    /**
     * @brief 冲刷末尾不足 8 字节的尾帧（附带长度折叠防止扩展碰撞）
     */
    void Finish() noexcept {
        if (PendingBytes > 0) {
            const uint64 TailWord = PendingWord ^ (static_cast<uint64>(PendingBytes) << 56U);
            HashState = Mix64(HashState ^ (TailWord * 0x100000001b3ULL));
            PendingWord = 0ULL;
            PendingBytes = 0;
        }
    }
};

}  // namespace

/**
 * @brief 构造函数：初始化哈希种子
 */
FStateChecksumBuilder::FStateChecksumBuilder() noexcept
    : HashState(GInitialHashSeed) {
}

/**
 * @brief 注入布尔值
 * @param bValue 输入布尔值
 */
void FStateChecksumBuilder::AddBool(bool bValue) noexcept {
    AddUInt32(bValue ? 1U : 0U);
}

/**
 * @brief 注入 32 位有符号整数
 * @param Value 输入数值
 */
void FStateChecksumBuilder::AddInt32(int32 Value) noexcept {
    AddUInt32(static_cast<uint32>(Value));
}

/**
 * @brief 注入 64 位有符号整数
 * @param Value 输入数值
 */
void FStateChecksumBuilder::AddInt64(int64 Value) noexcept {
    AddUInt64(static_cast<uint64>(Value));
}

/**
 * @brief 注入 32 位无符号整数
 * @param Value 输入数值
 */
void FStateChecksumBuilder::AddUInt32(uint32 Value) noexcept {
    HashState = Mix64(HashState ^ (static_cast<uint64>(Value) * 0x517cc1b727220a95ULL));
}

/**
 * @brief 注入 64 位无符号整数
 * @param Value 输入数值
 */
void FStateChecksumBuilder::AddUInt64(uint64 Value) noexcept {
    HashState = Mix64(HashState ^ (Value * 0x9E3779B97F4A7C15ULL));
}

/**
 * @brief 注入字符串视图（固定编码为跨平台位一致的 UTF-8 字节流，先混入字节长度定界帧再混入内容）
 * @param Str 输入字符串视图
 */
void FStateChecksumBuilder::AddString(FStringView Str) noexcept {
    if (Str.IsEmpty()) {
        AddInt32(0);
        return;
    }

    const int32 Utf8ByteLen = FPlatformString::ConvertedLength<UTF8CHAR>(Str.GetData(), Str.Len());
    AddInt32(Utf8ByteLen);
    if (Utf8ByteLen <= 0) {
        return;
    }

    constexpr int32 MaxChunkChars = 64;
    constexpr int32 StackBufferBytes = 264;
    UTF8CHAR StackBuffer[StackBufferBytes];
    FByteStreamHasher StreamHasher{HashState};

    int32 CharOffset = 0;
    const int32 TotalChars = Str.Len();
    while (CharOffset < TotalChars) {
        int32 ChunkChars = FMath::Min(TotalChars - CharOffset, MaxChunkChars);
        if (CharOffset + ChunkChars < TotalChars && StringConv::IsHighSurrogate(Str[CharOffset + ChunkChars - 1])) {
            ++ChunkChars;
        }
        const int32 ChunkBytes = FPlatformString::ConvertedLength<UTF8CHAR>(Str.GetData() + CharOffset, ChunkChars);
        if (ChunkBytes > 0) {
            FPlatformString::Convert(StackBuffer, ChunkBytes, Str.GetData() + CharOffset, ChunkChars);
            StreamHasher.Feed(reinterpret_cast<const uint8*>(StackBuffer), static_cast<size_t>(ChunkBytes));
        }
        CharOffset += ChunkChars;
    }
    StreamHasher.Finish();
}

/**
 * @brief 注入 FName（使用栈上 TStringBuilder 原地归一化为小写再按 UTF-8 注入，消除各端大小写与索引差异）
 * @param Name 输入 FName
 */
void FStateChecksumBuilder::AddName(const FName& Name) noexcept {
    TStringBuilder<NAME_SIZE> NameBuilder;
    Name.AppendString(NameBuilder);
    for (TCHAR& Ch : MakeArrayView(NameBuilder.GetData(), NameBuilder.Len())) {
        Ch = FChar::ToLower(Ch);
    }
    AddString(NameBuilder.ToView());
}

/**
 * @brief 注入按指定精度量化截断的单精度浮点数
 * @param Value 输入浮点数
 * @param Precision 量化精度
 */
void FStateChecksumBuilder::AddFloatQuantized(float Value, float Precision) noexcept {
    const double SafePrecision = (FMath::IsFinite(Precision) && Precision > 1e-7f)
        ? static_cast<double>(Precision)
        : 0.001;
    AddUInt64(QuantizeRealSafe(static_cast<double>(Value), SafePrecision));
}

/**
 * @brief 注入按指定精度量化截断的双精度浮点数
 * @param Value 输入双精度浮点数
 * @param Precision 量化精度
 */
void FStateChecksumBuilder::AddDoubleQuantized(double Value, double Precision) noexcept {
    const double SafePrecision = (FMath::IsFinite(Precision) && Precision > 1e-12) ? Precision : 0.001;
    AddUInt64(QuantizeRealSafe(Value, SafePrecision));
}

/**
 * @brief 注入按指定精度量化截断的三维空间向量
 * @param Vec 输入三维向量
 * @param Precision 量化精度
 */
void FStateChecksumBuilder::AddVectorQuantized(const FVector& Vec, double Precision) noexcept {
    AddDoubleQuantized(Vec.X, Precision);
    AddDoubleQuantized(Vec.Y, Precision);
    AddDoubleQuantized(Vec.Z, Precision);
}

/**
 * @brief 注入原生二进制连续字节流（按 8 字节小端定序批量混入 + 尾字节长度帧折叠，跨架构位一致且零对齐 UB）
 * @param Data 字节流首地址
 * @param Size 字节数
 */
void FStateChecksumBuilder::AddBytes(const void* Data, size_t Size) noexcept {
    if (Data == nullptr || Size == 0) {
        return;
    }

    FByteStreamHasher StreamHasher{HashState};
    StreamHasher.Feed(static_cast<const uint8*>(Data), Size);
    StreamHasher.Finish();
}

/**
 * @brief 计算并输出最终的 64 位确定性状态哈希码
 * @return 最终校验码
 */
uint64 FStateChecksumBuilder::Finalize() const noexcept {
    return Mix64(HashState);
}

/**
 * @brief 重置哈希状态机以供复用
 */
void FStateChecksumBuilder::Reset() noexcept {
    HashState = GInitialHashSeed;
}
