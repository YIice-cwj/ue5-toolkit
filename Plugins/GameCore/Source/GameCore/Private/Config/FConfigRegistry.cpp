/**
 * @file FConfigRegistry.cpp
 * @brief FConfigRegistry 非模板实现（模板实现见 FConfigRegistry.h）
 */

#include "Config/FConfigRegistry.h"

#include "Config/FConfigPolicy.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Listener/TCowListenerList.h"
#include "Logging/GameCoreLog.h"
#include "UObject/ObjectKey.h"

/**
 * @brief 单键订阅状态：复用 TCowListenerList 管理条目的原子活跃守卫与锁外析构，通知统一在锁内入队实例派发器
 */
class FConfigRegistry::FWatcherState : public FObserverStateBase {
public:
    using FCallback = TFunction<void(const FConfigVariant&)>;

    /**
     * @brief 订阅条目结构（唯一 ID + 原子活跃守卫 + 类型擦除回调）
     */
    struct FWatcherEntry {
        uint64 SubscriptionId = 0;
        std::atomic<bool> bActive{true};
        FCallback Callback;

        /**
         * @brief 构造订阅条目
         * @param InCallback 类型擦除回调
         */
        explicit FWatcherEntry(FCallback InCallback)
            : Callback(MoveTemp(InCallback)) {
        }

        /**
         * @brief 移动构造函数
         * @param Other 源订阅条目
         */
        FWatcherEntry(FWatcherEntry&& Other) noexcept
            : SubscriptionId(Other.SubscriptionId)
            , bActive(Other.bActive.load(std::memory_order_relaxed))
            , Callback(MoveTemp(Other.Callback)) {
        }
    };

    FWatcherState() = default;

    /**
     * @brief 追加监听并返回唯一订阅 ID
     * @param InListener 类型擦除回调
     * @return 订阅 ID
     */
    uint64 AddListener(FCallback InListener) {
        return Entries.Add(FWatcherEntry(MoveTemp(InListener)));
    }

    /**
     * @brief 抓取 COW 快照并移动变体追加至实例 FIFO 调度器（由调用方释放锁后统一排空）
     * @param InValue 本次提交的值变体右值
     * @param InDispatcher 所属配置注册表的 FIFO 派发器
     * @return 当前线程当选为 Drainer 返回 true
     */
    [[nodiscard]] bool Enqueue(FConfigVariant&& InValue, FNotificationDispatcher& InDispatcher) const {
        const typename TCowListenerList<FWatcherEntry>::FSnapshotPtr Snapshot = Entries.GetSnapshot();
        if (!Snapshot.IsValid() || Snapshot->IsEmpty()) {
            return false;
        }
        return InDispatcher.Enqueue(
            [Snapshot, BroadcastValue = MoveTemp(InValue)]() {
                for (const TSharedRef<FWatcherEntry, ESPMode::ThreadSafe>& Entry : *Snapshot) {
                    if (Entry->bActive.load(std::memory_order_acquire)) {
                        Entry->Callback(BroadcastValue);
                    }
                }
            }
        );
    }

    /**
     * @brief 按订阅 ID 移除监听
     * @param SubscriptionId 订阅 ID
     */
    void RemoveListener(uint64 SubscriptionId) override {
        Entries.Remove(SubscriptionId);
    }

    /**
     * @brief 检查是否已无活跃监听者
     * @return 为空返回 true
     */
    [[nodiscard]] bool IsEmpty() const {
        return Entries.Num() == 0;
    }

    /**
     * @brief 清空全部订阅条目
     */
    void ResetAll() {
        Entries.Reset();
    }

private:
    TCowListenerList<FWatcherEntry> Entries;
};

namespace {

FRWLock GWorldRegistryLock;
TMap<FObjectKey, TSharedRef<FConfigRegistry>> GWorldRegistries;
FDelegateHandle GWorldDestroyHandle;

/**
 * @brief 获取进程级全局根配置注册表共享引用
 * @return 全局根注册表共享引用
 */
TSharedRef<FConfigRegistry> GetGlobalShared() {
    static TSharedRef<FConfigRegistry> GlobalInstance = MakeShared<FConfigRegistry>();
    return GlobalInstance;
}

/**
 * @brief 确保世界销毁清理委托已在主线程注册（幂等安全）
 */
void EnsureWorldDestroyDelegateRegisteredLocked() {
    if (!GWorldDestroyHandle.IsValid() && IsInGameThread()) {
        GWorldDestroyHandle = FWorldDelegates::OnPreWorldFinishDestroy.AddLambda([](UWorld* DyingWorld) {
            TSharedPtr<FConfigRegistry> RetiredRegistry;
            {
                FWriteScopeLock CleanupLock(GWorldRegistryLock);
                if (TSharedRef<FConfigRegistry>* Found = GWorldRegistries.Find(FObjectKey(DyingWorld))) {
                    RetiredRegistry = *Found;
                    GWorldRegistries.Remove(FObjectKey(DyingWorld));
                }
            }
            if (RetiredRegistry.IsValid()) {
                GAMECORE_LOG(LogGameCoreConfig, Verbose, TEXT("【配置注册表】世界销毁自动回收对应 PIE 隔离配置表。"));
            }
        });
    }
}

}  // namespace

