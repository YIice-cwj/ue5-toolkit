/**
 * @file FLinearArena.cpp
 * @brief FLinearArena 与 FScopeMarker 实现
 */

#include "Memory/FLinearArena.h"

#include "Logging/GameCoreLog.h"

namespace {

/**
 * @brief 计算内存地址或偏移沿指定对齐边界向上取整
 * @param InValue 原始值
 * @param InAlignment 对齐字节数（必须为 2 的幂）
 * @return 对齐后的数值
 */
inline size_t AlignUp(size_t InValue, size_t InAlignment) noexcept {
    return (InValue + (InAlignment - 1)) & ~(InAlignment - 1);
}

/**
 * @brief 计算指定内存块内下一个满足对齐要求的偏移量
 * @param RawBase 块基址
 * @param Cursor 当前游标
 * @param InAlignment 对齐边界（2 的幂）
 * @return 对齐后的块内偏移量
 */
inline size_t ComputeAlignedChunkOffset(const uint8* Buffer, size_t Cursor, size_t InAlignment) noexcept {
    const uintptr_t RawBase = reinterpret_cast<uintptr_t>(Buffer);
    const uintptr_t CurrentAddress = RawBase + Cursor;
    const uintptr_t AlignedAddress = (CurrentAddress + (InAlignment - 1)) & ~(InAlignment - 1);
    return static_cast<size_t>(AlignedAddress - RawBase);
}

}  // namespace

/**
 * @brief 构造函数：预分配指定大小的初始内存块（下限钳制为 MinChunkSizeBytes = 1024 字节）
 * @param InDefaultChunkSize 默认内存块大小（字节，默认 64KB）
 */
FLinearArena::FLinearArena(size_t InDefaultChunkSize)
    : DefaultChunkSize(FMath::Max<size_t>(InDefaultChunkSize, MinChunkSizeBytes))
    , FirstChunk(MakeUnique<FMemoryChunk>(DefaultChunkSize))
    , CurrentChunk(FirstChunk.Get())
    , DestructorHead(nullptr) {
}

/**
 * @brief 析构函数：执行所有析构链并释放所有内存块
 */
FLinearArena::~FLinearArena() {
    checkf(
        ActiveMarkerStack.IsEmpty(),
        TEXT("【Memory】FLinearArena 析构时仍有 %d 个活跃 FScopeMarker 未释放。"),
        ActiveMarkerStack.Num()
    );
    ReleaseAllChunks();
}

/**
 * @brief 移动构造函数
 * @param Other 被移动实例
 */
FLinearArena::FLinearArena(FLinearArena&& Other) noexcept
    : DefaultChunkSize(FMath::Max<size_t>(Other.DefaultChunkSize, MinChunkSizeBytes))
    , FirstChunk(MoveTemp(Other.FirstChunk))
    , CurrentChunk(Other.CurrentChunk)
    , DestructorHead(Other.DestructorHead)
    , NextMarkerId(Other.NextMarkerId)
    , ActiveMarkerStack(MoveTemp(Other.ActiveMarkerStack)) {
    checkf(
        ActiveMarkerStack.IsEmpty(),
        TEXT("【Memory】禁止在存在 %d 个活跃 FScopeMarker 时移动构造 FLinearArena。"),
        ActiveMarkerStack.Num()
    );
    Other.DefaultChunkSize = MinChunkSizeBytes;
    Other.CurrentChunk = nullptr;
    Other.DestructorHead = nullptr;
    Other.NextMarkerId = 0;
    Other.ActiveMarkerStack.Reset();
}

/**
 * @brief 移动赋值操作符
 * @param Other 被移动实例
 * @return 自身引用
 */
FLinearArena& FLinearArena::operator=(FLinearArena&& Other) noexcept {
    if (this != &Other) {
        checkf(
            ActiveMarkerStack.IsEmpty() && Other.ActiveMarkerStack.IsEmpty(),
            TEXT("【Memory】禁止在存在活跃 FScopeMarker 时移动赋值 FLinearArena。")
        );
        ReleaseAllChunks();

        DefaultChunkSize = FMath::Max<size_t>(Other.DefaultChunkSize, MinChunkSizeBytes);
        FirstChunk = MoveTemp(Other.FirstChunk);
        CurrentChunk = Other.CurrentChunk;
        DestructorHead = Other.DestructorHead;
        NextMarkerId = Other.NextMarkerId;
        ActiveMarkerStack = MoveTemp(Other.ActiveMarkerStack);

        Other.DefaultChunkSize = MinChunkSizeBytes;
        Other.CurrentChunk = nullptr;
        Other.DestructorHead = nullptr;
        Other.NextMarkerId = 0;
        Other.ActiveMarkerStack.Reset();
    }
    return *this;
}

