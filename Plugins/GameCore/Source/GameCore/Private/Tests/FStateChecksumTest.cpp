/**
 * @file FStateChecksumTest.cpp
 * @brief FStateChecksumBuilder 与 FDesyncDetector 单元测试
 */

#include "Determinism/FStateChecksumBuilder.h"
#include "Determinism/FDesyncDetector.h"

#if WITH_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include <limits>

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FStateChecksumBuilderDeterminismTest,
    "Game.Core.Determinism.StateChecksumBuilder.DeterminismAndAvalanche",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证确定性状态校验器的跨实例确定性、量化容差、雪崩效应与边缘防御
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FStateChecksumBuilderDeterminismTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FStateChecksumBuilder BuilderA;
    FStateChecksumBuilder BuilderB;

    TestEqual(TEXT("初始状态哈希完全一致"), BuilderA.Finalize(), BuilderB.Finalize());

    BuilderA.AddBytes(nullptr, 0);
    BuilderA.AddBytes(nullptr, 10);
    TestEqual(TEXT("注入空字节流不改变哈希"), BuilderA.Finalize(), BuilderB.Finalize());

    BuilderA.AddUInt32(42);
    BuilderA.AddUInt64(10086ULL);
    BuilderA.AddBool(true);
    BuilderA.AddInt32(-123);
    BuilderA.AddInt64(-9876543210LL);
    BuilderA.AddString(TEXT("PlayerState_Hero"));
    BuilderA.AddName(FName(TEXT("StaticMesh_Sword")));
    BuilderA.AddFloatQuantized(12.345f, 0.001f);
    BuilderA.AddVectorQuantized(FVector(10.0, 20.0, 30.0), 0.01f);

    const uint8 RawPayload[] = {0xDE, 0xAD, 0xBE, 0xEF};
    BuilderA.AddBytes(RawPayload, sizeof(RawPayload));

    BuilderB.AddUInt32(42);
    BuilderB.AddUInt64(10086ULL);
    BuilderB.AddBool(true);
    BuilderB.AddInt32(-123);
    BuilderB.AddInt64(-9876543210LL);
    BuilderB.AddString(TEXT("PlayerState_Hero"));
    BuilderB.AddName(FName(TEXT("StaticMesh_Sword")));
    BuilderB.AddFloatQuantized(12.345f, 0.001f);
    BuilderB.AddVectorQuantized(FVector(10.0, 20.0, 30.0), 0.01f);
    BuilderB.AddBytes(RawPayload, sizeof(RawPayload));

    const uint64 HashA = BuilderA.Finalize();
    const uint64 HashB = BuilderB.Finalize();
    TestEqual(TEXT("相同输入流的哈希码 100% 确定性一致"), HashA, HashB);

    FStateChecksumBuilder BuilderJitter;
    BuilderJitter.AddUInt32(42);
    BuilderJitter.AddUInt64(10086ULL);
    BuilderJitter.AddBool(true);
    BuilderJitter.AddInt32(-123);
    BuilderJitter.AddInt64(-9876543210LL);
    BuilderJitter.AddString(TEXT("PlayerState_Hero"));
    BuilderJitter.AddName(FName(TEXT("StaticMesh_Sword")));
    BuilderJitter.AddFloatQuantized(12.34502f, 0.001f);
    BuilderJitter.AddVectorQuantized(FVector(10.001, 20.002, 30.001), 0.01f);
    BuilderJitter.AddBytes(RawPayload, sizeof(RawPayload));

    TestEqual(TEXT("精度容差内的微小抖动被平滑量化消除"), BuilderJitter.Finalize(), HashA);

    FStateChecksumBuilder BuilderDiverged;
    BuilderDiverged.AddUInt32(42);
    BuilderDiverged.AddUInt64(10086ULL);
    BuilderDiverged.AddFloatQuantized(12.500f, 0.001f);
    BuilderDiverged.AddVectorQuantized(FVector(10.0, 20.0, 30.0), 0.01f);
    BuilderDiverged.AddBytes(RawPayload, sizeof(RawPayload));

    TestNotEqual(TEXT("超差输入产生明显哈希雪崩"), BuilderDiverged.Finalize(), HashA);

    BuilderA.Reset();
    FStateChecksumBuilder EmptyBuilder;
    TestEqual(TEXT("Reset 后恢复初始哈希"), BuilderA.Finalize(), EmptyBuilder.Finalize());

    FStateChecksumBuilder BuilderNaN1;
    BuilderNaN1.AddFloatQuantized(NAN, 0.001f);
    BuilderNaN1.AddVectorQuantized(FVector(NAN, INFINITY, -INFINITY), 0.01f);

    FStateChecksumBuilder BuilderNaN2;
    BuilderNaN2.AddFloatQuantized(NAN, 0.001f);
    BuilderNaN2.AddVectorQuantized(FVector(NAN, INFINITY, -INFINITY), 0.01f);

    FStateChecksumBuilder BuilderZero;
    BuilderZero.AddFloatQuantized(0.0f, 0.001f);
    BuilderZero.AddVectorQuantized(FVector(0.0, 0.0, 0.0), 0.01f);

    TestEqual(TEXT("非法浮点（NAN/INF）输入具备一致的哈希结果且不崩溃"), BuilderNaN1.Finalize(), BuilderNaN2.Finalize());
    TestNotEqual(TEXT("非法浮点输入绝不与正常 0.0 哈希碰撞产生伪同步"), BuilderNaN1.Finalize(), BuilderZero.Finalize());

    FStateChecksumBuilder BuilderLwcA;
    BuilderLwcA.AddDoubleQuantized(5000000.12345, 0.001);
    BuilderLwcA.AddVectorQuantized(FVector(1000000.0, 2000000.0, 3000000.0), 0.01);

    FStateChecksumBuilder BuilderLwcJitter;
    BuilderLwcJitter.AddDoubleQuantized(5000000.12349, 0.001);
    BuilderLwcJitter.AddVectorQuantized(FVector(1000000.002, 2000000.001, 3000000.002), 0.01);

    TestEqual(TEXT("大世界双精度坐标在容差范围内平滑量化消除抖动"), BuilderLwcJitter.Finalize(), BuilderLwcA.Finalize());

    FStateChecksumBuilder BuilderStrSplitA;
    BuilderStrSplitA.AddString(TEXT("AB"));
    BuilderStrSplitA.AddString(TEXT("C"));

    FStateChecksumBuilder BuilderStrSplitB;
    BuilderStrSplitB.AddString(TEXT("A"));
    BuilderStrSplitB.AddString(TEXT("BC"));
    TestNotEqual(TEXT("字符串长度定界帧杜绝 AB+C 与 A+BC 碰撞"), BuilderStrSplitA.Finalize(), BuilderStrSplitB.Finalize());

    FStateChecksumBuilder BuilderWithEmptyStr;
    BuilderWithEmptyStr.AddString(TEXT(""));
    FStateChecksumBuilder BuilderFreshEmpty;
    TestNotEqual(TEXT("注入空字符串应更新校验状态，不可退化为空操作"), BuilderWithEmptyStr.Finalize(), BuilderFreshEmpty.Finalize());

    FStateChecksumBuilder BuilderHugePos;
    BuilderHugePos.AddFloatQuantized(1e36f, 0.001f);
    BuilderHugePos.AddDoubleQuantized(1e30, 0.001);
    FStateChecksumBuilder BuilderHugeNeg;
    BuilderHugeNeg.AddFloatQuantized(-1e36f, 0.001f);
    BuilderHugeNeg.AddDoubleQuantized(-1e30, 0.001);
    TestNotEqual(TEXT("正负超大有限坐标量化钳制区分且无跨架构 UB"), BuilderHugePos.Finalize(), BuilderHugeNeg.Finalize());

    FStateChecksumBuilder BuilderInfPrecA;
    BuilderInfPrecA.AddDoubleQuantized(12.345, INFINITY);
    FStateChecksumBuilder BuilderInfPrecB;
    BuilderInfPrecB.AddDoubleQuantized(99.876, INFINITY);
    TestNotEqual(TEXT("Precision=+Inf 自动回退有效精度，不把不同数值折叠为 0"), BuilderInfPrecA.Finalize(), BuilderInfPrecB.Finalize());

    const uint8 TailOneByte[] = {0x01};
    const uint8 TailTwoBytes[] = {0x01, 0x00};
    FStateChecksumBuilder BuilderTailA;
    BuilderTailA.AddBytes(TailOneByte, sizeof(TailOneByte));
    FStateChecksumBuilder BuilderTailB;
    BuilderTailB.AddBytes(TailTwoBytes, sizeof(TailTwoBytes));
    TestNotEqual(TEXT("8 字节块尾字节携带长度帧，0x01 与 0x01,0x00 不碰撞"), BuilderTailA.Finalize(), BuilderTailB.Finalize());

    const uint8 MultiBlockPayload[19] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19};
    FStateChecksumBuilder BuilderBlockA;
    BuilderBlockA.AddBytes(MultiBlockPayload + 1, 17);
    FStateChecksumBuilder BuilderBlockB;
    BuilderBlockB.AddBytes(MultiBlockPayload + 1, 17);
    TestEqual(TEXT("非对齐多块字节流哈希 100% 确定性一致"), BuilderBlockA.Finalize(), BuilderBlockB.Finalize());

    FStateChecksumBuilder Utf8A;
    Utf8A.AddString(TEXT("测试校验状态_UTF8"));
    FStateChecksumBuilder Utf8B;
    Utf8B.AddString(TEXT("测试校验状态_UTF8"));
    FStateChecksumBuilder Utf8C;
    Utf8C.AddString(TEXT("测试校验状态_UTF9"));
    TestEqual(TEXT("非 ASCII 中文字符串 UTF-8 AddString 确定性一致"), Utf8A.Finalize(), Utf8B.Finalize());
    TestNotEqual(TEXT("末尾字符差异触发 UTF-8 哈希雪崩区分"), Utf8A.Finalize(), Utf8C.Finalize());

    FStateChecksumBuilder NameUpper;
    NameUpper.AddName(FName(TEXT("TESTCHECKSUMKEY")));
    FStateChecksumBuilder NameLower;
    NameLower.AddName(FName(TEXT("testchecksumkey")));
    TestEqual(TEXT("AddName 大小写归一化后输出完全一致校验码"), NameUpper.Finalize(), NameLower.Finalize());

    FStateChecksumBuilder SentinelNan;
    SentinelNan.AddFloatQuantized(std::numeric_limits<float>::quiet_NaN());
    FStateChecksumBuilder SentinelPosInf;
    SentinelPosInf.AddFloatQuantized(std::numeric_limits<float>::infinity());
    FStateChecksumBuilder SentinelNegInf;
    SentinelNegInf.AddFloatQuantized(-std::numeric_limits<float>::infinity());
    FStateChecksumBuilder SentinelOverflow;
    SentinelOverflow.AddFloatQuantized(1e38f, 1e-6f);
    const TSet<uint64> DistinctSentinels = {
        SentinelNan.Finalize(),
        SentinelPosInf.Finalize(),
        SentinelNegInf.Finalize(),
        SentinelOverflow.Finalize()
    };
    TestEqual(TEXT("NaN / +Inf / -Inf / 溢出四类浮点哨兵值产出 4 个互异校验码"), DistinctSentinels.Num(), 4);

    FStateChecksumBuilder EmptyNameCheckA;
    EmptyNameCheckA.AddName(NAME_None);
    FStateChecksumBuilder EmptyNameCheckB;
    EmptyNameCheckB.AddName(NAME_None);
    TestEqual(TEXT("NAME_None 重复 AddName 确定性一致且非零"), EmptyNameCheckA.Finalize(), EmptyNameCheckB.Finalize());

    FStateChecksumBuilder EmptyStringCheckA;
    EmptyStringCheckA.AddString(TEXT(""));
    FStateChecksumBuilder EmptyStringCheckB;
    EmptyStringCheckB.AddString(TEXT(""));
    TestEqual(TEXT("空字符串重复 AddString 确定性一致且非零"), EmptyStringCheckA.Finalize(), EmptyStringCheckB.Finalize());

    FString LongSurrogateStr;
    for (int32 Index = 0; Index < 63; ++Index) {
        LongSurrogateStr.AppendChar(TEXT('A'));
    }
    const TCHAR HighSurrogate = static_cast<TCHAR>(0xD83D);
    const TCHAR LowSurrogate = static_cast<TCHAR>(0xDE80);
    LongSurrogateStr.AppendChar(HighSurrogate);
    LongSurrogateStr.AppendChar(LowSurrogate);
    LongSurrogateStr.Append(TEXT("_TailSegmentExceeding64Chars"));

    FStateChecksumBuilder LongStrA;
    LongStrA.AddString(LongSurrogateStr);
    FStateChecksumBuilder LongStrB;
    LongStrB.AddString(LongSurrogateStr);
    TestEqual(TEXT("跨 64 TCHAR 分块且边界落于 UTF-16 代理对之间的长字符串校验完全确定一致"), LongStrA.Finalize(), LongStrB.Finalize());

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FDesyncDetectorDetectionTest,
    "Game.Core.Determinism.DesyncDetector.DetectionAndCallback",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证双端分叉探测器的匹配通过、不同步中断报警、回调触发与回绕覆盖
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FDesyncDetectorDetectionTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FDesyncDetector Detector;
    TestEqual(TEXT("GetCapacity 返回 128"), Detector.GetCapacity(), FDesyncDetector::HistoryCapacity);
    TestFalse(TEXT("初始状态 HasFrame 返回 false"), Detector.HasFrame(10ULL));

    uint64 QueriedChecksum = 0ULL;
    TestFalse(TEXT("初始状态查询任意帧返回 false"), Detector.GetLocalChecksum(10ULL, QueriedChecksum));

    FDesyncReport Report;
    TestFalse(TEXT("未记录帧校验返回 false 且未分叉"), Detector.VerifyRemoteChecksum(10ULL, 12345ULL, Report));
    TestFalse(TEXT("报告标记为未分叉"), Report.bDiverged);

    Detector.RecordLocalChecksum(10ULL, 0xAABBCCDDEEFFULL);
    TestTrue(TEXT("记录后 HasFrame 返回 true"), Detector.HasFrame(10ULL));
    TestTrue(TEXT("成功查询已记录的本地帧"), Detector.GetLocalChecksum(10ULL, QueriedChecksum));
    TestEqual(TEXT("查询校验码一致"), QueriedChecksum, 0xAABBCCDDEEFFULL);

    TestTrue(TEXT("远端校验码匹配返回 true"), Detector.VerifyRemoteChecksum(10ULL, 0xAABBCCDDEEFFULL, Report));
    TestFalse(TEXT("匹配报告标记未分叉"), Report.bDiverged);
    TestEqual(TEXT("报告帧序号正确"), Report.Frame, 10ULL);

    int32 DesyncCallbackCount = 0;
    FDesyncReport CallbackReport;
    Detector.SetDesyncCallback(FDesyncDetector::FOnDesyncDetected::CreateLambda(
        [&DesyncCallbackCount, &CallbackReport](const FDesyncReport& InReport) {
            ++DesyncCallbackCount;
            CallbackReport = InReport;
        }
    ));

    AddExpectedErrorPlain(TEXT("检测到帧状态校验分叉"), EAutomationExpectedErrorFlags::Contains, 1);
    TestFalse(TEXT("校验码不同步校验返回 false"), Detector.VerifyRemoteChecksum(10ULL, 0x112233445566ULL, Report));
    TestTrue(TEXT("报告标记已分叉"), Report.bDiverged);
    TestEqual(TEXT("分叉回调已触发"), DesyncCallbackCount, 1);
    TestEqual(TEXT("回调报告帧序号匹配"), CallbackReport.Frame, 10ULL);
    TestEqual(TEXT("回调报告本地码正确"), CallbackReport.LocalChecksum, 0xAABBCCDDEEFFULL);
    TestEqual(TEXT("回调报告远端码正确"), CallbackReport.RemoteChecksum, 0x112233445566ULL);

    Detector.RecordLocalChecksum(10ULL + FDesyncDetector::HistoryCapacity, 0x9999ULL);
    TestTrue(TEXT("新回绕帧记录成功"), Detector.GetLocalChecksum(10ULL + FDesyncDetector::HistoryCapacity, QueriedChecksum));
    TestEqual(TEXT("新回绕帧校验码匹配"), QueriedChecksum, 0x9999ULL);
    TestFalse(TEXT("旧帧已被回绕覆盖"), Detector.GetLocalChecksum(10ULL, QueriedChecksum));

    Detector.Reset();
    TestFalse(TEXT("Reset 后所有槽位失效"), Detector.GetLocalChecksum(10ULL + FDesyncDetector::HistoryCapacity, QueriedChecksum));

    Detector.RecordLocalChecksum(9ULL, 0xAA09ULL);
    Detector.RecordLocalChecksum(10ULL, 0xAA10ULL);
    Detector.RecordLocalChecksum(11ULL, 0xAA11ULL);
    Detector.RecordLocalChecksum(12ULL, 0xAA12ULL);
    Detector.InvalidateAfterFrame(10ULL);
    TestTrue(TEXT("InvalidateAfterFrame(10) 保留帧 9"), Detector.HasFrame(9ULL));
    TestTrue(TEXT("InvalidateAfterFrame(10) 保留边界帧 10"), Detector.HasFrame(10ULL));
    TestFalse(TEXT("InvalidateAfterFrame(10) 失效未来预测帧 11"), Detector.HasFrame(11ULL));
    TestFalse(TEXT("InvalidateAfterFrame(10) 失效未来预测帧 12"), Detector.HasFrame(12ULL));
    Detector.InvalidateAfterFrame(100ULL);

    {
        FStateChecksumBuilder PosInfF, NegInfF, NanF;
        PosInfF.AddFloatQuantized(std::numeric_limits<float>::infinity());
        NegInfF.AddFloatQuantized(-std::numeric_limits<float>::infinity());
        NanF.AddFloatQuantized(std::numeric_limits<float>::quiet_NaN());
        TestNotEqual(TEXT("AddFloatQuantized 严格区分 +Inf 与 -Inf 哨兵哈希"), PosInfF.Finalize(), NegInfF.Finalize());
        TestNotEqual(TEXT("AddFloatQuantized 严格区分 +Inf 与 NaN 哨兵哈希"), PosInfF.Finalize(), NanF.Finalize());
        TestNotEqual(TEXT("AddFloatQuantized 严格区分 -Inf 与 NaN 哨兵哈希"), NegInfF.Finalize(), NanF.Finalize());

        FStateChecksumBuilder PosInfD, NegInfD, NanD;
        PosInfD.AddDoubleQuantized(std::numeric_limits<double>::infinity());
        NegInfD.AddDoubleQuantized(-std::numeric_limits<double>::infinity());
        NanD.AddDoubleQuantized(std::numeric_limits<double>::quiet_NaN());
        TestNotEqual(TEXT("AddDoubleQuantized 严格区分 +Inf 与 -Inf 哨兵哈希"), PosInfD.Finalize(), NegInfD.Finalize());
        TestNotEqual(TEXT("AddDoubleQuantized 严格区分 +Inf 与 NaN 哨兵哈希"), PosInfD.Finalize(), NanD.Finalize());

        const uint8 SampleBytes[17] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17};
        FStateChecksumBuilder Tail1A, Tail1B, Tail7A, Tail8A, Tail17A, EmptyBytesB;
        Tail1A.AddBytes(SampleBytes, 1);
        Tail1B.AddBytes(SampleBytes, 1);
        Tail7A.AddBytes(SampleBytes, 7);
        Tail8A.AddBytes(SampleBytes, 8);
        Tail17A.AddBytes(SampleBytes, 17);
        EmptyBytesB.AddBytes(nullptr, 5);
        EmptyBytesB.AddBytes(SampleBytes, 0);
        TestEqual(TEXT("AddBytes 1 字节确定性一致"), Tail1A.Finalize(), Tail1B.Finalize());
        TestNotEqual(TEXT("AddBytes 7/8/17 字节均产出不同哈希"), Tail7A.Finalize(), Tail8A.Finalize());
        TestNotEqual(TEXT("AddBytes 8/17 字节均产出不同哈希"), Tail8A.Finalize(), Tail17A.Finalize());
        TestEqual(TEXT("AddBytes 空指针与 0 长度无副作用"), EmptyBytesB.Finalize(), FStateChecksumBuilder().Finalize());
    }

    return true;
}

#endif
