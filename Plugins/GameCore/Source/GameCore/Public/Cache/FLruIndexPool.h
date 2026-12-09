/**
 * @file FLruIndexPool.h
 * @brief 连续内存 LRU 索引链池（单一职责 · 负责 O(1) 触达、驱逐与空闲槽回收 · 零每键堆分配）
 */

#pragma once

#include "CoreMinimal.h"

#include <atomic>

/**
 * @brief 基于连续数组的高性能 LRU 索引链管理器（融合 Clock 二次机会原子热度标记，支持并发读锁下零写锁竞争记录访问热度）
 */
struct FLruIndexPool {
public:
    /**
     * @brief 重置并清空索引池状态与所有节点链表
     */
    void Reset() {
        Pool.Reset();
        KeyToNode.Reset();
        Head = INDEX_NONE;
        Tail = INDEX_NONE;
        FreeHead = INDEX_NONE;
    }

    /**
     * @brief 预分配节点池与哈希表容量
     * @param Capacity 预期容量上限
     */
    void Reserve(int32 Capacity) {
        Pool.Reserve(Capacity);
        KeyToNode.Reserve(Capacity);
    }

    /**
     * @brief 检查指定键是否存在于 LRU 索引中
     * @param Key 目标缓存键
     * @return 存在返回 true
     */
    [[nodiscard]] bool Contains(FName Key) const {
        return KeyToNode.Contains(Key);
    }

    /**
     * @brief 检查指定键是否处于活跃链表头部（最热条目）
     * @param Key 目标缓存键
     * @return 处于头部返回 true
     */
    [[nodiscard]] bool IsHead(FName Key) const {
        if (const int32* FoundIdx = KeyToNode.Find(Key)) {
            return Head == *FoundIdx;
        }
        return false;
    }

    /**
     * @brief 获取当前处于活跃双向链表头部的键名（最热条目）
     * @return 头部条目键名；若链表为空则返回 NAME_None
     */
    [[nodiscard]] FName GetHeadKey() const noexcept {
        return Head != INDEX_NONE ? Pool[Head].Key : NAME_None;
    }

    /**
     * @brief 获取当前处于活跃双向链表尾部的键名（最冷淘汰候选条目）
     * @return 尾部条目键名；若链表为空则返回 NAME_None
     */
    [[nodiscard]] FName GetTailKey() const noexcept {
        return Tail != INDEX_NONE ? Pool[Tail].Key : NAME_None;
    }

    /**
     * @brief 获取节点存储池当前容量
     * @return 节点池当前已分配容量
     */
    [[nodiscard]] int32 GetCapacity() const noexcept {
        return Pool.Max();
    }

    /**
     * @brief 获取当前已索引的活跃节点条目总数
     * @return 活跃条目数量
     */
    [[nodiscard]] int32 Num() const noexcept {
        return KeyToNode.Num();
    }

    /**
     * @brief 检查 LRU 索引池是否为空
     * @return 为空返回 true
     */
    [[nodiscard]] bool IsEmpty() const noexcept {
        return KeyToNode.IsEmpty();
    }

    /**
     * @brief 在并发读锁内按已知节点索引原子标记命中热度（零哈希查找与零写锁竞争）
     * @param NodeIdx 节点在 Pool 中的索引
     */
    void MarkReferencedByIndex(int32 NodeIdx) const noexcept {
        if (Pool.IsValidIndex(NodeIdx)) {
            if (Pool[NodeIdx].HotBit.load(std::memory_order_relaxed) == 0) {
                Pool[NodeIdx].HotBit.store(1, std::memory_order_relaxed);
            }
        }
    }

    /**
     * @brief 在并发读锁内按键原子标记指定键被命中访问（零写锁竞争，供淘汰时执行 Clock 二次机会晋升）
     * @param Key 被命中的缓存键
     * @return 键存在于池中并完成标记返回 true
     */
    bool MarkReferenced(FName Key) const {
        if (const int32* FoundIdx = KeyToNode.Find(Key)) {
            MarkReferencedByIndex(*FoundIdx);
            return true;
        }
        return false;
    }

    /**
     * @brief 按已知节点索引刷新热度并移至链表头部（免二次哈希查找）
     * @param NodeIdx 节点池索引
     */
    void TouchByIndex(int32 NodeIdx) {
        if (!Pool.IsValidIndex(NodeIdx)) {
            return;
        }
        Pool[NodeIdx].HotBit.store(1, std::memory_order_relaxed);
        if (Head == NodeIdx) {
            return;
        }
        RemoveFromChain(NodeIdx);
        InsertAtHead(NodeIdx);
    }

    /**
     * @brief 按键刷新访问热度（将其移至双向链表头部并标记热度位）
     * @param Key 被访问的缓存键
     */
    void Touch(FName Key) {
        if (const int32* FoundIdx = KeyToNode.Find(Key)) {
            TouchByIndex(*FoundIdx);
        }
    }

    /**
     * @brief 为新键分配槽位并立即压入活跃链表头部（保证槽位与链表状态原子同步）
     * @param Key 新增条目的缓存键
     * @return 分配到的节点在 Pool 中的索引
     */
    int32 PushHead(FName Key) {
        int32 NodeIdx = INDEX_NONE;
        if (const int32* FoundIdx = KeyToNode.Find(Key)) {
            NodeIdx = *FoundIdx;
            RemoveFromChain(NodeIdx);
            Pool[NodeIdx].ResetFields(Key);
        } else {
            if (FreeHead != INDEX_NONE) {
                NodeIdx = FreeHead;
                FreeHead = Pool[FreeHead].Next;
                Pool[NodeIdx].ResetFields(Key);
            } else {
                NodeIdx = Pool.Num();
                Pool.Emplace(Key);
            }
            KeyToNode.Add(Key, NodeIdx);
        }
        InsertAtHead(NodeIdx);
        return NodeIdx;
    }