/**
 * @brief 分配指定大小与对齐的连续原生内存
 * @param InSize 期望申请的字节数
 * @param InAlignment 对齐字节数（必须为 2 的幂且不超过 2^30）
 * @return 内存块起始地址，入参非法或溢出时返回 nullptr
 */
void* FLinearArena::Allocate(size_t InSize, size_t InAlignment) {
    constexpr size_t MaxSupportedAlignment = static_cast<size_t>(1) << 30;
    if (InSize == 0 || InAlignment == 0 || (InAlignment & (InAlignment - 1)) != 0 || InAlignment > MaxSupportedAlignment) {
        return nullptr;
    }
    if (InSize > (SIZE_MAX - InAlignment)) {
        return nullptr;
    }

    if (CurrentChunk != nullptr) {
        const size_t AlignedOffset = ComputeAlignedChunkOffset(CurrentChunk->Buffer, CurrentChunk->Cursor, InAlignment);
        if (AlignedOffset <= CurrentChunk->Capacity && InSize <= (CurrentChunk->Capacity - AlignedOffset)) {
            uint8* ResultPtr = CurrentChunk->Buffer + AlignedOffset;
            CurrentChunk->Cursor = AlignedOffset + InSize;
            return ResultPtr;
        }
    }

    const size_t AlignedSize = AlignUp(InSize, InAlignment);
    if (AlignedSize > (SIZE_MAX - InAlignment)) {
        return nullptr;
    }

    if (CurrentChunk != nullptr && CurrentChunk->NextChunk.IsValid()) {
        FMemoryChunk* Prev = CurrentChunk;
        while (FMemoryChunk* Candidate = Prev->NextChunk.Get()) {
            Candidate->Cursor = 0;
            const size_t CandidateAlignedOffset = ComputeAlignedChunkOffset(Candidate->Buffer, 0, InAlignment);
            if (CandidateAlignedOffset <= Candidate->Capacity && InSize <= (Candidate->Capacity - CandidateAlignedOffset)) {
                if (Prev != CurrentChunk) {
                    TUniquePtr<FMemoryChunk> Extracted = MoveTemp(Prev->NextChunk);
                    Prev->NextChunk = MoveTemp(Extracted->NextChunk);
                    Extracted->NextChunk = MoveTemp(CurrentChunk->NextChunk);
                    CurrentChunk->NextChunk = MoveTemp(Extracted);
                }
                CurrentChunk = CurrentChunk->NextChunk.Get();
                uint8* ResultPtr = CurrentChunk->Buffer + CandidateAlignedOffset;
                CurrentChunk->Cursor = CandidateAlignedOffset + InSize;
                return ResultPtr;
            }
            Prev = Candidate;
        }
    }

    const size_t MinimumCapacity = AlignedSize + InAlignment;
    const size_t EffectiveDefaultChunk = FMath::Max<size_t>(DefaultChunkSize, MinChunkSizeBytes);
    const size_t NextChunkCapacity = FMath::Max(EffectiveDefaultChunk, MinimumCapacity);

    TUniquePtr<FMemoryChunk> NewChunk = MakeUnique<FMemoryChunk>(NextChunkCapacity, InAlignment);
    if (CurrentChunk != nullptr) {
        NewChunk->NextChunk = MoveTemp(CurrentChunk->NextChunk);
        CurrentChunk->NextChunk = MoveTemp(NewChunk);
        CurrentChunk = CurrentChunk->NextChunk.Get();
    } else {
        FirstChunk = MoveTemp(NewChunk);
        CurrentChunk = FirstChunk.Get();
    }

    const size_t AlignedOffset = ComputeAlignedChunkOffset(CurrentChunk->Buffer, 0, InAlignment);
    uint8* ResultPtr = CurrentChunk->Buffer + AlignedOffset;
    CurrentChunk->Cursor = AlignedOffset + InSize;
    return ResultPtr;
}

/**
 * @brief 重置整个分配器状态（执行所有非平凡析构并重置游标，保留块池复用，同时使此前未销毁的 FScopeMarker 安全失效）
 */