/**
 * @brief 析构函数：清空并失活所有残留订阅状态
 */
FConfigRegistry::~FConfigRegistry() {
    ResetAll();
}

/**
 * @brief 获取已注册配置项总数
 * @return 配置项数量
 */
int32 FConfigRegistry::Num() const {
    FReadScopeLock ReadLock(RwLock);
    return Entries.Num();
}

/**
 * @brief 查询注册表是否为空
 * @return 无注册项返回 true
 */
bool FConfigRegistry::IsEmpty() const {
    FReadScopeLock ReadLock(RwLock);
    return Entries.IsEmpty();
}

/**
 * @brief 获取所有已注册配置键名列表
 * @param OutKeys 接收键名的输出数组
 * @return 已注册配置项数量
 */
int32 FConfigRegistry::GetRegisteredKeys(TArray<FName>& OutKeys) const {
    FReadScopeLock ReadLock(RwLock);
    Entries.GenerateKeyArray(OutKeys);
    return OutKeys.Num();
}

/**
 * @brief 查询配置键是否已注册
 * @param Name 配置键
 * @return 已注册返回 true
 */
bool FConfigRegistry::IsRegistered(FName Name) const {
    FReadScopeLock ReadLock(RwLock);
    return Entries.Contains(Name);
}

/**
 * @brief 查询指定配置键在当前构建配置下是否属于只读保护键
 * @param Name 配置键
 * @return 属于只读键返回 true
 */
bool FConfigRegistry::IsReadOnly(FName Name) const {
    FReadScopeLock ReadLock(RwLock);
    if (const FEntry* Entry = Entries.Find(Name)) {
        return Entry->bReadOnly;
    }
    return FConfigPolicy::IsBuiltinReadOnlyKey(Name);
}

/**
 * @brief 按类型擦除变体获取已注册配置值快照（未注册时返回空可选值）
 * @param Name 配置键
 * @return 变体可选对象
 */
TOptional<FConfigRegistry::FConfigVariant> FConfigRegistry::GetRawConfigOptional(FName Name) const {
    FReadScopeLock ReadLock(RwLock);
    if (const FEntry* Entry = Entries.Find(Name)) {
        return TOptional<FConfigVariant>(Entry->Value);
    }
    return TOptional<FConfigVariant>();
}

/**
 * @brief 获取全局版本号（每次注册/覆盖/新增继承自增）
 * @return 当前版本号
 */
uint32 FConfigRegistry::GetVersion() const noexcept {
    FReadScopeLock ReadLock(RwLock);
    return GlobalVersion;
}

/**
 * @brief 从另一个配置注册表增量继承缺失条目（保留本表已有覆盖值，保持版本号单调递增并通知新增键订阅者）
 * @param Other 源注册表引用
 */
void FConfigRegistry::InheritFrom(const FConfigRegistry& Other) {
    if (this == &Other) {
        return;
    }

    TMap<FName, FEntry> CopiedEntries;
    {
        FReadScopeLock OtherReadLock(Other.RwLock);
        CopiedEntries = Other.Entries;
    }

    bool bShouldDrain = false;
    int32 AddedCount = 0;
    {
        FWriteScopeLock WriteLock(RwLock);
        for (const TPair<FName, FEntry>& Pair : CopiedEntries) {
            if (Entries.Contains(Pair.Key)) {
                continue;
            }
            FEntry& Inserted = Entries.Add(Pair.Key, Pair.Value);
            ++GlobalVersion;
            ++AddedCount;
            if (TSharedPtr<FWatcherState>* FoundWatcher = Watchers.Find(Pair.Key)) {
                if (FoundWatcher->Get()->IsEmpty()) {
                    Watchers.Remove(Pair.Key);
                } else if (FoundWatcher->Get()->Enqueue(FConfigVariant(Inserted.Value), Dispatcher)) {
                    bShouldDrain = true;
                }
            }
        }
    }

    if (AddedCount > 0) {
        GAMECORE_LOG(LogGameCoreConfig, Verbose, TEXT("【配置注册表】从源注册表增量继承了 %d 个新配置项。"), AddedCount);
    }
    if (bShouldDrain) {
        Dispatcher.Drain();
    }
}