    /**
     * @brief 从索引池与双向链表中移除指定键并回收节点槽位
     * @param Key 待移除的缓存键
     * @return 成功移除返回 true，键不存在返回 false
     */
    bool Remove(FName Key) {
        if (const int32* FoundIdx = KeyToNode.Find(Key)) {
            const int32 NodeIdx = *FoundIdx;
            RemoveFromChain(NodeIdx);
            KeyToNode.Remove(Key);
            Pool[NodeIdx].Key = NAME_None;
            Pool[NodeIdx].Prev = INDEX_NONE;
            Pool[NodeIdx].Next = FreeHead;
            Pool[NodeIdx].HotBit.store(0, std::memory_order_relaxed);
            FreeHead = NodeIdx;
            return true;
        }
        return false;
    }

    /**
     * @brief 淘汰并回收尾部最久未访问的节点（若尾部节点持有并发读命中的二次机会热度位，则清零热度位并晋升至链表头继续扫描）
     * @return 被淘汰节点的键名；若链表为空则返回 NAME_None
     */
    FName EvictTail() {
        if (Tail == INDEX_NONE) {
            return NAME_None;
        }

        const int32 MaxScanSteps = KeyToNode.Num();
        for (int32 Step = 0; Step < MaxScanSteps; ++Step) {
            const int32 CandidateIdx = Tail;
            if (Pool[CandidateIdx].HotBit.exchange(0, std::memory_order_relaxed) != 0) {
                if (Head != CandidateIdx) {
                    RemoveFromChain(CandidateIdx);
                    InsertAtHead(CandidateIdx);
                }
            } else {
                break;
            }
        }

        const int32 EvictedIdx = Tail;
        const FName EvictedKey = Pool[EvictedIdx].Key;

        RemoveFromChain(EvictedIdx);
        KeyToNode.Remove(EvictedKey);

        Pool[EvictedIdx].Key = NAME_None;
        Pool[EvictedIdx].Prev = INDEX_NONE;
        Pool[EvictedIdx].Next = FreeHead;
        Pool[EvictedIdx].HotBit.store(0, std::memory_order_relaxed);
        FreeHead = EvictedIdx;

        return EvictedKey;
    }

private:
    /**
     * @brief LRU 索引池节点
     */
    struct FLruNode {
        FName Key;
        int32 Prev = INDEX_NONE;
        int32 Next = INDEX_NONE;
        mutable std::atomic<int32> HotBit{0};

        FLruNode() = default;

        /**
         * @brief 按指定键构造未挂链新节点
         * @param InKey 缓存键
         */
        explicit FLruNode(FName InKey) noexcept
            : Key(InKey) {
        }

        /**
         * @brief 移动构造函数（支持 TArray 扩容迁移原子热度位）
         * @param Other 源节点
         */
        FLruNode(FLruNode&& Other) noexcept
            : Key(Other.Key)
            , Prev(Other.Prev)
            , Next(Other.Next)
            , HotBit(Other.HotBit.load(std::memory_order_relaxed)) {
        }

        /**
         * @brief 移动赋值运算符
         * @param Other 源节点
         * @return 自身引用
         */
        FLruNode& operator=(FLruNode&& Other) noexcept {
            if (this != &Other) {
                Key = Other.Key;
                Prev = Other.Prev;
                Next = Other.Next;
                HotBit.store(Other.HotBit.load(std::memory_order_relaxed), std::memory_order_relaxed);
            }
            return *this;
        }

        FLruNode(const FLruNode&) = delete;
        FLruNode& operator=(const FLruNode&) = delete;

        /**
         * @brief 复用槽位时重置节点字段
         * @param InKey 新缓存键
         */
        void ResetFields(FName InKey) noexcept {
            Key = InKey;
            Prev = INDEX_NONE;
            Next = INDEX_NONE;
            HotBit.store(0, std::memory_order_relaxed);
        }
    };

    /**
     * @brief 将指定索引的节点从活跃双向链表中剥离
     * @param NodeIdx 待剥离的节点池索引
     */
    void RemoveFromChain(int32 NodeIdx) {
        FLruNode& Node = Pool[NodeIdx];
        if (Node.Prev != INDEX_NONE) {
            Pool[Node.Prev].Next = Node.Next;
        } else {
            Head = Node.Next;
        }

        if (Node.Next != INDEX_NONE) {
            Pool[Node.Next].Prev = Node.Prev;
        } else {
            Tail = Node.Prev;
        }

        Node.Prev = INDEX_NONE;
        Node.Next = INDEX_NONE;
    }

    /**
     * @brief 将指定索引的节点插入到活跃双向链表头部
     * @param NodeIdx 待插入的节点池索引
     */
    void InsertAtHead(int32 NodeIdx) {
        FLruNode& Node = Pool[NodeIdx];
        Node.Prev = INDEX_NONE;
        Node.Next = Head;

        if (Head != INDEX_NONE) {
            Pool[Head].Prev = NodeIdx;
        }
        Head = NodeIdx;

        if (Tail == INDEX_NONE) {
            Tail = NodeIdx;
        }
    }

private:
    TArray<FLruNode> Pool;
    TMap<FName, int32> KeyToNode;
    int32 Head = INDEX_NONE;
    int32 Tail = INDEX_NONE;
    int32 FreeHead = INDEX_NONE;
};
