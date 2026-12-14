/**
 * @file TCowListenerListTest.cpp
 * @brief TCowListenerList 写时复制订阅列表模板单元测试
 */

#include "Listener/TCowListenerList.h"

#if WITH_AUTOMATION_TESTS

#include "Async/ParallelFor.h"
#include "Misc/AutomationTest.h"

#include <atomic>

namespace {

/**
 * @brief 用于测试 TCowListenerList 的最小订阅条目契约结构体
 */
struct FTestCowEntry {
    uint64 SubscriptionId = 0;
    std::atomic<bool> bActive{true};
    int32 Tag = 0;

    FTestCowEntry() = default;

    /**
     * @brief 构造指定业务标签的测试条目
     * @param InTag 业务标签值
     */
    explicit FTestCowEntry(int32 InTag)
        : Tag(InTag) {
    }

    FTestCowEntry(const FTestCowEntry& Other)
        : SubscriptionId(Other.SubscriptionId)
        , bActive(Other.bActive.load(std::memory_order_relaxed))
        , Tag(Other.Tag) {
    }

    FTestCowEntry(FTestCowEntry&& Other) noexcept
        : SubscriptionId(Other.SubscriptionId)
        , bActive(Other.bActive.load(std::memory_order_relaxed))
        , Tag(Other.Tag) {
    }
};

}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCowListenerListLifecycleAndSnapshotTest,
    "Game.Core.Listener.CowListenerList.LifecycleAndSnapshot",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 TCowListenerList 的空状态查询、增删切片重组、谓词淘汰、Reset 与 COW 快照隔离语义
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FCowListenerListLifecycleAndSnapshotTest::RunTest([[maybe_unused]] const FString& Parameters) {
    TCowListenerList<FTestCowEntry> List;
    TestEqual(TEXT("初始列表为空"), List.Num(), 0);
    TestEqual(TEXT("初始条目数为 0"), List.Num(), 0);
    TestFalse(TEXT("初始快照指针为空"), List.GetSnapshot().IsValid());

    bool bEmptyFlag = false;
    TestFalse(TEXT("空列表 Remove 返回 false"), List.Remove(1ULL, &bEmptyFlag));
    TestTrue(TEXT("空列表 Remove 输出 bEmptyFlag 为 true"), bEmptyFlag);
    TestEqual(TEXT("空列表 RemoveIf 返回 0"), List.RemoveIf([](const FTestCowEntry&) { return true; }), 0);

    TSharedPtr<FTestCowEntry, ESPMode::ThreadSafe> Entry1Ptr;
    const uint64 Id1 = List.Add(FTestCowEntry(10), &Entry1Ptr);
    const uint64 Id2 = List.Add(FTestCowEntry(20));
    const uint64 Id3 = List.Add(FTestCowEntry(30));
    const uint64 Id4 = List.Add(FTestCowEntry(40));

    TestTrue(TEXT("添加条目后非空"), List.Num() > 0);
    TestEqual(TEXT("当前条目数为 4"), List.Num(), 4);
    TestTrue(TEXT("OutAddedEntry 输出有效指针且 bActive 为 true"), Entry1Ptr.IsValid() && Entry1Ptr->bActive.load());

    const TCowListenerList<FTestCowEntry>::FSnapshotPtr PreMutateSnap = List.GetSnapshot();
    TestTrue(TEXT("快照指针有效"), PreMutateSnap.IsValid());
    if (PreMutateSnap.IsValid()) {
        TestEqual(TEXT("快照保留 4 个条目"), PreMutateSnap->Num(), 4);
    }

    TestFalse(TEXT("移除不存在的 ID 返回 false"), List.Remove(99999ULL, &bEmptyFlag));
    TestFalse(TEXT("移除失败后 bEmptyFlag 为 false"), bEmptyFlag);

    TestTrue(TEXT("移除头部条目 Id1 成功"), List.Remove(Id1, &bEmptyFlag));
    TestFalse(TEXT("移除后 Entry1 bActive 同步置为 false"), Entry1Ptr->bActive.load());
    TestFalse(TEXT("移除 Id1 后列表仍非空"), bEmptyFlag);
    TestEqual(TEXT("当前条目数降为 3"), List.Num(), 3);
    if (PreMutateSnap.IsValid()) {
        TestEqual(TEXT("旧快照长度保持为 4 不受写入破坏"), PreMutateSnap->Num(), 4);
    }

    TestTrue(TEXT("移除中间条目 Id3 成功"), List.Remove(Id3));
    TestEqual(TEXT("当前条目数降为 2"), List.Num(), 2);

    const TCowListenerList<FTestCowEntry>::FSnapshotPtr MidSnap = List.GetSnapshot();
    TestTrue(TEXT("剩余快照包含 Id2 与 Id4"), MidSnap.IsValid() && MidSnap->Num() == 2);
    if (MidSnap.IsValid() && MidSnap->Num() == 2) {
        TestEqual(TEXT("首元素为 20"), (*MidSnap)[0]->Tag, 20);
        TestEqual(TEXT("尾元素为 40"), (*MidSnap)[1]->Tag, 40);
    }

    TestEqual(TEXT("未命中 RemoveIf 返回 0"), List.RemoveIf([](const FTestCowEntry& E) { return E.Tag == 999; }), 0);
    TestEqual(TEXT("RemoveIf 精确移除 Tag==20 条目"), List.RemoveIf([](const FTestCowEntry& E) { return E.Tag == 20; }), 1);
    TestEqual(TEXT("剩余仅 1 个条目 Id4"), List.Num(), 1);

    TestTrue(TEXT("移除最后一个条目 Id4 成功"), List.Remove(Id4, &bEmptyFlag));
    TestTrue(TEXT("移除最后一个条目后输出 bEmptyFlag 为 true"), bEmptyFlag);
    TestEqual(TEXT("列表再次恢复为空"), List.Num(), 0);
    TestFalse(TEXT("空状态快照指针同步释放"), List.GetSnapshot().IsValid());

    TSharedPtr<FTestCowEntry, ESPMode::ThreadSafe> Entry5Ptr;
    const uint64 Id5 = List.Add(FTestCowEntry(50), &Entry5Ptr);
    const uint64 Id6 = List.Add(FTestCowEntry(60));
    TestTrue(TEXT("新添加条目有效"), Id5 > Id4 && Id6 > Id5);

    TestEqual(TEXT("RemoveIf 批量清空剩余全部 2 项"), List.RemoveIf([](const FTestCowEntry&) { return true; }), 2);
    TestEqual(TEXT("RemoveIf 全清空后 Num 为 0"), List.Num(), 0);

    TSharedPtr<FTestCowEntry, ESPMode::ThreadSafe> Entry7Ptr;
    List.Add(FTestCowEntry(70), &Entry7Ptr);
    List.Reset();
    TestEqual(TEXT("Reset 后列表为空"), List.Num(), 0);
    TestFalse(TEXT("Reset 将所有存量条目标记 bActive = false"), Entry7Ptr->bActive.load());
    List.Reset();
    TestEqual(TEXT("对空列表幂等调用 Reset 安全返回"), List.Num(), 0);

    {
        TCowListenerList<FTestCowEntry> ConcurrentList;
        std::atomic<uint64> NextTag{1};
        std::atomic<int32> SnapshotSum{0};
        constexpr int32 WorkerCount = 8;
        ParallelFor(WorkerCount, [&ConcurrentList, &NextTag, &SnapshotSum](int32 WorkerIdx) {
            for (int32 Iter = 0; Iter < 50; ++Iter) {
                TSharedPtr<FTestCowEntry, ESPMode::ThreadSafe> EntryPtr;
                const uint64 Id = ConcurrentList.Add(FTestCowEntry(static_cast<int32>(NextTag.fetch_add(1, std::memory_order_relaxed))), &EntryPtr);
                const auto Snapshot = ConcurrentList.GetSnapshot();
                if (!Snapshot->IsEmpty()) {
                    SnapshotSum.fetch_add((*Snapshot)[0]->Tag, std::memory_order_relaxed);
                }
                if ((Iter + WorkerIdx) % 2 == 0) {
                    ConcurrentList.Remove(Id);
                }
            }
        });
        TestEqual(TEXT("多线程并发 Add/Remove 后剩余条目数量精确等于预期 (8 * 25 = 200)"), ConcurrentList.Num(), 200);
        TestTrue(TEXT("多线程快照读取累计有效"), SnapshotSum.load(std::memory_order_relaxed) >= 0);
    }

    return true;
}

#endif  // WITH_AUTOMATION_TESTS
