/**
 * @file TFixedBlockAllocator.h
 * @brief 固定尺寸微型内存块分配器（侵入式空闲链表，O(1) 纳秒级分配与零堆碎片）
 */

#pragma once

#include "CoreMinimal.h"

#include <new>

/**
 * @brief 固定尺寸无锁块分配器（单线程内极速 O(1) 申请与释放）
 * @tparam BlockSize 每个内存块的字节大小（至少为指针尺寸）
 * @tparam BlocksPerChunk 每个大块包含的内存块数量（默认 64）
 * @tparam Alignment 内存对齐字节数（默认 8 字节）
 */
template <size_t BlockSize, size_t BlocksPerChunk = 64, size_t Alignment = alignof(void*)>
class TFixedBlockAllocator {
    static_assert(BlockSize > 0, "【Memory】TFixedBlockAllocator BlockSize 必须大于 0");
    static_assert(BlocksPerChunk > 0, "【Memory】TFixedBlockAllocator BlocksPerChunk 必须大于 0");
    static_assert(Alignment > 0 && (Alignment & (Alignment - 1)) == 0, "【Memory】TFixedBlockAllocator Alignment 必须为大于 0 的 2 的幂");

private:
    struct FNode {
        FNode* Next = nullptr;
    };

    static constexpr size_t EffectiveAlignment = (Alignment < alignof(FNode)) ? alignof(FNode) : Alignment;
    static constexpr size_t ActualBlockSize = (BlockSize < sizeof(FNode)) ? sizeof(FNode) : BlockSize;
    static constexpr size_t AlignedBlockSize = (ActualBlockSize + (EffectiveAlignment - 1)) & ~(EffectiveAlignment - 1);

    struct FChunk {
        FChunk* NextChunk = nullptr;
        alignas(EffectiveAlignment) uint8 Data[AlignedBlockSize * BlocksPerChunk];
    };

public:
    TFixedBlockAllocator() = default;

    /**
     * @brief 析构函数：释放全部内部分配的 Chunk 大块
     */
    ~TFixedBlockAllocator() {
        Reset();
    }

    TFixedBlockAllocator(const TFixedBlockAllocator&) = delete;
    TFixedBlockAllocator& operator=(const TFixedBlockAllocator&) = delete;

    /**
     * @brief 移动构造函数
     * @param Other 被移动实例
     */
    TFixedBlockAllocator(TFixedBlockAllocator&& Other) noexcept
        : FreeList(Other.FreeList)
        , ChunkList(Other.ChunkList)
        , AllocatedCount(Other.AllocatedCount)
        , ChunkCount(Other.ChunkCount) {
        Other.FreeList = nullptr;
        Other.ChunkList = nullptr;
        Other.AllocatedCount = 0;
        Other.ChunkCount = 0;
    }

    /**
     * @brief 移动赋值操作符
     * @param Other 被移动实例
     * @return 自身引用
     */
    TFixedBlockAllocator& operator=(TFixedBlockAllocator&& Other) noexcept {
        if (this != &Other) {
            Reset();
            FreeList = Other.FreeList;
            ChunkList = Other.ChunkList;
            AllocatedCount = Other.AllocatedCount;
            ChunkCount = Other.ChunkCount;

            Other.FreeList = nullptr;
            Other.ChunkList = nullptr;
            Other.AllocatedCount = 0;
            Other.ChunkCount = 0;
        }
        return *this;
    }

    /**
     * @brief 分配一个固定尺寸的内存块
     * @return 分配成功的内存首地址
     */
    [[nodiscard]] void* Allocate() {
        if (FreeList == nullptr) {
            AllocateNewChunk();
        }

        FNode* Node = FreeList;
        FreeList = FreeList->Next;
        ++AllocatedCount;
        return static_cast<void*>(Node);
    }

    /**
     * @brief 归还一个先前分配的内存块到空闲链表
     * @param Ptr 待归还的内存地址（允许传入 nullptr）
     */
    void Deallocate(void* Ptr) {
        if (Ptr == nullptr) {
            return;
        }

        checkf(AllocatedCount > 0, TEXT("【Memory】TFixedBlockAllocator::Deallocate 时活跃分配计数为 0（疑似重复释放）。"));

        FNode* Node = ::new (Ptr) FNode();
        Node->Next = FreeList;
        FreeList = Node;
        --AllocatedCount;
    }

    /**
     * @brief 预先开辟 Chunk 直至达到目标数量（消除热路径首次扩容抖动）
     * @param TargetChunkCount 目标 Chunk 总数
     * @return 成功预热至目标数量返回 true
     */
    bool ReserveChunks(size_t TargetChunkCount) {
        while (ChunkCount < TargetChunkCount) {
            AllocateNewChunk();
        }
        return true;
    }

    /**
     * @brief 释放所有大块内存并重置分配器状态
     */
    void Reset() {
        FChunk* Current = ChunkList;
        while (Current != nullptr) {
            FChunk* Next = Current->NextChunk;
            FMemory::Free(Current);
            Current = Next;
        }

        ChunkList = nullptr;
        FreeList = nullptr;
        AllocatedCount = 0;
        ChunkCount = 0;
    }

    /**
     * @brief 查询当前已被借出的活动内存块数量
     * @return 活动块总数
     */
    [[nodiscard]] size_t GetAllocatedCount() const noexcept {
        return AllocatedCount;
    }

    /**
     * @brief 查询当前分配器已开辟的 Chunk 大块数量
     * @return Chunk 总数
     */
    [[nodiscard]] size_t GetChunkCount() const noexcept {
        return ChunkCount;
    }

    /**
     * @brief 查询当前分配器的总容量（以块为单位）
     * @return 容量总块数
     */
    [[nodiscard]] size_t GetTotalCapacity() const noexcept {
        return ChunkCount * BlocksPerChunk;
    }

private:
    /**
     * @brief 开辟并初始化一个新的 Chunk 大块，将其内部的块挂入空闲链表
     */
    void AllocateNewChunk() {
        void* RawMemory = FMemory::Malloc(sizeof(FChunk), static_cast<uint32>(EffectiveAlignment));
        FChunk* NewChunk = ::new (RawMemory) FChunk;
        NewChunk->NextChunk = ChunkList;
        ChunkList = NewChunk;
        ++ChunkCount;

        FNode* PreviousTail = FreeList;
        for (size_t ReverseStep = BlocksPerChunk; ReverseStep > 0; --ReverseStep) {
            const size_t BlockIndex = ReverseStep - 1;
            uint8* BlockPtr = &NewChunk->Data[BlockIndex * AlignedBlockSize];
            FNode* Node = ::new (BlockPtr) FNode();
            Node->Next = PreviousTail;
            PreviousTail = Node;
        }
        FreeList = PreviousTail;
    }

public:
    /**
     * @brief 查询当前分配器对齐后的单个块尺寸
     * @return 对齐后块字节数
     */
    [[nodiscard]] static constexpr size_t GetAlignedBlockSize() noexcept {
        return AlignedBlockSize;
    }

private:
    FNode* FreeList = nullptr;
    FChunk* ChunkList = nullptr;
    size_t AllocatedCount = 0;
    size_t ChunkCount = 0;
};