void FLinearArena::Reset() {
    ActiveMarkerStack.Reset();
    RewindTo(FirstChunk.Get(), 0, nullptr);
}

/**
 * @brief 释放当前活跃块之后保留的冗余扩展块（用于在峰值帧后回收多余堆内存）
 */
void FLinearArena::Shrink() {
    if (CurrentChunk == nullptr) {
        return;
    }
    ReleaseChunkChain(CurrentChunk->NextChunk);
}

/**
 * @brief 执行析构链并彻底归还所有底层堆块至操作系统
 */
void FLinearArena::ReleaseAllChunks() {
    const size_t ReleasedCapacity = GetTotalCapacityBytes();
    Reset();
    ReleaseChunkChain(FirstChunk);
    CurrentChunk = nullptr;
    if (ReleasedCapacity > 0) {
        GAMECORE_LOG(LogGameCoreMemory, Verbose, TEXT("【Memory】FLinearArena::ReleaseAllChunks 已释放全部堆块（共 %llu 字节）。"), static_cast<uint64>(ReleasedCapacity));
    }
}

/**
 * @brief 创建当前游标位置的 RAII 作用域标记
 * @return 作用域标记实例
 */
FLinearArena::FScopeMarker FLinearArena::CreateScopeMarker() {
    return FScopeMarker(*this);
}

/**
 * @brief 获取当前已分配总内存大小（字节）
 * @return 已使用的字节数
 */
size_t FLinearArena::GetTotalAllocatedBytes() const noexcept {
    size_t TotalAllocated = 0;
    const FMemoryChunk* Node = FirstChunk.Get();
    while (Node != nullptr) {
        TotalAllocated += Node->Cursor;
        if (Node == CurrentChunk) {
            break;
        }
        Node = Node->NextChunk.Get();
    }
    return TotalAllocated;
}

/**
 * @brief 获取当前保留的内存总容量（字节）
 * @return 容量字节数
 */
size_t FLinearArena::GetTotalCapacityBytes() const noexcept {
    size_t TotalCapacity = 0;
    const FMemoryChunk* Node = FirstChunk.Get();
    while (Node != nullptr) {
        TotalCapacity += Node->Capacity;
        Node = Node->NextChunk.Get();
    }
    return TotalCapacity;
}

/**
 * @brief 在分配器内预分配一个析构链表节点
 * @return 析构节点指针
 */
FLinearArena::FDestructorNode* FLinearArena::AllocateDestructorNode() {
    void* NodeMemory = Allocate(sizeof(FDestructorNode), alignof(FDestructorNode));
    check(NodeMemory != nullptr);
    return static_cast<FDestructorNode*>(NodeMemory);
}

/**
 * @brief 填充并挂载析构节点至链表头部
 * @param InNode 待挂载节点指针
 * @param InDestructorFunc 析构函数指针
 * @param InObjectPtr 目标对象指针
 */
void FLinearArena::LinkDestructorNode(FDestructorNode* InNode, void (*InDestructorFunc)(void*), void* InObjectPtr) noexcept {
    InNode->DestructorFunc = InDestructorFunc;
    InNode->ObjectPtr = InObjectPtr;
    InNode->NextNode = DestructorHead;
    DestructorHead = InNode;
}

/**
 * @brief 回退游标并析构指定节点之后的对象
 * @param TargetChunk 目标块指针
 * @param TargetCursor 目标游标偏移
 * @param TargetDestructorNode 目标析构链末端节点
 */
void FLinearArena::RewindTo(FMemoryChunk* TargetChunk, size_t TargetCursor, FDestructorNode* TargetDestructorNode) {
    while (DestructorHead != TargetDestructorNode && DestructorHead != nullptr) {
        FDestructorNode* CurrentNode = DestructorHead;
        DestructorHead = CurrentNode->NextNode;
        CurrentNode->DestructorFunc(CurrentNode->ObjectPtr);
    }

    if (TargetChunk == nullptr) {
        TargetChunk = FirstChunk.Get();
        TargetCursor = 0;
    }

    CurrentChunk = TargetChunk;
    if (CurrentChunk != nullptr) {
        CurrentChunk->Cursor = TargetCursor;

        FMemoryChunk* Subsequent = CurrentChunk->NextChunk.Get();
        while (Subsequent != nullptr) {
            Subsequent->Cursor = 0;
            Subsequent = Subsequent->NextChunk.Get();
        }
    }
}

