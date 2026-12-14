/**
 * @file TGameHandleTest.cpp
 * @brief TGameHandle 64 位强类型代际句柄单元测试
 */

#include "Types/TGameHandle.h"

#if WITH_AUTOMATION_TESTS

#include "Algo/Sort.h"
#include "Misc/AutomationTest.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"

namespace {

struct FHandleTagAlpha {};
struct FHandleTagBeta {};

} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FTGameHandleOrderingAndHashTest,
    "Game.Core.Types.GameHandle.ValidityOrderingAndHash",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 TGameHandle 的有效性检查、打包、三路排序与哈希散列容器兼容
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FTGameHandleOrderingAndHashTest::RunTest([[maybe_unused]] const FString& Parameters) {
    using FAlphaHandle = TGameHandle<FHandleTagAlpha>;
    using FBetaHandle = TGameHandle<FHandleTagBeta>;

    const FAlphaHandle DefaultHandle;
    TestFalse(TEXT("默认句柄格式无效"), DefaultHandle.IsValid());
    TestFalse(TEXT("默认句柄 operator bool 为 false"), static_cast<bool>(DefaultHandle));
    TestEqual(TEXT("默认索引为 InvalidIndex"), DefaultHandle.GetIndex(), FAlphaHandle::InvalidIndex);
    TestEqual(TEXT("默认代际号为 0"), DefaultHandle.GetGeneration(), 0u);

    const FAlphaHandle ZeroGenHandle(3u, 0u);
    TestFalse(TEXT("代际号为 0 的句柄无效"), ZeroGenHandle.IsValid());

    FAlphaHandle ValidHandle(12u, 5u);
    TestTrue(TEXT("非空索引且非零代际句柄有效"), ValidHandle.IsValid());
    TestTrue(TEXT("有效句柄 operator bool 为 true"), static_cast<bool>(ValidHandle));
    TestEqual(TEXT("GetIndex 精确"), ValidHandle.GetIndex(), 12u);
    TestEqual(TEXT("GetGeneration 精确"), ValidHandle.GetGeneration(), 5u);
    TestEqual(TEXT("PackUInt64 高32位为代际低32位为索引"), ValidHandle.PackUInt64(), (5ULL << 32u) | 12ULL);

    TArray<FAlphaHandle> HandlesToSort = {
        FAlphaHandle(2u, 3u),
        FAlphaHandle(10u, 1u),
        FAlphaHandle(5u, 1u),
        FAlphaHandle(1u, 3u)
    };
    Algo::Sort(HandlesToSort);
    TestEqual(TEXT("三路比较排序第 0 位"), HandlesToSort[0], FAlphaHandle(5u, 1u));
    TestEqual(TEXT("三路比较排序第 1 位"), HandlesToSort[1], FAlphaHandle(10u, 1u));
    TestEqual(TEXT("三路比较排序第 2 位"), HandlesToSort[2], FAlphaHandle(1u, 3u));
    TestEqual(TEXT("三路比较排序第 3 位"), HandlesToSort[3], FAlphaHandle(2u, 3u));

    TMap<FAlphaHandle, FString> HandleMap;
    HandleMap.Add(ValidHandle, TEXT("Alpha_12_5"));
    TestEqual(TEXT("TMap 通过 GetTypeHash 准确命中"), HandleMap.FindChecked(ValidHandle), FString(TEXT("Alpha_12_5")));

    const FAlphaHandle Unpacked = FAlphaHandle::FromPackedUInt64(ValidHandle.PackUInt64());
    TestEqual(TEXT("FromPackedUInt64 精确还原句柄"), Unpacked, ValidHandle);

    FAlphaHandle SavedHandle = ValidHandle;
    TArray<uint8> ArchiveBytes;
    FMemoryWriter Writer(ArchiveBytes);
    Writer << SavedHandle;
    FAlphaHandle LoadedHandle;
    FMemoryReader Reader(ArchiveBytes);
    Reader << LoadedHandle;
    TestEqual(TEXT("FArchive 往返序列化代际句柄完全一致"), LoadedHandle, SavedHandle);

    ValidHandle.Reset();
    TestFalse(TEXT("Reset 后句柄恢复为无效态"), ValidHandle.IsValid());
    TestEqual(TEXT("Reset 后索引回到 InvalidIndex"), ValidHandle.GetIndex(), FAlphaHandle::InvalidIndex);

    static_assert(!std::is_same_v<FAlphaHandle, FBetaHandle>, "不同标签必须产生独立类型");
    return true;
}

#endif // WITH_AUTOMATION_TESTS
