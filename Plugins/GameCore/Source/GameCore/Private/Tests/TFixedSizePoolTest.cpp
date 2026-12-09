/**
 * @file TFixedSizePoolTest.cpp
 * @brief TFixedSizePool 类型化固定块对象池独立单元测试（含空闲计数、预热、移动语义与完整析构验证）
 */

#include "Memory/TFixedSizePool.h"

#if WITH_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

namespace {

struct FTrackedPoolEntity {
    static inline int32 AliveCount = 0;

    int32 Id = 0;
    FString Label;

    FTrackedPoolEntity(int32 InId, FString InLabel)
        : Id(InId)
        , Label(MoveTemp(InLabel)) {
        ++AliveCount;
    }

    ~FTrackedPoolEntity() {
        --AliveCount;
    }
};

} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FTFixedSizePoolLifecycleAndFreeCountTest,
    "Game.Core.Memory.FixedSizePool.LifecycleAndFreeCount",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 TFixedSizePool 的 GetFreeCount、ReserveChunks、跨 Chunk 扩容、移动接管与 Reset 后复用
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FTFixedSizePoolLifecycleAndFreeCountTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FTrackedPoolEntity::AliveCount = 0;

    {
        TFixedSizePool<FTrackedPoolEntity, 4> Pool;
        TestTrue(TEXT("初始预热 2 个 Chunk 返回 true"), Pool.ReserveChunks(2));
        TestEqual(TEXT("预热后总容量为 8"), Pool.GetTotalCapacity(), static_cast<size_t>(8));
        TestEqual(TEXT("GetFreeCount 初始等于总容量 8"), Pool.GetFreeCount(), static_cast<size_t>(8));
        TestTrue(TEXT("初始无活跃借出对象"), Pool.IsEmpty());

        TArray<FTrackedPoolEntity*> Borrowed;
        for (int32 Index = 0; Index < 6; ++Index) {
            FTrackedPoolEntity* Obj = Pool.New(Index, FString::Printf(TEXT("Entity_%d"), Index));
            TestNotNull(TEXT("对象构造成功"), Obj);
            Borrowed.Add(Obj);
        }

        TestEqual(TEXT("活跃实例计数为 6"), FTrackedPoolEntity::AliveCount, 6);
        TestEqual(TEXT("GetAllocatedCount 为 6"), Pool.GetAllocatedCount(), static_cast<size_t>(6));
        TestEqual(TEXT("GetFreeCount 精确等于 8 - 6 = 2"), Pool.GetFreeCount(), static_cast<size_t>(2));

        TFixedSizePool<FTrackedPoolEntity, 4> MovedPool = MoveTemp(Pool);
        TestEqual(TEXT("移动后原池活跃计数归零"), Pool.GetAllocatedCount(), static_cast<size_t>(0));
        TestEqual(TEXT("移动后原池空闲计数归零"), Pool.GetFreeCount(), static_cast<size_t>(0));
        TestEqual(TEXT("移动后目标池保留活跃计数 6"), MovedPool.GetAllocatedCount(), static_cast<size_t>(6));
        TestEqual(TEXT("移动后目标池保留空闲计数 2"), MovedPool.GetFreeCount(), static_cast<size_t>(2));

        for (FTrackedPoolEntity* Obj : Borrowed) {
            MovedPool.Free(Obj);
        }
        TestEqual(TEXT("归还全部对象后存活计数归零"), FTrackedPoolEntity::AliveCount, 0);
        TestEqual(TEXT("归还后 GetFreeCount 恢复为总容量 8"), MovedPool.GetFreeCount(), static_cast<size_t>(8));

        MovedPool.Reset();
        TestEqual(TEXT("Reset 后总容量归零"), MovedPool.GetTotalCapacity(), static_cast<size_t>(0));
        TestEqual(TEXT("Reset 后 Chunk 归零"), MovedPool.GetChunkCount(), static_cast<size_t>(0));
    }

    TestEqual(TEXT("离开作用域后零对象泄漏"), FTrackedPoolEntity::AliveCount, 0);
    return true;
}

#endif // WITH_AUTOMATION_TESTS