/**
 * @brief 获取配置注册表的共享指针（推荐跨帧或持久持有，杜绝 World 销毁导致的悬垂崩溃）
 * @param WorldContextObject 关联的世界上下文对象（为空时返回全局根注册表）
 * @return 对应的配置注册表强引用共享指针
 */
TSharedPtr<FConfigRegistry> FConfigRegistry::GetShared(const UObject* WorldContextObject) {
    if (WorldContextObject == nullptr) {
        return GetGlobalShared();
    }

    const UWorld* World = GEngine ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull) : nullptr;
    if (World == nullptr) {
        return GetGlobalShared();
    }

    const FObjectKey WorldKey(World);
    {
        FReadScopeLock ReadLock(GWorldRegistryLock);
        if (const TSharedRef<FConfigRegistry>* Found = GWorldRegistries.Find(WorldKey)) {
            return *Found;
        }
    }

    const TSharedRef<FConfigRegistry> NewRegistry = MakeShared<FConfigRegistry>();
    NewRegistry->InheritFrom(*GetGlobalShared());

    {
        FWriteScopeLock WriteLock(GWorldRegistryLock);
        if (const TSharedRef<FConfigRegistry>* Found = GWorldRegistries.Find(WorldKey)) {
            return *Found;
        }
        EnsureWorldDestroyDelegateRegisteredLocked();
        GWorldRegistries.Add(WorldKey, NewRegistry);
    }

    GAMECORE_LOG(LogGameCoreConfig, Verbose, TEXT("【配置注册表】为世界 [%s] 创建独立 PIE 配置注册表。"), *World->GetName());
    return NewRegistry;
}

/**
 * @brief 获取配置注册表（支持 World 上下文路由与多实例隔离）
 * @param WorldContextObject 关联的世界上下文对象（为空时返回全局根注册表）
 * @return 对应的配置注册表引用
 */
FConfigRegistry& FConfigRegistry::Get(const UObject* WorldContextObject) {
    return *GetShared(WorldContextObject);
}

/**
 * @brief 模块启动时在主线程初始化世界销毁清理委托
 */
void FConfigRegistry::InitializeWorldCleanup() {
    FWriteScopeLock WriteLock(GWorldRegistryLock);
    EnsureWorldDestroyDelegateRegisteredLocked();
}

#if WITH_AUTOMATION_TESTS
/**
 * @brief 清空所有已缓存的 World 隔离注册表（专供自动化测试清理）
 */
void FConfigRegistry::ClearWorldRegistriesForTesting() {
    TMap<FObjectKey, TSharedRef<FConfigRegistry>> RetiredRegistries;
    {
        FWriteScopeLock WriteLock(GWorldRegistryLock);
        RetiredRegistries = MoveTemp(GWorldRegistries);
        GWorldRegistries.Empty();
    }
}
#endif

/**
 * @brief 模块卸载清理：解绑世界销毁全局委托、释放全部 World 注册表并重置全局根表
 */
void FConfigRegistry::Shutdown() {
    FDelegateHandle HandleToRemove;
    TMap<FObjectKey, TSharedRef<FConfigRegistry>> RetiredRegistries;
    {
        FWriteScopeLock WriteLock(GWorldRegistryLock);
        HandleToRemove = GWorldDestroyHandle;
        GWorldDestroyHandle.Reset();
        RetiredRegistries = MoveTemp(GWorldRegistries);
        GWorldRegistries.Empty();
    }
    if (HandleToRemove.IsValid()) {
        FWorldDelegates::OnPreWorldFinishDestroy.Remove(HandleToRemove);
    }
    GetGlobalShared()->ResetAll();
    GAMECORE_LOG(
        LogGameCoreConfig,
        Verbose,
        TEXT("【配置注册表】模块卸载清理完成：释放世界注册表 %d 个。"),
        RetiredRegistries.Num()
    );
}

/**
 * @brief 注册默认值（仅未注册时写入）
 * @param Name 配置键
 * @param DefaultValue 默认值变体
 */
void FConfigRegistry::ApplyRegister(FName Name, FConfigVariant&& DefaultValue) {
    bool bRegistered = false;
    bool bEntryReadOnly = false;
    const TCHAR* TypeName = nullptr;
    bool bShouldDrain = false;
    {
        FWriteScopeLock WriteLock(RwLock);
        if (Entries.Contains(Name)) {
            return;
        }
        FEntry& Entry = Entries.Emplace(Name);
        Entry.Value = MoveTemp(DefaultValue);
        Entry.bReadOnly = FConfigPolicy::IsBuiltinReadOnlyKey(Name);
        ++GlobalVersion;

        bRegistered = true;
        bEntryReadOnly = Entry.bReadOnly;
        TypeName = Game::Config::GetVariantTypeName(Entry.Value);

        if (TSharedPtr<FWatcherState>* Found = Watchers.Find(Name)) {
            if (Found->Get()->IsEmpty()) {
                Watchers.Remove(Name);
            } else {
                bShouldDrain = Found->Get()->Enqueue(FConfigVariant(Entry.Value), Dispatcher);
            }
        }
    }

    if (bRegistered) {
        GAMECORE_LOG(
            LogGameCoreConfig,
            Verbose,
            TEXT("【配置注册表】注册配置项：键=[%s]，类型=[%s]，只读=%s"),
            *Name.ToString(),
            TypeName,
            bEntryReadOnly ? TEXT("是") : TEXT("否")
        );
    }
    if (bShouldDrain) {
        Dispatcher.Drain();
    }
}

