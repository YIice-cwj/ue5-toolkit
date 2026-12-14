/**
 * @file FGameLocalIdGenerator.h
 * @brief 极速原子无锁本地唯一 ID 生成器
 */

#pragma once

#include "CoreMinimal.h"
#include "Types/FGameLocalId.h"

/**
 * @brief 极速原子无锁本地唯一 ID 生成器
 */
class GAMECORE_API FGameLocalIdGenerator {
public:
    FGameLocalIdGenerator() = delete;

    /**
     * @brief 生成下一个单调递增的本地唯一 ID（线程安全、无等待、松弛原子序；越界回绕自动跳过保留无效值 0）
     * @return 新生成的本地有效 ID
     */
    [[nodiscard]] static FGameLocalId NextId() noexcept;

    /**
     * @brief 探测即将分配的下一个序号数值（不推进序列号）
     * @return 下一个待分配的序列值
     */
    [[nodiscard]] static uint64 PeekCurrent() noexcept;

#if WITH_AUTOMATION_TESTS
    /**
     * @brief 重置序列生成器起始值（专供自动化测试重置全局序列基线，禁止在多世界运行时调用）
     * @param InitialValue 起始重置值（必须 > 0，传入 0 时自动收敛为 1）
     */
    static void ResetForTesting(uint64 InitialValue = 1ULL) noexcept;
#endif
};
