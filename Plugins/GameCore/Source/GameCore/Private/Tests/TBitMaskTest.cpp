/**
 * @file TBitMaskTest.cpp
 * @brief TBitMask 强类型枚举紧凑位掩码单元测试（含窄整数位运算、集合差与置位计数）
 */

#include "Types/TBitMask.h"

#if WITH_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"

namespace {

enum class ETestMask32Bits : uint32 {
    Visibility = 0,
    Collision = 1,
    Audio = 2,
    Effects = 3,
    Combat = 4,
};

enum class ETestMask8Bits : uint8 {
    Bit0 = 0,
    Bit3 = 3,
    Bit7 = 7,
};

enum class ETestMask16Bits : uint16 {
    Low = 1,
    High = 15,
};

enum class ETestSignedMask32Bits : int32 {
    Negative = -1,
    Bit0 = 0,
    Bit2 = 2,
};

} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FTBitMaskOperationsAndNarrowTypesTest,
    "Game.Core.Types.BitMask.OperationsAndNarrowTypes",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 TBitMask 集合运算、operator-/operator-=、CountBits、operator bool 与窄整数枚举安全转型
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FTBitMaskOperationsAndNarrowTypesTest::RunTest([[maybe_unused]] const FString& Parameters) {
    TBitMask<ETestMask32Bits> Mask;
    TestTrue(TEXT("默认构造掩码为空"), Mask.IsEmpty());
    TestFalse(TEXT("默认构造 operator bool 为 false"), static_cast<bool>(Mask));
    TestEqual(TEXT("默认 CountBits 为 0"), Mask.CountBits(), 0u);
    TestEqual(TEXT("默认原生掩码为 0"), Mask.GetRawMask(), 0u);

    Mask.Set(ETestMask32Bits::Visibility).Set(ETestMask32Bits::Combat);
    TestTrue(TEXT("非空 operator bool 为 true"), static_cast<bool>(Mask));
    TestEqual(TEXT("CountBits 精确为 2"), Mask.CountBits(), 2u);
    TestTrue(TEXT("包含 Visibility"), Mask.Has(ETestMask32Bits::Visibility));
    TestTrue(TEXT("包含 Combat"), Mask.Has(ETestMask32Bits::Combat));
    TestFalse(TEXT("未包含 Audio"), Mask.Has(ETestMask32Bits::Audio));

    Mask.Toggle(ETestMask32Bits::Visibility);
    TestFalse(TEXT("Toggle 清除 Visibility"), Mask.Has(ETestMask32Bits::Visibility));
    Mask.Clear(ETestMask32Bits::Combat);
    TestTrue(TEXT("清除全部后恢复为空"), Mask.IsEmpty());

    const TBitMask<ETestMask32Bits> MaskA =
        TBitMask<ETestMask32Bits>(ETestMask32Bits::Collision) | TBitMask<ETestMask32Bits>(ETestMask32Bits::Audio);
    const TBitMask<ETestMask32Bits> MaskB =
        TBitMask<ETestMask32Bits>(ETestMask32Bits::Audio) | TBitMask<ETestMask32Bits>(ETestMask32Bits::Effects);

    TestTrue(TEXT("HasAny 交集成立"), MaskA.HasAny(MaskB));
    TestFalse(TEXT("HasAll 非子集返回 false"), MaskA.HasAll(MaskB));
    TestFalse(TEXT("HasNone 有交集返回 false"), MaskA.HasNone(MaskB));
    TestTrue(TEXT("HasAll 自身成立"), MaskA.HasAll(MaskA));

    const TBitMask<ETestMask32Bits> DiffMask = MaskA - MaskB;
    TestTrue(TEXT("差集保留 Collision"), DiffMask.Has(ETestMask32Bits::Collision));
    TestFalse(TEXT("差集剔除共有位 Audio"), DiffMask.Has(ETestMask32Bits::Audio));

    TBitMask<ETestMask32Bits> MutableDiff = MaskA;
    MutableDiff -= TBitMask<ETestMask32Bits>(ETestMask32Bits::Collision);
    TestFalse(TEXT("operator-= 剔除 Collision"), MutableDiff.Has(ETestMask32Bits::Collision));
    TestTrue(TEXT("operator-= 保留 Audio"), MutableDiff.Has(ETestMask32Bits::Audio));

    const TBitMask<ETestMask32Bits> FromZero = TBitMask<ETestMask32Bits>(ETestMask32Bits::Visibility) | (MaskA & MaskB);
    TestTrue(TEXT("并交组合包含 Visibility 与 Audio"), FromZero.Has(ETestMask32Bits::Visibility) && FromZero.Has(ETestMask32Bits::Audio));

    const TBitMask<ETestMask32Bits> OutOfRangeMask(static_cast<ETestMask32Bits>(64));
    TestTrue(TEXT("越界枚举位构造安全忽略"), OutOfRangeMask.IsEmpty());
    TestFalse(TEXT("越界枚举位 Has 返回 false"), MaskA.Has(static_cast<ETestMask32Bits>(64)));

    const auto RawMask = TBitMask<ETestMask32Bits>::FromRawMask(static_cast<uint32>((1u << 1) | (1u << 3)));
    TestTrue(TEXT("FromRawMask 包含 Collision 与 Effects"), RawMask.Has(ETestMask32Bits::Collision) && RawMask.Has(ETestMask32Bits::Effects));

    TBitMask<ETestMask8Bits> Narrow8A(ETestMask8Bits::Bit0);
    TBitMask<ETestMask8Bits> Narrow8B(ETestMask8Bits::Bit7);
    const TBitMask<ETestMask8Bits> Narrow8Combined = (Narrow8A | Narrow8B) ^ TBitMask<ETestMask8Bits>(ETestMask8Bits::Bit3);
    TestEqual(TEXT("8位枚举组合 CountBits 精确为 3"), Narrow8Combined.CountBits(), 3u);
    TestEqual(TEXT("8位枚举底层掩码精确为 0x89"), Narrow8Combined.GetRawMask(), static_cast<uint8>(0x89));

    const TBitMask<ETestMask16Bits> Narrow16 =
        TBitMask<ETestMask16Bits>(ETestMask16Bits::Low) | TBitMask<ETestMask16Bits>(ETestMask16Bits::High);
    TestEqual(TEXT("16位枚举高位与低位合并精确为 0x8002"), Narrow16.GetRawMask(), static_cast<uint16>(0x8002u));

    TMap<TBitMask<ETestMask32Bits>, FString> Map;
    Map.Add(MaskA, TEXT("MaskA"));
    TestEqual(TEXT("TBitMask 作为 TMap 键可精确命中"), Map.FindChecked(MaskA), FString(TEXT("MaskA")));

    TBitMask<ETestMask32Bits> OpMask(ETestMask32Bits::Visibility);
    OpMask |= TBitMask<ETestMask32Bits>(ETestMask32Bits::Audio);
    TestTrue(TEXT("operator|= 生效"), OpMask.Has(ETestMask32Bits::Visibility) && OpMask.Has(ETestMask32Bits::Audio));
    OpMask &= TBitMask<ETestMask32Bits>(ETestMask32Bits::Audio);
    TestFalse(TEXT("operator&= 剔除非交集位"), OpMask.Has(ETestMask32Bits::Visibility));
    TestTrue(TEXT("operator&= 保留交集位"), OpMask.Has(ETestMask32Bits::Audio));
    OpMask ^= TBitMask<ETestMask32Bits>(ETestMask32Bits::Audio);
    TestTrue(TEXT("operator^= 异或归零"), OpMask.IsEmpty());

    OpMask.Set(ETestMask32Bits::Combat);
    const TBitMask<ETestMask32Bits> InvertedMask = ~OpMask;
    TestFalse(TEXT("operator~ 取反清除原有位"), InvertedMask.Has(ETestMask32Bits::Combat));
    TestTrue(TEXT("operator~ 取反置位未设位"), InvertedMask.Has(ETestMask32Bits::Visibility));
    OpMask.Clear();
    TestTrue(TEXT("0 参 Clear() 清空全部比特位"), OpMask.IsEmpty());

    TBitMask<ETestSignedMask32Bits> SignedMask(ETestSignedMask32Bits::Negative);
    TestTrue(TEXT("有符号底层负枚举索引安全忽略为空"), SignedMask.IsEmpty());
    SignedMask.Set(ETestSignedMask32Bits::Bit2);
    TestTrue(TEXT("有符号底层正常位 Bit2 有效"), SignedMask.Has(ETestSignedMask32Bits::Bit2));

    TBitMask<ETestMask32Bits> SerializedMask = RawMask;
    TArray<uint8> Bytes;
    FMemoryWriter Writer(Bytes);
    Writer << SerializedMask;
    TBitMask<ETestMask32Bits> DeserializedMask;
    FMemoryReader Reader(Bytes);
    Reader << DeserializedMask;
    TestEqual(TEXT("FArchive 序列化/反序列化保持掩码完全一致"), DeserializedMask, SerializedMask);

    return true;
}

#endif // WITH_AUTOMATION_TESTS