/**
 * @brief 覆盖写入并广播订阅（只读键拒绝）
 * @param Name 配置键
 * @param NewValue 新值变体
 * @return 写入结果码
 */
ESetConfigResult FConfigRegistry::ApplySet(FName Name, FConfigVariant&& NewValue) {
    const TCHAR* LoggedTypeName = nullptr;
    bool bShouldDrain = false;
    bool bRejected = false;
    {
        FWriteScopeLock WriteLock(RwLock);
        FEntry* Entry = Entries.Find(Name);
        const bool bIsReadOnlyKey = (Entry != nullptr) ? Entry->bReadOnly : FConfigPolicy::IsBuiltinReadOnlyKey(Name);
        if (bIsReadOnlyKey) {
            bRejected = true;
        } else {
            if (Entry == nullptr) {
                Entry = &Entries.Emplace(Name);
                Entry->bReadOnly = false;
            }
            Entry->Value = MoveTemp(NewValue);
            ++GlobalVersion;
            LoggedTypeName = Game::Config::GetVariantTypeName(Entry->Value);

            if (TSharedPtr<FWatcherState>* Found = Watchers.Find(Name)) {
                if (Found->Get()->IsEmpty()) {
                    Watchers.Remove(Name);
                } else {
                    bShouldDrain = Found->Get()->Enqueue(FConfigVariant(Entry->Value), Dispatcher);
                }
            }
        }
    }

    if (bRejected) {
        GAMECORE_LOG(LogGameCoreConfig, Warning, TEXT("【配置注册表】设置配置失败：只读配置键 [%s] 不可覆盖。"), *Name.ToString());
        return ESetConfigResult::RejectedReadOnly;
    }

    GAMECORE_LOG(LogGameCoreConfig, Verbose, TEXT("【配置注册表】更新配置项：键=[%s]，类型=[%s]"), *Name.ToString(), LoggedTypeName);
    if (bShouldDrain) {
        Dispatcher.Drain();
    }
    return ESetConfigResult::Applied;
}

/**
 * @brief 注册键订阅（先读锁快路径查询，未命中再升级写锁懒创建订阅状态）
 * @param Name 配置键
 * @param InListener 类型擦除回调
 * @return RAII 订阅守卫
 */
TSharedRef<FObserverSubscription> FConfigRegistry::AddWatcher(FName Name, TFunction<void(const FConfigVariant&)> InListener) {
    TSharedPtr<FWatcherState> State;
    {
        FReadScopeLock ReadLock(RwLock);
        if (const TSharedPtr<FWatcherState>* Found = Watchers.Find(Name)) {
            State = *Found;
        }
    }
    if (!State.IsValid()) {
        FWriteScopeLock WriteLock(RwLock);
        TSharedPtr<FWatcherState>& Slot = Watchers.FindOrAdd(Name);
        if (!Slot.IsValid()) {
            Slot = MakeShared<FWatcherState>();
        }
        State = Slot;
    }

    const uint64 SubscriptionId = State->AddListener(MoveTemp(InListener));
    GAMECORE_LOG(LogGameCoreConfig, Verbose, TEXT("【配置注册表】添加配置监听：键=[%s]，订阅 ID=%llu"), *Name.ToString(), SubscriptionId);
    const TSharedRef<FObserverSubscription> Subscription = MakeShared<FObserverSubscription>();
    Subscription->Initialize(State.ToSharedRef(), SubscriptionId);
    return Subscription;
}

/**
 * @brief 清空全表条目与订阅状态（旧订阅快照移出锁外析构）
 */
void FConfigRegistry::ResetAll() {
    TMap<FName, TSharedPtr<FWatcherState>> RetiredWatchers;
    {
        FWriteScopeLock WriteLock(RwLock);
        Entries.Reset();
        RetiredWatchers = MoveTemp(Watchers);
        Watchers.Reset();
    }
    for (const TPair<FName, TSharedPtr<FWatcherState>>& Pair : RetiredWatchers) {
        if (Pair.Value.IsValid()) {
            Pair.Value->ResetAll();
        }
    }
}
