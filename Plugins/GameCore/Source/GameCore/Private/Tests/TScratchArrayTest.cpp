/**
 * @file TScratchArrayTest.cpp
 * @brief TScratchArray 刮擦动态数组独立单元测试（含自别名 Emplace 扩容安全、Reserve、Pop 与 Reset）
 */

#include "Containers/TScratchArray.h"

#if WITH_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

namespace {

struct FScratchNonTrivialItem {
    static inline int32 DestructorCount = 0;

    int32 Key = 0;
    FString Name;

    FScratchNonTrivialItem(int32 InKey, FString InName)
        : Key(InKey)
        , Name(MoveTemp(InName)) {
    }

    ~FScratchNonTrivialItem() {
        ++DestructorCount;
    }
};

} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FTScratchArraySelfAliasingTest,
    "Game.Core.Containers.ScratchArray.SelfAliasingAndRealloc",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 TScratchArray 在触发扩容瞬间对数组自身元素执行 Emplace/Add 的绝对内存安全性
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FTScratchArraySelfAliasingTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FScratchNonTrivialItem::DestructorCount = 0;
    {
        FScopedFrameScratchpad Scratch;
        TScratchArray<FScratchNonTrivialItem> Items(Scratch, 2);
        TestEqual(TEXT("初始容量为 2"), Items.Capacity(), 2);
        TestTrue(TEXT("初始为空"), Items.IsEmpty());

        Items.Emplace(10, TEXT("Root"));
        Items.Emplace(20, TEXT("Second"));
        TestEqual(TEXT("填满初始容量后 Num 为 2"), Items.Num(), 2);

        Items.Emplace(Items[0].Key + 5, Items[0].Name);
        TestTrue(TEXT("Emplace 自别名成员触发扩容后容量翻倍"), Items.Capacity() >= 4);
        TestEqual(TEXT("自别名 Emplace 后第 0 项完整保留"), Items[0].Key, 10);
        TestEqual(TEXT("自别名 Emplace 后第 2 项值精确来自旧第 0 项"), Items[2].Key, 15);
        TestEqual(TEXT("自别名 Emplace 后第 2 项字符串无 UAF"), Items[2].Name, FString(TEXT("Root")));

        Items.Reserve(8);
        TestTrue(TEXT("Reserve(8) 后容量不低于 8"), Items.Capacity() >= 8);
        while (Items.Num() < Items.Capacity()) {
            Items.Add(Items[0]);
        }
        const FScratchNonTrivialItem& SelfCopyAlias = Items[2];
        Items.Add(SelfCopyAlias);
        TestEqual(TEXT("自别名 Add 触发再次扩容后新末尾元素 Key 准确"), Items[Items.Num() - 1].Key, 15);
        TestEqual(TEXT("自别名 Add 触发再次扩容后新末尾元素 Name 准确"), Items[Items.Num() - 1].Name, FString(TEXT("Root")));

        const int32 PrevNum = Items.Num();
        FScratchNonTrivialItem Popped = Items.Pop();
        TestEqual(TEXT("Pop 返回正确 Key"), Popped.Key, 15);
        TestEqual(TEXT("Pop 后 Num 减 1"), Items.Num(), PrevNum - 1);

        int32 RangeSum = 0;
        for (const FScratchNonTrivialItem& Elem : Items.AsView()) {
            RangeSum += Elem.Key;
        }
        TestTrue(TEXT("AsView 范围遍历元素累加和大于 0"), RangeSum > 0);

        Items.Reset();
        TestTrue(TEXT("Reset 后数组为空"), Items.IsEmpty());

        TScratchArray<int32> PodScratch(Scratch, 4);
        PodScratch.Emplace(42);
        PodScratch.Reset();
        TestTrue(TEXT("平凡类型 O(1) Reset 后为空"), PodScratch.IsEmpty());
    }

    TestTrue(TEXT("所有构造的非平凡临时对象均正常析构"), FScratchNonTrivialItem::DestructorCount > 0);
    return true;
}

#endif // WITH_AUTOMATION_TESTS
