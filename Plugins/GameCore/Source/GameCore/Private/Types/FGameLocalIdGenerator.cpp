/**
 * @file FGameLocalIdGenerator.cpp
 * @brief 极速原子无锁本地唯一 ID 生成器实现
 */

#include "Types/FGameLocalIdGenerator.h"

#include <atomic>

namespace {

std::atomic<uint64> GLocalIdCounter{1ULL};

}  // namespace

/**
 * @brief 生成下一个单调递增的本地唯一 ID（线程安全、无等待、松弛原子序；回绕 0 时自动重取有效值）
 * @return 新生成的本地有效 ID
 */
FGameLocalId FGameLocalIdGenerator::NextId() noexcept {
    uint64 Value = GLocalIdCounter.fetch_add(1ULL, std::memory_order_relaxed);
    while (UNLIKELY(Value == 0ULL)) {
        Value = GLocalIdCounter.fetch_add(1ULL, std::memory_order_relaxed);
    }
    return FGameLocalId{Value};
}

/**
 * @brief 探测即将分配的下一个序号数值（不推进序列号）
 * @return 下一个待分配的序列值
 */
uint64 FGameLocalIdGenerator::PeekCurrent() noexcept {
    const uint64 Value = GLocalIdCounter.load(std::memory_order_relaxed);
    return (Value == 0ULL) ? 1ULL : Value;
}

#if WITH_AUTOMATION_TESTS
/**
 * @brief 重置序列生成器起始值（专供自动化测试重置全局序列基线，禁止在多世界运行时调用）
 * @param InitialValue 起始重置值（必须 > 0，传入 0 时自动收敛为 1）
 */
void FGameLocalIdGenerator::ResetForTesting(uint64 InitialValue) noexcept {
    GLocalIdCounter.store((InitialValue > 0ULL) ? InitialValue : 1ULL, std::memory_order_relaxed);
}
#endif
