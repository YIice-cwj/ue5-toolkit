/**
 * @file FGameQuantizationTest.cpp
 * @brief FGameQuantization 单元测试（浮点半精度、多位宽量化、欧拉角循环打包与 64 位向量打包）
 */

#include "Math/FGameQuantization.h"

#if WITH_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameQuantizationFloatAndRotatorTest,
    "Game.Core.Math.Quantization.FloatAndRotator",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 IEEE 754 半精度转换、8/16位范围量化与欧拉角紧凑打包
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameQuantizationFloatAndRotatorTest::RunTest([[maybe_unused]] const FString& Parameters) {
    const float TestValues[] = {0.0f, 1.0f, -1.0f, 0.5f, -0.25f, 128.5f};
    for (float Val : TestValues) {
        const uint16 HalfEncoded = FGameQuantization::FloatToHalf(Val);
        const float Restored = FGameQuantization::HalfToFloat(HalfEncoded);
        TestNearlyEqual(TEXT("半精度浮点往返转换一致"), Restored, Val, 0.01f);
    }

    const uint8 Q8Zero = FGameQuantization::QuantizeFloatToUint8(0.0f, 0.0f, 100.0f);
    const uint8 Q8Half = FGameQuantization::QuantizeFloatToUint8(50.0f, 0.0f, 100.0f);
    const uint8 Q8Full = FGameQuantization::QuantizeFloatToUint8(100.0f, 0.0f, 100.0f);
    TestEqual(TEXT("8位量化下限为 0"), Q8Zero, static_cast<uint8>(0));
    TestEqual(TEXT("8位量化中点为 128"), Q8Half, static_cast<uint8>(128));
    TestEqual(TEXT("8位量化上限为 255"), Q8Full, static_cast<uint8>(255));

    TestNearlyEqual(TEXT("8位还原浮点准确"), FGameQuantization::DequantizeUint8ToFloat(Q8Half, 0.0f, 100.0f), 50.0f, 0.5f);
    TestEqual(TEXT("非法范围直接安全返回 0"), FGameQuantization::QuantizeFloatToUint8(10.0f, 100.0f, 50.0f), static_cast<uint8>(0));

    const float NanVal = FMath::DegreesToRadians(NAN);
    TestEqual(TEXT("NaN 浮点量化直接安全返回 0"), FGameQuantization::QuantizeFloatToUint8(NanVal, 0.0f, 100.0f), static_cast<uint8>(0));
    TestEqual(TEXT("NaN 范围量化直接安全返回 0"), FGameQuantization::QuantizeFloatToUint8(10.0f, NanVal, 100.0f), static_cast<uint8>(0));
    TestNearlyEqual(TEXT("NaN 范围反量化直接安全返回默认下限"), FGameQuantization::DequantizeUint8ToFloat(128, NanVal, 100.0f), 0.0f, 0.001f);

    const uint16 Q16 = FGameQuantization::QuantizeFloatToUint16(250.0f, 0.0f, 1000.0f);
    TestNearlyEqual(TEXT("16位还原浮点误差小于 0.05"), FGameQuantization::DequantizeUint16ToFloat(Q16, 0.0f, 1000.0f), 250.0f, 0.05f);

    const uint16 PackedRot = FGameQuantization::PackYawPitch(90.0f, 45.0f);
    float RestoredYaw = 0.0f;
    float RestoredPitch = 0.0f;
    FGameQuantization::UnpackYawPitch(PackedRot, RestoredYaw, RestoredPitch);
    TestNearlyEqual(TEXT("偏航角还原误差在 1.5 度以内"), RestoredYaw, 90.0f, 1.5f);
    TestNearlyEqual(TEXT("俯仰角还原误差在 1.0 度以内"), RestoredPitch, 45.0f, 1.0f);

    const uint16 WrappedNeg180 = FGameQuantization::PackYawPitch(-180.0f, 0.0f);
    const uint16 WrappedPos180 = FGameQuantization::PackYawPitch(180.0f, 0.0f);
    TestEqual(TEXT("256 桶循环映射使 -180 度与 +180 度无缝同桶"), WrappedNeg180, WrappedPos180);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameQuantizationVectorPackTest,
    "Game.Core.Math.Quantization.VectorPack64",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证三维坐标向量 64 位压缩与解压缩极限钳制精度
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameQuantizationVectorPackTest::RunTest([[maybe_unused]] const FString& Parameters) {
    const FVector TestVectors[] = {
        FVector(0.0, 0.0, 0.0),
        FVector(1500.5, 3200.2, 500.8),
        FVector(-4500.3, -1200.7, -800.4),
        FVector(50000.0, -50000.0, 20000.0)
    };

    constexpr double Resolution = 0.1;
    for (const FVector& Vec : TestVectors) {
        const uint64 Packed64 = FGameQuantization::PackVectorToUint64(Vec, Resolution);
        const FVector RestoredVec = FGameQuantization::UnpackUint64ToVector(Packed64, Resolution);
        TestNearlyEqual(TEXT("向量 X 解压误差小于分辨率"), RestoredVec.X, Vec.X, Resolution);
        TestNearlyEqual(TEXT("向量 Y 解压误差小于分辨率"), RestoredVec.Y, Vec.Y, Resolution);
        TestNearlyEqual(TEXT("向量 Z 解压误差小于分辨率"), RestoredVec.Z, Vec.Z, Resolution);
    }

    const FVector ExtremeVec(1.0e20, -1.0e20, 1.0e20);
    const uint64 ExtremePacked = FGameQuantization::PackVectorToUint64(ExtremeVec, 0.1);
    const FVector ExtremeRestored = FGameQuantization::UnpackUint64ToVector(ExtremePacked, 0.1);
    TestNearlyEqual(TEXT("超大正坐标安全钳制到 21 位上限"), ExtremeRestored.X, 104857.5, 0.1);
    TestNearlyEqual(TEXT("超大负坐标安全钳制到 21 位下限"), ExtremeRestored.Y, -104857.6, 0.1);
    TestNearlyEqual(TEXT("超大 Z 坐标安全钳制到 22 位上限"), ExtremeRestored.Z, 209715.1, 0.1);

    const float BigMin = -1.0e38f;
    const float BigMax = 1.0e38f;
    const uint16 BigQ16 = FGameQuantization::QuantizeFloatToUint16(0.0f, BigMin, BigMax);
    TestTrue(TEXT("超大跨度双精度量化不溢出至 INF 零值"), BigQ16 >= 32767 && BigQ16 <= 32769);
    const float RestoredMid = FGameQuantization::DequantizeUint16ToFloat(BigQ16, BigMin, BigMax);
    TestTrue(TEXT("超大跨度反量化结果保持有限"), FMath::IsFinite(RestoredMid));

    return true;
}

#endif  // WITH_AUTOMATION_TESTS
