/**
 * @file TFixedSizePool.h
 * @brief 基于固定尺寸内存块的类型化对象池（纳秒级原地构造与析构管理）
 */

#pragma once

#include "CoreMinimal.h"
#include "Memory/TFixedBlockAllocator.h"
#include <new>

/**
 * @brief 基于固定尺寸内存块的类型化对象池（纳秒级原地构造与析构管理）
 * @tparam T 对象类型
 * @tparam BlocksPerChunk 每次扩容时的大块对象容量
 */
template <typename T, size_t BlocksPerChunk = 64>
class TFixedSizePool {
public:
    TFixedSizePool() = default;
    ~TFixedSizePool() {
        checkf(
            BlockAllocator.GetAllocatedCount() == 0,
            TEXT("【Memory】TFixedSizePool 析构时仍有 %llu 个借出对象未通过 Free 归还（未执行对象析构）。"),
            static_cast<uint64>(BlockAllocator.GetAllocatedCount())
        );
    }

    TFixedSizePool(const TFixedSizePool&) = delete;
    TFixedSizePool& operator=(const TFixedSizePool&) = delete;
    TFixedSizePool(TFixedSizePool&&) noexcept = default;

    /**
     * @brief 移动赋值运算符（先断言自身无未归还活跃对象，再安全接管底层块分配器）
     * @param Other 源对象池
     * @return 自身引用
     */
    TFixedSizePool& operator=(TFixedSizePool&& Other) noexcept {
        if (this != &Other) {
            checkf(
                BlockAllocator.GetAllocatedCount() == 0,
                TEXT("【Memory】TFixedSizePool 移动赋值时仍有 %llu 个借出对象未通过 Free 归还。"),
                static_cast<uint64>(BlockAllocator.GetAllocatedCount())
            );
            BlockAllocator = MoveTemp(Other.BlockAllocator);
        }
        return *this;
    }

    /**
     * @brief 原地构造并获取一个对象实例
     * @tparam ArgsType 构造实参类型包
     * @param Args 构造实参
     * @return 构造成功的对象指针，若内存耗尽返回 nullptr
     */
    template <typename... ArgsType>
    [[nodiscard]] T* New(ArgsType&&... Args) {
        void* Memory = BlockAllocator.Allocate();
        if (Memory == nullptr) {
            return nullptr;
        }
        return ::new (Memory) T(Forward<ArgsType>(Args)...);
    }

    /**
     * @brief 析构并归还一个对象实例到对象池
     * @param ObjectPtr 待归还的对象指针
     */
    void Free(T* ObjectPtr) {
        if (ObjectPtr != nullptr) {
            ObjectPtr->~T();
            BlockAllocator.Deallocate(ObjectPtr);
        }
    }

    /**
     * @brief 预先分配指定数量的 Chunk 内存块（消除运行期首次扩容抖动）
     * @param ChunkCount 目标预热 Chunk 数量
     * @return 成功预热至目标数量返回 true，内存分配失败返回 false
     */
    bool ReserveChunks(size_t ChunkCount) {
        return BlockAllocator.ReserveChunks(ChunkCount);
    }

    /**
     * @brief 清空对象池底层分配的所有 Chunk 内存（调用前须确保无活跃借出对象）
     */
    void Reset() {
        checkf(
            BlockAllocator.GetAllocatedCount() == 0,
            TEXT("【Memory】TFixedSizePool::Reset 时仍有 %llu 个借出对象未归还。"),
            static_cast<uint64>(BlockAllocator.GetAllocatedCount())
        );
        BlockAllocator.Reset();
    }

    /**
     * @brief 获取当前已分配池中剩余空闲可借出的槽位数量
     * @return 空闲对象槽位数量
     */
    [[nodiscard]] size_t GetFreeCount() const noexcept {
        return BlockAllocator.GetTotalCapacity() - BlockAllocator.GetAllocatedCount();
    }

    /**
     * @brief 获取当前借出的活跃对象数量
     * @return 活跃对象数量
     */
    [[nodiscard]] size_t GetAllocatedCount() const noexcept {
        return BlockAllocator.GetAllocatedCount();
    }

    /**
     * @brief 检查当前是否有借出的活跃对象
     * @return 无活跃借出对象返回 true
     */
    [[nodiscard]] bool IsEmpty() const noexcept {
        return GetAllocatedCount() == 0;
    }

    /**
     * @brief 获取当前已开辟的 Chunk 数量
     * @return Chunk 总数
     */
    [[nodiscard]] size_t GetChunkCount() const noexcept {
        return BlockAllocator.GetChunkCount();
    }

    /**
     * @brief 获取当前对象池的总容量
     * @return 总容量对象数
     */
    [[nodiscard]] size_t GetTotalCapacity() const noexcept {
        return BlockAllocator.GetTotalCapacity();
    }

private:
    TFixedBlockAllocator<sizeof(T), BlocksPerChunk, alignof(T)> BlockAllocator;
};
