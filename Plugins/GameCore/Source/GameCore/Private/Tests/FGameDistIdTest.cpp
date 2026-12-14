/**
 * @file FGameDistIdTest.cpp
 * @brief 64 位分布式单调递增雪花唯一 ID 与生成器单元测试
 */

#include "Types/FGameDistId.h"
#include "Types/FGameDistIdGenerator.h"

#if WITH_AUTOMATION_TESTS

#include "Async/ParallelFor.h"
#include "Misc/AutomationTest.h"
#include "Serialization/BufferArchive.h"
#include "Serialization/MemoryReader.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameDistIdBitfieldsAndSerializationTest,
    "Game.Core.Id.DistId.BitfieldsAndSerialization",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 FGameDistId 位段合成、分解反解与 FArchive 原生序列化支持
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameDistIdBitfieldsAndSerializationTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FGameDistId EmptyId;
    TestFalse(TEXT("默认构造 ID 无效"), EmptyId.IsValid());
    TestEqual(TEXT("默认构造 ID 裸值为 0"), EmptyId.GetValue(), 0ULL);

    const int64 TimestampDelta = 123456789LL;
    const uint16 NodeId = 42;
    const uint16 Sequence = 1024;

    const FGameDistId SyntheticId = FGameDistId::FromParts(TimestampDelta, NodeId, Sequence);
    TestTrue(TEXT("合成 ID 有效"), SyntheticId.IsValid());
    TestEqual(TEXT("提取相对时间戳偏移精确匹配"), SyntheticId.GetTimestampDelta(), TimestampDelta);
    TestEqual(TEXT("提取节点编号精确匹配"), SyntheticId.GetNodeId(), NodeId);
    TestEqual(TEXT("提取自增序列精确匹配"), SyntheticId.GetSequence(), Sequence);

    const int64 CustomEpoch = 1700000000000LL;
    TestEqual(
        TEXT("绝对时间戳反解等于 Epoch + Delta"),
        SyntheticId.GetTimestampMilliseconds(CustomEpoch),
        CustomEpoch + TimestampDelta
    );

    const FGameDistId NegativeTimestampId = FGameDistId::FromParts(-500LL, 3, 9);
    TestFalse(TEXT("负时间戳偏移被安全拦截返回无效 ID"), NegativeTimestampId.IsValid());

    const int64 MaxTimestamp = static_cast<int64>(FGameDistId::MaxTimestampDelta);
    const FGameDistId MaxTimestampId = FGameDistId::FromParts(MaxTimestamp, 3, 9);
    TestTrue(TEXT("41 位上限时间戳偏移合法有效"), MaxTimestampId.IsValid());
    TestEqual(TEXT("41 位上限时间戳偏移精确还原"), MaxTimestampId.GetTimestampDelta(), MaxTimestamp);

    const int64 OverflowTimestamp = MaxTimestamp + 12345LL;
    const FGameDistId OverflowTimestampId = FGameDistId::FromParts(OverflowTimestamp, 3, 9);
    TestFalse(TEXT("超 41 位时间戳偏移被安全拦截返回无效 ID"), OverflowTimestampId.IsValid());

    FBufferArchive SaveArchive;
    FGameDistId SaveTarget = SyntheticId;
    SaveArchive << SaveTarget;

    FMemoryReader LoadArchive(SaveArchive);
    FGameDistId LoadedId;
    LoadArchive << LoadedId;

    TestTrue(TEXT("反序列化后 ID 保持有效"), LoadedId.IsValid());
    TestEqual(TEXT("反序列化后裸数值精确一致"), LoadedId.GetValue(), SyntheticId.GetValue());
    TestTrue(TEXT("运算符 == 判定相等"), LoadedId == SyntheticId);

    TestEqual(TEXT("ToHex 格式化有效"), SyntheticId.ToHex(), FString::Printf(TEXT("0x%016llX"), SyntheticId.GetValue()));

    FGameDistId ParsedDistDec;
    TestTrue(TEXT("FromString 解析十进制成功"), FGameDistId::FromString(SyntheticId.ToString(), ParsedDistDec));
    TestEqual(TEXT("十进制还原精确"), ParsedDistDec, SyntheticId);

    FGameDistId ParsedDistHex;
    TestTrue(TEXT("FromString 解析 0x 十六进制成功"), FGameDistId::FromString(SyntheticId.ToHex(), ParsedDistHex));
    TestEqual(TEXT("十六进制还原精确"), ParsedDistHex, SyntheticId);

    const uint32 DistHashA = GetTypeHash(SyntheticId);
    const uint32 DistHashB = GetTypeHash(FGameDistId(SyntheticId.GetValue() + 1ULL));
    TestNotEqual(TEXT("邻近雪花 ID 散列哈希绝不碰撞"), DistHashA, DistHashB);

    TestFalse(TEXT("空 ID operator bool 为假"), static_cast<bool>(EmptyId));
    TestTrue(TEXT("有效 ID operator bool 为真"), static_cast<bool>(SyntheticId));
    TestEqual(TEXT("LexToString 与 ToString 一致"), LexToString(SyntheticId), SyntheticId.ToString());

    FGameDistId LexParsed;
    TestTrue(TEXT("LexFromString 有效解析"), LexFromString(LexParsed, *SyntheticId.ToString()));
    TestEqual(TEXT("LexFromString 解析数值一致"), LexParsed, SyntheticId);
    TestFalse(TEXT("LexFromString 空指针返回 false"), LexFromString(LexParsed, nullptr));

    FGameDistId TrimmedParsed;
    TestTrue(TEXT("FromString 自动裁剪首尾空白并解析成功"), FGameDistId::FromString(TEXT(" 123 "), TrimmedParsed));
    TestEqual(TEXT("FromString 首尾空白裁剪后数值精确"), TrimmedParsed.GetValue(), 123ULL);

    FGameDistId BadParsed;
    TestFalse(TEXT("FromString 空串失败"), FGameDistId::FromString(TEXT(""), BadParsed));
    TestFalse(TEXT("FromString 纯空白串失败"), FGameDistId::FromString(TEXT("   "), BadParsed));
    TestFalse(TEXT("FromString 内部空白失败"), FGameDistId::FromString(TEXT("12 3"), BadParsed));
    TestFalse(TEXT("FromString 孤立 0x 失败"), FGameDistId::FromString(TEXT("0x"), BadParsed));
    TestFalse(TEXT("FromString 非法十六进制字符失败"), FGameDistId::FromString(TEXT("0x12G4"), BadParsed));
    TestFalse(TEXT("FromString 超 64 位十六进制溢出失败"), FGameDistId::FromString(TEXT("0x123456789ABCDEF01"), BadParsed));
    TestFalse(TEXT("FromString 超 UINT64_MAX 十进制溢出失败"), FGameDistId::FromString(TEXT("99999999999999999999"), BadParsed));
    FGameDistId LowerHexParsed;
    TestTrue(TEXT("FromString 小写十六进制解析成功"), FGameDistId::FromString(TEXT("0xabcd"), LowerHexParsed));
    TestEqual(TEXT("小写十六进制解析值匹配"), LowerHexParsed.GetValue(), 0xABCDULL);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameDistIdGeneratorMonotonicAndConcurrencyTest,
    "Game.Core.Id.DistId.MonotonicAndConcurrency",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 FGameDistIdGenerator 单调递增性与高并发无碰撞 ID 生成
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameDistIdGeneratorMonotonicAndConcurrencyTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FGameDistIdGenerator Generator(7);
    TestEqual(TEXT("正确初始化节点号"), Generator.GetNodeId(), static_cast<uint16>(7));

    FGameDistId PrevId = Generator.NextId();
    TestTrue(TEXT("生成首个 ID 有效"), PrevId.IsValid());
    TestEqual(TEXT("生成 ID 的节点号匹配"), PrevId.GetNodeId(), static_cast<uint16>(7));

    for (int32 Index = 0; Index < 100; ++Index) {
        const FGameDistId CurrId = Generator.NextId();
        TestTrue(TEXT("单调递增比较成立"), PrevId < CurrId);
        TestFalse(TEXT("相邻生成绝不相等"), PrevId == CurrId);
        PrevId = CurrId;
    }

    constexpr int32 TOTAL_IDS = 10000;
    TArray<uint64> GeneratedRawIds;
    GeneratedRawIds.SetNumUninitialized(TOTAL_IDS);

    ParallelFor(TOTAL_IDS, [&Generator, &GeneratedRawIds](int32 Idx) {
        GeneratedRawIds[Idx] = Generator.NextId().GetValue();
    });

    TSet<uint64> UniqueSet;
    UniqueSet.Reserve(TOTAL_IDS);
    for (int32 Idx = 0; Idx < TOTAL_IDS; ++Idx) {
        UniqueSet.Add(GeneratedRawIds[Idx]);
    }

    TestEqual(TEXT("高并发批量生成 10000 个 ID 零碰撞"), UniqueSet.Num(), TOTAL_IDS);

    int64 MockClockMs = FGameDistIdGenerator::DefaultCustomEpoch + 5000LL;
    FGameDistIdGenerator DeterministicGen(3);
    DeterministicGen.SetClockSource([&MockClockMs]() {
        return MockClockMs;
    });

    FGameDistId LastDeterministicId;
    for (int32 Idx = 0; Idx < 4097; ++Idx) {
        const FGameDistId Next = DeterministicGen.NextId();
        TestTrue(TEXT("停滞时钟下连续 4097 次生成（跨 4096 序列号溢出）严格单调递增且不死循环"), LastDeterministicId < Next);
        LastDeterministicId = Next;
    }
    TestEqual(TEXT("同毫秒 4096 溢出后逻辑时间戳自动推进 1ms"), LastDeterministicId.GetTimestampDelta(), 5001LL);

    MockClockMs = FGameDistIdGenerator::DefaultCustomEpoch + 4998LL;
    const FGameDistId SmallRollbackId = DeterministicGen.NextId();
    TestTrue(TEXT("小幅时钟回拨 (<=5ms) 有界恢复后保持严格单调递增"), LastDeterministicId < SmallRollbackId);

    MockClockMs = FGameDistIdGenerator::DefaultCustomEpoch + 1000LL;
    const FGameDistId LargeRollbackId = DeterministicGen.NextId();
    TestTrue(TEXT("大幅时钟回拨 (>5ms) 逻辑时钟兜底保持严格单调递增"), SmallRollbackId < LargeRollbackId);

    const int64 MaxTimestampMs = FGameDistIdGenerator::DefaultCustomEpoch + static_cast<int64>(FGameDistId::MaxTimestampDelta);
    FGameDistIdGenerator OverflowGen(5);
    OverflowGen.SetClockSource([MaxTimestampMs]() {
        return MaxTimestampMs;
    });
    for (int32 Idx = 0; Idx <= static_cast<int32>(FGameDistId::MaxSequence); ++Idx) {
        const FGameDistId ValidAtMax = OverflowGen.NextId();
        TestTrue(TEXT("41 位最大时间戳内的 4096 个序号全部有效"), ValidAtMax.IsValid());
    }
    AddExpectedErrorPlain(TEXT("耗尽 41 位上限"), EAutomationExpectedErrorFlags::Contains, 2);
    const FGameDistId OverflowFirst = OverflowGen.NextId();
    const FGameDistId OverflowSecond = OverflowGen.NextId();
    TestFalse(TEXT("41 位时间戳耗尽首次溢出返回无效 ID"), OverflowFirst.IsValid());
    TestFalse(TEXT("41 位时间戳耗尽后再次调用绝不因脏 Sequence 产出重复有效 ID"), OverflowSecond.IsValid());

    {
        FGameDistIdGenerator& GlobalGen = FGameDistIdGenerator::Get();
        TestTrue(TEXT("全局单例 NextId 产出有效分布式 ID"), GlobalGen.NextId().IsValid());

        FGameDistIdGenerator CustomEpochGen(1);
        const int64 FutureEpoch = FGameDistIdGenerator::DefaultCustomEpoch + 1000000LL;
        CustomEpochGen.Initialize(99, FutureEpoch);
        TestEqual(TEXT("Initialize 后 GetNodeId 更新为 99"), CustomEpochGen.GetNodeId(), static_cast<uint16>(99));
        TestEqual(TEXT("Initialize 后 GetCustomEpoch 更新为目标纪元"), CustomEpochGen.GetCustomEpoch(), FutureEpoch);
        CustomEpochGen.SetClockSource([FutureEpoch]() {
            return FutureEpoch - 500LL;
        });
        AddExpectedErrorPlain(TEXT("-500 ms 超出 41 位有效区间"), EAutomationExpectedErrorFlags::Contains, 1);
        TestFalse(TEXT("系统时钟早于 CustomEpoch 时 NextId 返回无效 ID 并精准打印 -500 ms"), CustomEpochGen.NextId().IsValid());

        FGameDistIdGenerator SpikeRecoverGen(2, 0LL);
        int64 SpikeClockMs = static_cast<int64>(FGameDistId::MaxTimestampDelta) + 1000LL;
        SpikeRecoverGen.SetClockSource([&SpikeClockMs]() {
            return SpikeClockMs;
        });
        AddExpectedErrorPlain(TEXT("超出 41 位有效区间"), EAutomationExpectedErrorFlags::Contains, 1);
        TestFalse(TEXT("单次超上限时钟抖动拒绝生成有效 ID"), SpikeRecoverGen.NextId().IsValid());
        SpikeClockMs = 5000LL;
        const FGameDistId RecoveredId = SpikeRecoverGen.NextId();
        TestTrue(TEXT("时钟恢复合法值后正常发号且未被超限样本污染回拨基线"), RecoveredId.IsValid());
        TestEqual(TEXT("恢复发号时间戳精确匹配 5000"), RecoveredId.GetTimestampDelta(), 5000LL);

        FGameDistIdGenerator WaitTickGen(3, 0LL);
        int64 WaitTickMs = 1000LL;
        int32 WaitReads = 0;
        WaitTickGen.SetClockSource([&WaitTickMs, &WaitReads]() {
            ++WaitReads;
            if (WaitReads == 4099) {
                WaitTickMs = 1001LL;
            }
            return WaitTickMs;
        });
        for (int32 Index = 0; Index <= static_cast<int32>(FGameDistId::MaxSequence); ++Index) {
            TestTrue(TEXT("1000ms 内连续发满 4096 个序号有效"), WaitTickGen.NextId().IsValid());
        }
        const FGameDistId NextTickId = WaitTickGen.NextId();
        TestTrue(TEXT("WaitUntilNextMillis 物理推进至 1001ms 发号有效"), NextTickId.IsValid());
        TestEqual(TEXT("物理推进后时间戳为 1001ms"), NextTickId.GetTimestampDelta(), 1001LL);
        WaitTickMs = 1000LL;
        const FGameDistId AfterRollbackId = WaitTickGen.NextId();
        TestTrue(TEXT("1001ms 物理推进后立即回退至 1000ms 仍可单调兜底"), AfterRollbackId.IsValid());
        TestTrue(TEXT("回拨后新 ID 严格大于上一个 ID"), NextTickId < AfterRollbackId);

        FGameDistIdGenerator OverRangeGen(static_cast<uint16>(2049), FGameDistIdGenerator::DefaultCustomEpoch);
        TestEqual(TEXT("超 10 位节点号构造函数掩码截断为 1"), OverRangeGen.GetNodeId(), static_cast<uint16>(1));
        OverRangeGen.Initialize(static_cast<uint16>(3075), FGameDistIdGenerator::DefaultCustomEpoch);
        TestEqual(TEXT("超 10 位节点号 Initialize 掩码截断为 3"), OverRangeGen.GetNodeId(), static_cast<uint16>(3));
    }

    return true;
}

#endif