/**
 * @brief 释放指定标记 ID 及建立在其后的内层标记并执行回退（若标记已因 Reset 或外层回退失效则忽略）
 * @param MarkerId 标记唯一递增 ID
 * @param TargetChunk 目标块指针
 * @param TargetCursor 目标游标偏移
 * @param TargetDestructorNode 目标析构链末端节点
 */
void FLinearArena::PopAndRewindMarker(
    uint64 MarkerId,
    FMemoryChunk* TargetChunk,
    size_t TargetCursor,
    FDestructorNode* TargetDestructorNode
) {
    if (MarkerId == 0 || ActiveMarkerStack.IsEmpty()) {
        return;
    }

    const int32 FoundIndex = ActiveMarkerStack.FindLast(MarkerId);
    if (FoundIndex == INDEX_NONE) {
        return;
    }

    ActiveMarkerStack.SetNum(FoundIndex, EAllowShrinking::No);
    RewindTo(TargetChunk, TargetCursor, TargetDestructorNode);
}

/**
 * @brief 以迭代方式释放指定唯一指针链表头承载的全部块，避免深链析构栈溢出
 * @param InChainHead 待释放的链表头（引用置空）
 */
void FLinearArena::ReleaseChunkChain(TUniquePtr<FMemoryChunk>& InChainHead) noexcept {
    while (InChainHead.IsValid()) {
        TUniquePtr<FMemoryChunk> Next = MoveTemp(InChainHead->NextChunk);
        InChainHead = MoveTemp(Next);
    }
}

/**
 * @brief 构造函数：捕获当前分配器状态并压入活跃标记栈
 * @param InArena 所属分配器引用
 */
FLinearArena::FScopeMarker::FScopeMarker(FLinearArena& InArena)
    : ArenaPtr(&InArena)
    , SavedChunk(InArena.CurrentChunk)
    , SavedCursor(InArena.CurrentChunk ? InArena.CurrentChunk->Cursor : 0)
    , SavedDestructorNode(InArena.DestructorHead)
    , MarkerId(++InArena.NextMarkerId) {
    InArena.ActiveMarkerStack.Add(MarkerId);
}

/**
 * @brief 析构函数：回退分配器至标记捕获点
 */
FLinearArena::FScopeMarker::~FScopeMarker() {
    if (ArenaPtr != nullptr) {
        ArenaPtr->PopAndRewindMarker(MarkerId, SavedChunk, SavedCursor, SavedDestructorNode);
        ArenaPtr = nullptr;
        MarkerId = 0;
    }
}

/**
 * @brief 移动构造函数
 * @param Other 被移动标记
 */
FLinearArena::FScopeMarker::FScopeMarker(FScopeMarker&& Other) noexcept
    : ArenaPtr(Other.ArenaPtr)
    , SavedChunk(Other.SavedChunk)
    , SavedCursor(Other.SavedCursor)
    , SavedDestructorNode(Other.SavedDestructorNode)
    , MarkerId(Other.MarkerId) {
    Other.ArenaPtr = nullptr;
    Other.SavedChunk = nullptr;
    Other.SavedCursor = 0;
    Other.SavedDestructorNode = nullptr;
    Other.MarkerId = 0;
}

/**
 * @brief 移动赋值操作符
 * @param Other 被移动标记
 * @return 自身引用
 */
FLinearArena::FScopeMarker& FLinearArena::FScopeMarker::operator=(FScopeMarker&& Other) noexcept {
    if (this != &Other) {
        const bool bOtherSubsumed = (ArenaPtr != nullptr && Other.ArenaPtr == ArenaPtr && MarkerId < Other.MarkerId);
        if (ArenaPtr != nullptr) {
            ArenaPtr->PopAndRewindMarker(MarkerId, SavedChunk, SavedCursor, SavedDestructorNode);
        }
        if (bOtherSubsumed) {
            ArenaPtr = nullptr;
            SavedChunk = nullptr;
            SavedCursor = 0;
            SavedDestructorNode = nullptr;
            MarkerId = 0;
        } else {
            ArenaPtr = Other.ArenaPtr;
            SavedChunk = Other.SavedChunk;
            SavedCursor = Other.SavedCursor;
            SavedDestructorNode = Other.SavedDestructorNode;
            MarkerId = Other.MarkerId;
        }

        Other.ArenaPtr = nullptr;
        Other.SavedChunk = nullptr;
        Other.SavedCursor = 0;
        Other.SavedDestructorNode = nullptr;
        Other.MarkerId = 0;
    }
    return *this;
}
